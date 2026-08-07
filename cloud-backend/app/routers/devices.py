"""Device provisioning, claiming/pairing, listing, control."""

import secrets

from fastapi import APIRouter, Depends, HTTPException, status
from sqlmodel import Session, select

# Import the module, not the names: start_state() rebinds command_queue at
# startup, and `from ..state import command_queue` would have captured the
# in-memory instance forever.
from .. import state
from ..commands import is_relayable
from ..database import get_session
from ..models import (
    ClaimIn,
    CommandIn,
    Device,
    DeviceOut,
    DevicePatch,
    ProvisionIn,
    ProvisionOut,
    User,
)
from ..security import (
    get_current_device,
    get_current_user,
    hash_device_key,
    new_claim_code,
    new_secret,
    require_provision_key,
)
from ..state import queue_command, ws_manager

router = APIRouter(prefix="/devices", tags=["devices"])


def _uid() -> str:
    return "smartyy-" + secrets.token_hex(5)


@router.post(
    "/provision",
    response_model=ProvisionOut,
    status_code=201,
    dependencies=[Depends(require_provision_key)],
)
def provision(body: ProvisionIn, session: Session = Depends(get_session)):
    """Manufacturing step: mint a device identity + secret. Requires the
    X-Provision-Key header (shared manufacturing secret). The device_key is
    returned ONCE here and flashed into the unit (never stored in plaintext app-side)."""
    # The plaintext key exists only in this function and in the response. Only
    # its hash is persisted, so this is the one and only chance to read it.
    device_key = new_secret()
    dev = Device(
        uid=_uid(),
        device_type=body.device_type,
        hw_revision=body.hw_revision,
        claim_code=new_claim_code(),
        device_key=hash_device_key(device_key),
    )
    session.add(dev)
    session.commit()
    session.refresh(dev)
    return ProvisionOut(uid=dev.uid, claim_code=dev.claim_code, device_key=device_key)


@router.post("/claim", response_model=DeviceOut)
def claim(
    body: ClaimIn, user: User = Depends(get_current_user), session: Session = Depends(get_session)
):
    dev = session.exec(select(Device).where(Device.claim_code == body.claim_code)).first()
    if not dev:
        raise HTTPException(status.HTTP_404_NOT_FOUND, "Unknown claim code")
    if dev.owner_id and dev.owner_id != user.id:
        raise HTTPException(status.HTTP_409_CONFLICT, "Device already claimed")
    dev.owner_id = user.id
    if body.name:
        dev.name = body.name
    if body.room:
        dev.room = body.room
    session.add(dev)
    session.commit()
    session.refresh(dev)
    return DeviceOut(**dev.model_dump())


@router.get("", response_model=list[DeviceOut])
def my_devices(user: User = Depends(get_current_user), session: Session = Depends(get_session)):
    rows = session.exec(select(Device).where(Device.owner_id == user.id)).all()
    return [DeviceOut(**d.model_dump()) for d in rows]


def _owned(uid: str, user: User, session: Session) -> Device:
    dev = session.exec(select(Device).where(Device.uid == uid)).first()
    if not dev or dev.owner_id != user.id:
        raise HTTPException(status.HTTP_404_NOT_FOUND, "Device not found")
    return dev


@router.get("/{uid}", response_model=DeviceOut)
def get_device(
    uid: str, user: User = Depends(get_current_user), session: Session = Depends(get_session)
):
    return DeviceOut(**_owned(uid, user, session).model_dump())


@router.patch("/{uid}", response_model=DeviceOut)
def patch_device(
    uid: str,
    body: DevicePatch,
    user: User = Depends(get_current_user),
    session: Session = Depends(get_session),
):
    dev = _owned(uid, user, session)
    if body.name is not None:
        dev.name = body.name
    if body.room is not None:
        dev.room = body.room
    session.add(dev)
    session.commit()
    session.refresh(dev)
    return DeviceOut(**dev.model_dump())


@router.post("/{uid}/command")
async def send_command(
    uid: str,
    body: CommandIn,
    user: User = Depends(get_current_user),
    session: Session = Depends(get_session),
):
    """Queue a command for the device (remote-control path). When on the same
    LAN the app talks to the device directly; this is the away-from-home relay."""
    _owned(uid, user, session)
    if not is_relayable(body.cmd):
        # Rejected here rather than queued and dropped at the house. A caller
        # with a typo used to get {"queued": true} and no effect.
        raise HTTPException(status.HTTP_400_BAD_REQUEST, f"Not a relayable command: {body.cmd}")
    depth = await queue_command(uid, {"cmd": body.cmd, "params": body.params})
    await ws_manager.send_to_user(user.id, {"type": "command_queued", "uid": uid, "cmd": body.cmd})
    return {"queued": True, "pending": depth}


@router.get("/{uid}/pending")
async def fetch_pending(uid: str, device: Device = Depends(get_current_device)):
    """Device polls this (device-auth) to pull and clear its queued commands."""
    if device.uid != uid:
        raise HTTPException(status.HTTP_403_FORBIDDEN, "UID mismatch")
    return {"commands": await state.command_queue.pop_all(uid)}
