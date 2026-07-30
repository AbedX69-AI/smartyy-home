"""The realtime socket must not hand one household's data to another.

/ws/app broadcasts telemetry. Two things have to hold:

  1. You cannot connect without proving who you are.
  2. Once connected, you only see devices you own.

Both were false before: the endpoint took anyone, and ws_manager.broadcast()
fanned every reading out to every open socket.
"""

from tests.conftest import PROVISION_HDR


def _claimed_device(client, auth, device_type="sensor_node"):
    """Provision a device and claim it for whoever `auth` is."""
    prov = client.post(
        "/devices/provision", json={"device_type": device_type}, headers=PROVISION_HDR
    ).json()
    r = client.post("/devices/claim", json={"claim_code": prov["claim_code"]}, headers=auth)
    assert r.status_code in (200, 201), r.text
    return prov


def _push(client, prov, temp):
    return client.post(
        "/telemetry",
        json={"readings": {"temperature": temp}},
        headers={"X-Device-Uid": prov["uid"], "X-Device-Key": prov["device_key"]},
    )


def test_ws_rejects_a_connection_with_no_token(client):
    import pytest
    from starlette.websockets import WebSocketDisconnect

    with pytest.raises(WebSocketDisconnect), client.websocket_connect("/ws/app") as ws:
        ws.receive_json()


def test_ws_rejects_a_garbage_token(client):
    import pytest
    from starlette.websockets import WebSocketDisconnect

    with (
        pytest.raises(WebSocketDisconnect),
        client.websocket_connect("/ws/app?token=not-a-jwt") as ws,
    ):
        ws.receive_json()


def test_owner_sees_their_own_device(client, auth, user_token):
    prov = _claimed_device(client, auth)
    with client.websocket_connect(f"/ws/app?token={user_token}") as ws:
        assert ws.receive_json()["type"] == "hello"
        _push(client, prov, 21.5)
        msg = ws.receive_json()
        assert msg["type"] == "telemetry"
        assert msg["uid"] == prov["uid"]
        assert msg["readings"]["temperature"] == 21.5


def test_a_stranger_does_not_see_someone_elses_telemetry(client, auth, other_auth, user_token):
    """The cross-tenant leak. Mallory is authenticated but owns nothing."""
    alice_device = _claimed_device(client, auth)

    r = client.post("/auth/register", json={"email": "mallory@test.com", "password": "pw123456"})
    mallory_token = r.json()["access_token"]
    mallory_device = _claimed_device(
        client, {"Authorization": f"Bearer {mallory_token}"}, "smart_light"
    )

    with client.websocket_connect(f"/ws/app?token={mallory_token}") as ws:
        assert ws.receive_json()["type"] == "hello"

        # Alice's device reports. Mallory must not receive it.
        _push(client, alice_device, 30.0)
        # Mallory's own device reports right after.
        _push(client, mallory_device, 18.0)

        # The first thing Mallory sees must be his own reading, not Alice's.
        msg = ws.receive_json()
        assert msg["uid"] == mallory_device["uid"], f"leaked another user's device: {msg}"
        assert msg["readings"]["temperature"] == 18.0


def test_guest_command_events_stay_with_the_owner(client, auth, user_token):
    """A queued command is the owner's business, not every logged-in user's."""
    alice_device = _claimed_device(client, auth)

    r = client.post("/auth/register", json={"email": "bystander@test.com", "password": "pw123456"})
    bystander_token = r.json()["access_token"]
    bystander_device = _claimed_device(
        client, {"Authorization": f"Bearer {bystander_token}"}, "smart_light"
    )

    grant = client.post(
        "/guests", json={"device_uids": [alice_device["uid"]], "hours": 1}, headers=auth
    ).json()

    with client.websocket_connect(f"/ws/app?token={bystander_token}") as ws:
        assert ws.receive_json()["type"] == "hello"

        # A guest of Alice's acts on Alice's device.
        client.post(
            f"/guests/{grant['code']}/command", json={"uid": alice_device["uid"], "cmd": "ON"}
        )
        # Then the bystander's own device reports.
        _push(client, bystander_device, 19.0)

        # Reading the socket must skip straight to the bystander's own event.
        msg = ws.receive_json()
        assert msg["uid"] == bystander_device["uid"], f"leaked another user's event: {msg}"


def test_owner_sees_command_events_for_their_own_device(client, auth, user_token):
    prov = _claimed_device(client, auth)
    grant = client.post(
        "/guests", json={"device_uids": [prov["uid"]], "hours": 1}, headers=auth
    ).json()

    with client.websocket_connect(f"/ws/app?token={user_token}") as ws:
        assert ws.receive_json()["type"] == "hello"
        client.post(f"/guests/{grant['code']}/command", json={"uid": prov["uid"], "cmd": "ON"})
        msg = ws.receive_json()
        assert msg["type"] == "command_queued"
        assert msg["uid"] == prov["uid"]
