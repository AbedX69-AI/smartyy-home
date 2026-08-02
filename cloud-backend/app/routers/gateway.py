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

LINKING THE TWO IDENTIFIER SPACES
---------------------------------
A command is addressed by **cloud UID** — the public string on the box. The
protocol addresses by a 16-bit **protocol UID** assigned at pairing. Nothing
linked them, because claiming (in the app) and pairing (to a controller) were
two unrelated acts.

`POST /gateway/claim` makes them one act. The controller pairs a device,
learns its protocol UID, and performs the claim itself — so the cloud records
both identifiers at the only moment anything knows both.

The relay batch then carries `protocol_uid` directly. The controller needs no
lookup table and no mapping of its own: the address to send to is in the
message. A device claimed the old way has a null protocol_uid and is simply
not relayable, which is honest — nothing knows how to reach it.
"""

import logging

from fastapi import APIRouter, Depends, HTTPException, status
from pydantic import BaseModel
from sqlmodel import Session, select

from .. import state
from ..clock import utcnow
from ..database import get_session
from ..models import Device, DeviceOut, GatewayClaimIn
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
    # The address the controller actually sends to. Present because the claim
    # went through a controller, which is the only way the cloud can know it.
    protocol_uid: int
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
        if device.protocol_uid is None:
            # Claimed from the app rather than through a controller, so nothing
            # knows its wireless address. Leaving its commands queued would be
            # a queue that never drains; dropping them silently would be worse.
            if await state.command_queue.depth(device.uid):
                log.warning(
                    "device %s has queued commands but no protocol_uid — "
                    "re-claim it through a controller",
                    device.uid,
                )
            continue
        if len(commands) >= MAX_RELAY_BATCH:
            truncated = True
            break
        for item in await state.command_queue.pop_all(device.uid):
            commands.append(
                RelayCommand(
                    uid=device.uid,
                    protocol_uid=device.protocol_uid,
                    cmd=item["cmd"],
                    params=item.get("params", {}),
                )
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


@router.post("/claim", response_model=DeviceOut)
def gateway_claim(
    body: GatewayClaimIn,
    gateway: Device = Depends(get_gateway),
    session: Session = Depends(get_session),
):
    """Claim a device on behalf of the gateway's owner, recording its address.

    This is the flow that makes remote control possible. The controller has
    just paired the device and is the only thing that knows its protocol UID;
    it claims with both identifiers, and the pair is stored together.

    The device joins the gateway's owner, not some separately-authenticated
    user: physical access to the controller is what authorises pairing in the
    first place, so re-proving it here would be theatre.
    """
    device = session.exec(select(Device).where(Device.claim_code == body.claim_code)).first()
    if not device:
        raise HTTPException(status.HTTP_404_NOT_FOUND, "Unknown claim code")

    if device.owner_id is not None and device.owner_id != gateway.owner_id:
        raise HTTPException(status.HTTP_409_CONFLICT, "Device belongs to another household")

    if device.uid == gateway.uid:
        raise HTTPException(status.HTTP_400_BAD_REQUEST, "A gateway cannot claim itself")

    # A protocol UID is unique within one house. Reusing one would silently
    # redirect an existing device's commands to a new device.
    clash = session.exec(
        select(Device).where(
            Device.owner_id == gateway.owner_id,
            Device.protocol_uid == body.protocol_uid,
            Device.uid != device.uid,
        )
    ).first()
    if clash:
        raise HTTPException(
            status.HTTP_409_CONFLICT,
            f"protocol_uid {body.protocol_uid} is already used by {clash.uid}",
        )

    device.owner_id = gateway.owner_id
    device.protocol_uid = body.protocol_uid
    if body.name:
        device.name = body.name
    if body.room:
        device.room = body.room

    session.add(device)
    session.commit()
    session.refresh(device)

    log.info(
        "gateway %s claimed %s as protocol uid 0x%04X",
        gateway.uid,
        device.uid,
        body.protocol_uid,
    )
    return DeviceOut(**device.model_dump())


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
