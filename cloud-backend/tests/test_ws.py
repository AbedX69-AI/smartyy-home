"""WebSocket route: authenticated handshake + owner-scoped pushes.

These tests used to connect anonymously and assert a global broadcast. That
was the bug, not the contract — see test_ws_isolation.py. The socket now needs
a token, and a message only reaches the user who owns the device it concerns.
"""


def test_ws_hello(client, user_token):
    with client.websocket_connect(f"/ws/app?token={user_token}") as ws:
        hello = ws.receive_json()
        assert hello["type"] == "hello"


def test_ws_receives_telemetry_for_own_device(client, user_token, claimed_device, dev_hdr):
    with client.websocket_connect(f"/ws/app?token={user_token}") as ws:
        assert ws.receive_json()["type"] == "hello"
        client.post("/telemetry", json={"readings": {"temperature": 25.0}}, headers=dev_hdr)
        msg = ws.receive_json()
        assert msg["type"] == "telemetry"
        assert msg["uid"] == claimed_device["uid"]
        assert msg["readings"]["temperature"] == 25.0


def test_ws_receives_command_queued_for_own_device(client, auth, user_token, claimed_device):
    uid = claimed_device["uid"]
    with client.websocket_connect(f"/ws/app?token={user_token}") as ws:
        assert ws.receive_json()["type"] == "hello"
        client.post(f"/devices/{uid}/command", json={"cmd": "ON", "params": {}}, headers=auth)
        msg = ws.receive_json()
        assert msg["type"] == "command_queued"
        assert msg["uid"] == uid
        assert msg["cmd"] == "ON"


def test_ws_same_user_on_two_devices_both_get_it(client, auth, user_token, claimed_device):
    """Phone and tablet, one account. Both sockets should see the event."""
    uid = claimed_device["uid"]
    with (
        client.websocket_connect(f"/ws/app?token={user_token}") as ws1,
        client.websocket_connect(f"/ws/app?token={user_token}") as ws2,
    ):
        ws1.receive_json()  # hello
        ws2.receive_json()  # hello
        client.post(f"/devices/{uid}/command", json={"cmd": "OFF", "params": {}}, headers=auth)
        assert ws1.receive_json()["cmd"] == "OFF"
        assert ws2.receive_json()["cmd"] == "OFF"
