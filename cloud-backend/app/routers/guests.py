"""Guest access — time-limited, device-scoped share codes.

An owner mints a code that lets someone control specific devices for a set
number of hours, without an account. The guest sends commands using the code
as the credential; the grant auto-expires. Owners can list and revoke codes.
"""

import secrets
from datetime import timedelta

from fastapi import APIRouter, Depends, HTTPException, status
from sqlmodel import Session, select

from ..clock import utcnow
from ..commands import is_relayable
from ..database import get_session
from ..models import Device, GuestCommandIn, GuestCreate, GuestGrant, GuestOut, User
from ..security import get_current_user
from ..state import queue_command, ws_manager

router = APIRouter(prefix="/guests", tags=["guests"])


def _to_out(g: GuestGrant) -> GuestOut:
    uids = [u for u in g.device_uids.split(",") if u]
    return GuestOut(id=g.id, code=g.code, label=g.label, device_uids=uids, expires_at=g.expires_at)


@router.post("", response_model=GuestOut, status_code=201)
def create_grant(
    body: GuestCreate,
    user: User = Depends(get_current_user),
    session: Session = Depends(get_session),
):
    """Owner creates a share code for a set of their own devices."""
    if not body.device_uids:
        raise HTTPException(status.HTTP_400_BAD_REQUEST, "Pick at least one device")
    # Only allow devices the caller actually owns.
    owned = session.exec(select(Device).where(Device.owner_id == user.id)).all()
    owned_uids = {d.uid for d in owned}
    bad = [u for u in body.device_uids if u not in owned_uids]
    if bad:
        raise HTTPException(status.HTTP_403_FORBIDDEN, f"Not your devices: {bad}")
    hours = max(1, min(body.hours, 720))  # clamp 1h..30d
    grant = GuestGrant(
        owner_id=user.id,
        code=secrets.token_urlsafe(6),
        label=body.label,
        device_uids=",".join(body.device_uids),
        expires_at=utcnow() + timedelta(hours=hours),
    )
    session.add(grant)
    session.commit()
    session.refresh(grant)
    return _to_out(grant)


@router.get("", response_model=list[GuestOut])
def list_grants(user: User = Depends(get_current_user), session: Session = Depends(get_session)):
    """List the caller's active (non-expired) grants."""
    now = utcnow()
    rows = session.exec(select(GuestGrant).where(GuestGrant.owner_id == user.id)).all()
    return [_to_out(g) for g in rows if g.expires_at > now]


@router.delete("/{grant_id}", status_code=204)
def revoke_grant(
    grant_id: int, user: User = Depends(get_current_user), session: Session = Depends(get_session)
):
    g = session.get(GuestGrant, grant_id)
    if not g or g.owner_id != user.id:
        raise HTTPException(status.HTTP_404_NOT_FOUND, "Grant not found")
    session.delete(g)
    session.commit()


def _valid_grant(code: str, session: Session) -> GuestGrant:
    g = session.exec(select(GuestGrant).where(GuestGrant.code == code)).first()
    if not g:
        raise HTTPException(status.HTTP_401_UNAUTHORIZED, "Invalid code")
    if g.expires_at <= utcnow():
        raise HTTPException(status.HTTP_403_FORBIDDEN, "Code expired")
    return g


@router.get("/{code}/devices", response_model=list[str])
def guest_devices(code: str, session: Session = Depends(get_session)):
    """Guest reads which device uids their code may control."""
    g = _valid_grant(code, session)
    return [u for u in g.device_uids.split(",") if u]


@router.post("/{code}/command")
async def guest_command(code: str, body: GuestCommandIn, session: Session = Depends(get_session)):
    """Guest queues a command using their code — only for allowed devices."""
    g = _valid_grant(code, session)
    allowed = {u for u in g.device_uids.split(",") if u}
    if body.uid not in allowed:
        raise HTTPException(status.HTTP_403_FORBIDDEN, "Device not in this grant")
    if not is_relayable(body.cmd):
        # A grant says "use these devices", not "send these devices any string
        # you like". Without this the only limit on a guest was which devices.
        raise HTTPException(status.HTTP_400_BAD_REQUEST, f"Not a relayable command: {body.cmd}")
    depth = await queue_command(body.uid, {"cmd": body.cmd, "params": body.params})
    # The grant's owner is the one entitled to see their device being driven.
    await ws_manager.send_to_user(
        g.owner_id, {"type": "command_queued", "uid": body.uid, "cmd": body.cmd}
    )
    return {"queued": True, "pending": depth}
