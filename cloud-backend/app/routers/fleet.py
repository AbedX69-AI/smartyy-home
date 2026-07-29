"""Internal fleet view — read-only device state for the ops/support panel.

WHY THIS EXISTS
---------------
The admin panel used to run its own ``POST /heartbeat`` endpoint that ESP32
controllers phoned home to directly. That made it a second device API with a
second device table, and the two could disagree about whether a device was
online, what firmware it ran, or whether it existed at all.

The cloud backend is now the single device API. The admin panel mirrors what
it needs from here instead of being told independently.

BOUNDARY
--------
Read-only, deliberately. Support staff observe device state; they change
customers, installations and tickets, which are the admin panel's own domain
and have no representation here. Nothing in this router writes.

Authentication is the shared ``X-Fleet-Key`` header rather than a user JWT,
because the caller is a service, not a person. See
docs/architecture/BACKEND-BOUNDARY.md.
"""
from datetime import datetime, timedelta
from typing import Optional

from fastapi import APIRouter, Depends, Query
from pydantic import BaseModel
from sqlmodel import Session, select

from ..database import get_session
from ..models import Device, Telemetry, User
from ..security import require_fleet_key

router = APIRouter(prefix="/fleet", tags=["fleet"],
                   dependencies=[Depends(require_fleet_key)])


class FleetDevice(BaseModel):
    """One device, as the ops panel needs to see it."""

    uid: str
    device_type: str
    name: str
    room: str
    fw_version: str
    hw_revision: str
    online: bool
    last_seen: Optional[datetime] = None
    claimed: bool
    owner_email: Optional[str] = None
    created_at: datetime


class FleetSummary(BaseModel):
    """Counts for the ops dashboard, computed server-side.

    Returned alongside the device list so the panel does not have to pull the
    whole fleet just to render four numbers.
    """

    total: int
    online: int
    offline: int
    unclaimed: int


class FleetPage(BaseModel):
    summary: FleetSummary
    devices: list[FleetDevice]


@router.get("", response_model=FleetPage)
def fleet(
    session: Session = Depends(get_session),
    online: Optional[bool] = Query(None, description="Filter by online state"),
    device_type: Optional[str] = Query(None),
    claimed: Optional[bool] = Query(None),
    limit: int = Query(500, ge=1, le=2000),
    offset: int = Query(0, ge=0),
):
    """List devices with ownership resolved, for the support panel.

    Paginated with a hard ceiling: an ops tool asking for "everything" on a
    large fleet should not be able to pull the entire device table into one
    response.
    """
    stmt = select(Device)
    if device_type:
        stmt = stmt.where(Device.device_type == device_type)
    if online is not None:
        stmt = stmt.where(Device.online == online)
    if claimed is not None:
        stmt = (stmt.where(Device.owner_id.is_not(None)) if claimed
                else stmt.where(Device.owner_id.is_(None)))

    devices = session.exec(stmt.offset(offset).limit(limit)).all()

    # Resolve owner emails in one query rather than one per device.
    owner_ids = {d.owner_id for d in devices if d.owner_id is not None}
    emails: dict[int, str] = {}
    if owner_ids:
        for user in session.exec(select(User).where(User.id.in_(owner_ids))).all():
            emails[user.id] = user.email

    rows = [
        FleetDevice(
            uid=d.uid,
            device_type=d.device_type,
            name=d.name,
            room=d.room,
            fw_version=d.fw_version,
            hw_revision=d.hw_revision,
            online=d.online,
            last_seen=d.last_seen,
            claimed=d.owner_id is not None,
            owner_email=emails.get(d.owner_id) if d.owner_id else None,
            created_at=d.created_at,
        )
        for d in devices
    ]

    # Summary counts the whole fleet, not just this page — otherwise the
    # dashboard's totals would change as staff paged through.
    every = session.exec(select(Device)).all()
    summary = FleetSummary(
        total=len(every),
        online=sum(1 for d in every if d.online),
        offline=sum(1 for d in every if not d.online),
        unclaimed=sum(1 for d in every if d.owner_id is None),
    )
    return FleetPage(summary=summary, devices=rows)


class FleetHealth(BaseModel):
    """A device's recent telemetry health, for triaging a support ticket."""

    uid: str
    online: bool
    last_seen: Optional[datetime] = None
    readings_24h: int
    metrics: list[str]


@router.get("/{uid}/health", response_model=FleetHealth)
def device_health(uid: str, session: Session = Depends(get_session)):
    """Recent telemetry volume for one device.

    A device that is nominally online but has stopped reporting is the usual
    shape of a real fault, and it is invisible from the online flag alone.
    """
    device = session.exec(select(Device).where(Device.uid == uid)).first()
    if device is None:
        # Deliberately not a 404 with detail: the fleet key holder is trusted,
        # but an unknown uid is a normal outcome when a support agent pastes
        # something wrong, and an empty health record reads better than an error.
        return FleetHealth(uid=uid, online=False, readings_24h=0, metrics=[])

    since = datetime.utcnow() - timedelta(hours=24)
    recent = session.exec(
        select(Telemetry)
        .where(Telemetry.device_uid == uid)
        .where(Telemetry.ts >= since)
    ).all()

    return FleetHealth(
        uid=uid,
        online=device.online,
        last_seen=device.last_seen,
        readings_24h=len(recent),
        metrics=sorted({r.metric for r in recent}),
    )
