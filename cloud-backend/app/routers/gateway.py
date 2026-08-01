"""Gateway relay — the controller drains the whole house's command queue.

WHY THIS EXISTS
---------------
`/devices/{uid}/pending` assumes each device polls the cloud with its own key.
No device can: they are on ESP-NOW and have no IP stack. Only the controller
has WiFi. So commands queued by the phone app sat in the queue forever, and
`POST /devices/{uid}/command` returned `{"queued": true}` for something that
would never happen.

The controller is the house's gateway. It authenticates once, with its own
device key, and drains the queue for every device it is responsible for. Then
it relays each command over the protocol, which is the only path those devices
have.

SCOPE
-----
A gateway drains commands for devices with the **same owner**. That is the
boundary that already exists in the data — a device belongs to a user, and a
controller belongs to the same user — and it means a gateway can never see
another household's traffic even if its key leaks.

The gateway must be claimed before it can do anything. An unclaimed
controller has no owner, so there is no house for it to act on.

STILL MISSING: IDENTITY LINKING
-------------------------------
This half is done. The firmware half is not, and it is blocked on a design
decision rather than on effort.

A command here is addressed by **cloud UID** — the public string printed on the
box, e.g. `smartyy-ab12cd34ef`. The protocol addresses devices by a 16-bit
**protocol UID** assigned at pairing. Nothing currently links the two: a device
is claimed in the app (cloud UID) and paired to the controller (protocol UID)
as two unrelated acts, so the controller receiving `smartyy-ab12cd34ef` has no
way to know which of its paired devices that is.

Three ways to close it, roughly in order of how much they change:

1. **Controller reports its directory.** After pairing, the controller POSTs
   {protocol_uid, name, type} for each device and the cloud matches them to
   claimed rows. Puts the mapping where both sides can see it; needs a new
   endpoint and a matching rule.
2. **Claim through the controller.** The claim flow goes via the controller
   instead of straight to the cloud, so it holds both identifiers from the
   start. Cleanest model, largest change to the app.
3. **Carry the protocol UID in the relay batch.** The cloud stores it on the
   Device row, set at claim time by whoever knows it. Smallest change, but
   only works if something already knows both — which is the original problem.

Until one is chosen, `/gateway/pending` is correct and tested and nothing
polls it. Deliberately not guessed at: a wrong mapping sends one device's
command to another, and one of those devices opens a door.
"""

import logging

from fastapi import APIRouter, Depends, HTTPException, status
from pydantic import BaseModel
from sqlmodel import Session, select

from .. import state
from ..clock import utcnow
from ..database import get_session
from ..models import Device
from ..security import get_current_device

router = APIRouter(prefix="/gateway", tags=["gateway"])
log = logging.getLogger("smartyy")

# Device types allowed to act as a gateway. A light must never be able to read
# the whole house's command queue, even with a valid key.
GATEWAY_TYPES = {"controller", "main_controller", "room_controller"}

# Most commands a single poll returns. Bounds the response and stops one
# enormous drain from blocking the controller's main loop.
MAX_RELAY_BATCH = 64


class RelayCommand(BaseModel):
    uid: str
    cmd: str
    params: dict = {}


class RelayBatch(BaseModel):
    commands: list[RelayCommand]
    truncated: bool = False


def get_gateway(device: Device = Depends(get_current_device)) -> Device:
    """Authenticate a controller acting for its house.

    Same credential as any device — `X-Device-Uid` and `X-Device-Key` — with
    two extra conditions: it has to be a controller, and it has to be claimed.
    """
    if device.device_type not in GATEWAY_TYPES:
        raise HTTPException(
            status.HTTP_403_FORBIDDEN,
            "This device is not a gateway",
        )
    if device.owner_id is None:
        raise HTTPException(
            status.HTTP_403_FORBIDDEN,
            "Gateway is not claimed; nothing to relay for",
        )
    return device


@router.get("/pending", response_model=RelayBatch)
async def gateway_pending(
    gateway: Device = Depends(get_gateway),
    session: Session = Depends(get_session),
):
    """Drain queued commands for every device in this gateway's house.

    Draining is destructive, as it is for a single device: once handed over,
    the commands are the gateway's responsibility. That is the same trade the
    per-device endpoint makes, and the reason both are safe to call only from
    the node that will actually act on them.
    """
    siblings = session.exec(select(Device).where(Device.owner_id == gateway.owner_id)).all()

    commands: list[RelayCommand] = []
    truncated = False

    for device in siblings:
        if device.uid == gateway.uid:
            continue  # the gateway does not relay to itself
        if len(commands) >= MAX_RELAY_BATCH:
            truncated = True
            break
        for item in await state.command_queue.pop_all(device.uid):
            commands.append(
                RelayCommand(uid=device.uid, cmd=item["cmd"], params=item.get("params", {}))
            )
            if len(commands) >= MAX_RELAY_BATCH:
                truncated = True
                break

    # Polling is also the gateway's liveness signal — it is the one node that
    # cannot report through the normal device path while it is busy relaying.
    gateway.online = True
    gateway.last_seen = utcnow()
    session.add(gateway)
    session.commit()

    if commands:
        log.info("gateway %s relaying %d command(s)", gateway.uid, len(commands))

    return RelayBatch(commands=commands, truncated=truncated)


class RelayResult(BaseModel):
    uid: str
    cmd: str
    ok: bool


@router.post("/ack")
async def gateway_ack(results: list[RelayResult], gateway: Device = Depends(get_gateway)):
    """Report what actually happened to relayed commands.

    Advisory. The gateway has already taken the commands, so this cannot undo
    anything — it exists so a failed relay is visible in the logs rather than
    disappearing silently, which is how the whole path came to be broken
    without anyone noticing.
    """
    failed = [r for r in results if not r.ok]
    for r in failed:
        log.warning("gateway %s failed to relay %s to %s", gateway.uid, r.cmd, r.uid)
    return {"received": len(results), "failed": len(failed)}
