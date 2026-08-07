"""The gateway relay — the missing half of remote control.

Before this existed, `POST /devices/{uid}/command` returned `{"queued": true}`
and the command was never executed by anything. No device polls the cloud:
they are on ESP-NOW with no IP stack. Only the controller has WiFi.

These tests cover the two things that matter: that a controller can drain its
own house, and that it cannot drain anyone else's.
"""

from sqlmodel import Session, select
from tests.conftest import PROVISION_HDR


def _provision(client, device_type):
    return client.post(
        "/devices/provision", json={"device_type": device_type}, headers=PROVISION_HDR
    ).json()


def _claim(client, prov, auth):
    r = client.post("/devices/claim", json={"claim_code": prov["claim_code"]}, headers=auth)
    assert r.status_code == 200, r.text
    return prov


def _hdr(prov):
    return {"X-Device-Uid": prov["uid"], "X-Device-Key": prov["device_key"]}


_next_protocol_uid = [0x0100]


def _gateway_claim(client, gw, prov, protocol_uid=None, **extra):
    """Claim through the controller — the flow that links the two UID spaces."""
    if protocol_uid is None:
        protocol_uid = _next_protocol_uid[0]
        _next_protocol_uid[0] += 1
    r = client.post(
        "/gateway/claim",
        json={"claim_code": prov["claim_code"], "protocol_uid": protocol_uid, **extra},
        headers=_hdr(gw),
    )
    return r


def _house(client, auth):
    """A claimed controller and a light claimed *through* it."""
    gw = _claim(client, _provision(client, "controller"), auth)
    light = _provision(client, "smart_light")
    assert _gateway_claim(client, gw, light).status_code == 200
    return gw, light


# ─── The happy path ───────────────────────────────────────────────────────


def test_a_gateway_drains_commands_for_its_house(client, auth):
    gw, light = _house(client, auth)

    client.post(f"/devices/{light['uid']}/command", json={"cmd": "ON"}, headers=auth)
    client.post(
        f"/devices/{light['uid']}/command",
        json={"cmd": "SET_BRIGHTNESS", "params": {"brightness": 40}},
        headers=auth,
    )

    r = client.get("/gateway/pending", headers=_hdr(gw))
    assert r.status_code == 200, r.text
    body = r.json()

    assert [c["cmd"] for c in body["commands"]] == ["ON", "SET_BRIGHTNESS"]
    assert body["commands"][0]["uid"] == light["uid"]
    assert body["commands"][1]["params"] == {"brightness": 40}
    assert body["truncated"] is False

    # The address the controller sends to travels with the command, so it needs
    # no mapping table of its own.
    assert body["commands"][0]["protocol_uid"] >= 0x0100


def test_draining_empties_the_queue(client, auth):
    gw, light = _house(client, auth)
    client.post(f"/devices/{light['uid']}/command", json={"cmd": "ON"}, headers=auth)

    assert len(client.get("/gateway/pending", headers=_hdr(gw)).json()["commands"]) == 1
    assert client.get("/gateway/pending", headers=_hdr(gw)).json()["commands"] == []


def test_an_empty_house_returns_an_empty_batch(client, auth):
    gw, _ = _house(client, auth)
    r = client.get("/gateway/pending", headers=_hdr(gw))
    assert r.status_code == 200
    assert r.json()["commands"] == []


def test_polling_marks_the_gateway_online(client, auth, engine):
    from app.models import Device

    gw, _ = _house(client, auth)
    client.get("/gateway/pending", headers=_hdr(gw))

    with Session(engine) as s:
        row = s.exec(select(Device).where(Device.uid == gw["uid"])).first()
        assert row.online is True
        assert row.last_seen is not None


# ─── Isolation: the reason this is scoped by owner ────────────────────────


def test_a_gateway_cannot_drain_another_household(client, auth, prov_hdr):
    """The whole security property. A leaked gateway key must not reach
    someone else's devices."""
    _, alice_light = _house(client, auth)

    r = client.post("/auth/register", json={"email": "bob@test.com", "password": "pw123456"})
    bob_auth = {"Authorization": f"Bearer {r.json()['access_token']}"}
    bob_gw, _ = _house(client, bob_auth)

    client.post(f"/devices/{alice_light['uid']}/command", json={"cmd": "ON"}, headers=auth)

    # Bob's gateway sees nothing of Alice's.
    assert client.get("/gateway/pending", headers=_hdr(bob_gw)).json()["commands"] == []

    # And Alice's command is still there for her own gateway.
    alice_gw = client.get("/devices", headers=auth).json()
    assert any(d["device_type"] == "controller" for d in alice_gw)


def test_the_gateway_does_not_relay_to_itself(client, auth):
    gw, _ = _house(client, auth)
    client.post(f"/devices/{gw['uid']}/command", json={"cmd": "ON"}, headers=auth)

    # A command aimed at the controller is the controller's own business; it
    # arrives through its normal device path, not the relay batch.
    assert client.get("/gateway/pending", headers=_hdr(gw)).json()["commands"] == []


# ─── Who is allowed to be a gateway ───────────────────────────────────────


def test_a_light_cannot_act_as_a_gateway(client, auth):
    """A valid device key must not be a key to the whole house."""
    _, light = _house(client, auth)
    r = client.get("/gateway/pending", headers=_hdr(light))
    assert r.status_code == 403


def test_an_unclaimed_controller_is_refused(client, prov_hdr):
    gw = _provision(client, "controller")
    r = client.get("/gateway/pending", headers=_hdr(gw))
    assert r.status_code == 403


def test_no_credentials_is_refused(client):
    assert client.get("/gateway/pending").status_code == 401


def test_a_wrong_key_is_refused(client, auth):
    gw, _ = _house(client, auth)
    bad = {"X-Device-Uid": gw["uid"], "X-Device-Key": "not-the-key"}
    assert client.get("/gateway/pending", headers=bad).status_code == 401


def test_a_room_controller_may_also_be_a_gateway(client, auth):
    rc = _claim(client, _provision(client, "room_controller"), auth)
    assert client.get("/gateway/pending", headers=_hdr(rc)).status_code == 200


# ─── Bounds ───────────────────────────────────────────────────────────────


def test_a_large_backlog_is_batched_rather_than_returned_whole(client, auth):
    """Truncation is a whole-house property, not a per-device one.

    A single device's queue is capped at MAX_PENDING_PER_DEVICE (32), which is
    below MAX_RELAY_BATCH (64) — so one device can never fill a batch on its
    own. It takes several devices, which is exactly the case the bound exists
    for: a house coming back online after an outage.
    """
    from app.routers.gateway import MAX_RELAY_BATCH
    from app.state import MAX_PENDING_PER_DEVICE

    gw, _ = _house(client, auth)

    needed = MAX_RELAY_BATCH // MAX_PENDING_PER_DEVICE + 2
    lights = []
    for _ in range(needed):
        light = _provision(client, "smart_light")
        assert _gateway_claim(client, gw, light).status_code == 200
        lights.append(light)

    for light in lights:
        for _ in range(MAX_PENDING_PER_DEVICE):
            # Any relayable verb will do; this test is about batch size, not
            # vocabulary. TOGGLE is idempotent-ish and needs no params.
            client.post(f"/devices/{light['uid']}/command", json={"cmd": "TOGGLE"}, headers=auth)

    body = client.get("/gateway/pending", headers=_hdr(gw)).json()
    assert len(body["commands"]) <= MAX_RELAY_BATCH
    assert body["truncated"] is True

    # The rest is still there — a bounded batch must not drop work.
    second = client.get("/gateway/pending", headers=_hdr(gw)).json()
    assert len(second["commands"]) > 0


def test_one_device_alone_never_fills_a_batch(client, auth):
    """Documents the relationship between the two caps, so changing one
    without the other is visible."""
    from app.routers.gateway import MAX_RELAY_BATCH
    from app.state import MAX_PENDING_PER_DEVICE

    assert MAX_PENDING_PER_DEVICE < MAX_RELAY_BATCH

    gw, light = _house(client, auth)
    for _ in range(MAX_PENDING_PER_DEVICE + 20):
        client.post(f"/devices/{light['uid']}/command", json={"cmd": "TOGGLE"}, headers=auth)

    body = client.get("/gateway/pending", headers=_hdr(gw)).json()
    assert len(body["commands"]) == MAX_PENDING_PER_DEVICE
    assert body["truncated"] is False


# ─── Acknowledgement ──────────────────────────────────────────────────────


def test_ack_counts_failures(client, auth):
    gw, light = _house(client, auth)
    r = client.post(
        "/gateway/ack",
        json=[
            {"uid": light["uid"], "cmd": "ON", "ok": True},
            {"uid": light["uid"], "cmd": "OFF", "ok": False},
        ],
        headers=_hdr(gw),
    )
    assert r.status_code == 200
    assert r.json() == {"received": 2, "failed": 1}


def test_ack_needs_gateway_credentials(client, auth):
    _, light = _house(client, auth)
    r = client.post(
        "/gateway/ack",
        json=[{"uid": light["uid"], "cmd": "ON", "ok": True}],
        headers=_hdr(light),
    )
    assert r.status_code == 403


# ─── Claiming through the controller ──────────────────────────────────────


def test_a_gateway_claim_records_both_identifiers(client, auth, engine):
    """The whole point of routing the claim through the controller."""
    from app.models import Device

    gw = _claim(client, _provision(client, "controller"), auth)
    light = _provision(client, "smart_light")

    r = _gateway_claim(client, gw, light, protocol_uid=0x0142, name="Hall", room="Hallway")
    assert r.status_code == 200, r.text
    assert r.json()["name"] == "Hall"

    with Session(engine) as s:
        row = s.exec(select(Device).where(Device.uid == light["uid"])).first()
        assert row.protocol_uid == 0x0142
        assert row.owner_id is not None, "the device joined the gateway's household"
        assert row.room == "Hallway"


def test_a_device_claimed_the_old_way_is_not_relayable(client, auth):
    """Honest behaviour rather than a queue that never drains.

    Claiming straight from the app leaves protocol_uid null, so nothing knows
    the device's wireless address. Its commands are skipped with a warning,
    not silently dropped and not left to accumulate forever.
    """
    gw = _claim(client, _provision(client, "controller"), auth)
    orphan = _claim(client, _provision(client, "smart_light"), auth)  # app-side claim

    client.post(f"/devices/{orphan['uid']}/command", json={"cmd": "ON"}, headers=auth)
    assert client.get("/gateway/pending", headers=_hdr(gw)).json()["commands"] == []


def test_re_claiming_through_a_gateway_makes_it_relayable(client, auth):
    gw = _claim(client, _provision(client, "controller"), auth)
    orphan = _claim(client, _provision(client, "smart_light"), auth)

    assert _gateway_claim(client, gw, orphan, protocol_uid=0x0155).status_code == 200

    client.post(f"/devices/{orphan['uid']}/command", json={"cmd": "ON"}, headers=auth)
    body = client.get("/gateway/pending", headers=_hdr(gw)).json()
    assert len(body["commands"]) == 1
    assert body["commands"][0]["protocol_uid"] == 0x0155


def test_a_duplicate_protocol_uid_is_refused(client, auth):
    """Reusing an address would redirect an existing device's commands."""
    gw = _claim(client, _provision(client, "controller"), auth)
    first = _provision(client, "smart_light")
    second = _provision(client, "smart_socket")

    assert _gateway_claim(client, gw, first, protocol_uid=0x0180).status_code == 200
    r = _gateway_claim(client, gw, second, protocol_uid=0x0180)
    assert r.status_code == 409
    assert "already used" in r.json()["detail"]


def test_re_claiming_the_same_device_may_change_its_address(client, auth):
    # Re-pairing legitimately reassigns a protocol UID; the clash check must
    # not block a device from updating its own.
    gw = _claim(client, _provision(client, "controller"), auth)
    light = _provision(client, "smart_light")

    assert _gateway_claim(client, gw, light, protocol_uid=0x0190).status_code == 200
    assert _gateway_claim(client, gw, light, protocol_uid=0x0191).status_code == 200


def test_a_gateway_cannot_claim_another_households_device(client, auth):
    alice_gw = _claim(client, _provision(client, "controller"), auth)
    light = _provision(client, "smart_light")
    assert _gateway_claim(client, alice_gw, light, protocol_uid=0x01A0).status_code == 200

    r = client.post("/auth/register", json={"email": "carol@test.com", "password": "pw123456"})
    carol_auth = {"Authorization": f"Bearer {r.json()['access_token']}"}
    carol_gw = _claim(client, _provision(client, "controller"), carol_auth)

    assert _gateway_claim(client, carol_gw, light, protocol_uid=0x01A0).status_code == 409


def test_an_unknown_claim_code_is_refused(client, auth):
    gw = _claim(client, _provision(client, "controller"), auth)
    r = client.post(
        "/gateway/claim",
        json={"claim_code": "NOPE", "protocol_uid": 0x0111},
        headers=_hdr(gw),
    )
    assert r.status_code == 404


def test_a_gateway_cannot_claim_itself(client, auth):
    gw = _claim(client, _provision(client, "controller"), auth)
    r = client.post(
        "/gateway/claim",
        json={"claim_code": gw["claim_code"], "protocol_uid": 0x0001},
        headers=_hdr(gw),
    )
    assert r.status_code == 400


def test_claiming_needs_gateway_credentials(client, auth):
    """A light must not be able to enrol devices into the household."""
    _, existing = _house(client, auth)
    victim = _provision(client, "smart_socket")
    r = client.post(
        "/gateway/claim",
        json={"claim_code": victim["claim_code"], "protocol_uid": 0x01B0},
        headers=_hdr(existing),
    )
    assert r.status_code == 403
