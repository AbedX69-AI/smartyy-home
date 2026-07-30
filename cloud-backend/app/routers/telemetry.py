"""Telemetry: devices push readings (device-auth); app reads history (user-auth)."""

from fastapi import APIRouter, Depends, HTTPException, status
from sqlmodel import Session, select

from ..clock import utcnow
from ..database import get_session
from ..models import Device, Telemetry, TelemetryIn, User
from ..security import get_current_device, get_current_user
from ..state import ws_manager

router = APIRouter(tags=["telemetry"])


@router.post("/telemetry")
async def push_telemetry(
    body: TelemetryIn,
    device: Device = Depends(get_current_device),
    session: Session = Depends(get_session),
):
    """Called by the device with its X-Device-Uid / X-Device-Key headers."""
    now = utcnow()
    for metric, value in body.readings.items():
        try:
            v = float(value)
        except (TypeError, ValueError):
            continue  # skip non-numeric metrics in this scaffold
        session.add(Telemetry(device_uid=device.uid, metric=metric, value=v, ts=now))
    device.online = True
    device.last_seen = now
    if body.fw_version:
        device.fw_version = body.fw_version
    session.add(device)
    session.commit()
    # To the owner only. Broadcasting this put every household's readings on
    # every open socket.
    await ws_manager.send_to_user(
        device.owner_id,
        {"type": "telemetry", "uid": device.uid, "readings": body.readings, "ts": now.isoformat()},
    )
    return {"ok": True}


@router.get("/devices/{uid}/telemetry")
def history(
    uid: str,
    metric: str | None = None,
    limit: int = 100,
    user: User = Depends(get_current_user),
    session: Session = Depends(get_session),
):
    dev = session.exec(select(Device).where(Device.uid == uid)).first()
    if not dev or dev.owner_id != user.id:
        raise HTTPException(status.HTTP_404_NOT_FOUND, "Device not found")
    q = select(Telemetry).where(Telemetry.device_uid == uid)
    if metric:
        q = q.where(Telemetry.metric == metric)
    q = q.order_by(Telemetry.ts.desc()).limit(min(limit, 1000))
    rows = session.exec(q).all()
    return [{"metric": r.metric, "value": r.value, "ts": r.ts.isoformat()} for r in rows]
