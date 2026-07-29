"""WebSocket route: hello handshake + broadcasts on telemetry/commands."""


def test_ws_hello(client):
    with client.websocket_connect("/ws/app") as ws:
        hello = ws.receive_json()
        assert hello["type"] == "hello"


def test_ws_receives_telemetry_broadcast(client, claimed_device, dev_hdr):
    with client.websocket_connect("/ws/app") as ws:
        assert ws.receive_json()["type"] == "hello"
        client.post("/telemetry", json={"readings": {"temperature": 25.0}}, headers=dev_hdr)
        msg = ws.receive_json()
        assert msg["type"] == "telemetry"
        assert msg["uid"] == claimed_device["uid"]
        assert msg["readings"]["temperature"] == 25.0


def test_ws_receives_command_queued_broadcast(client, auth, claimed_device):
    uid = claimed_device["uid"]
    with client.websocket_connect("/ws/app") as ws:
        assert ws.receive_json()["type"] == "hello"
        client.post(f"/devices/{uid}/command", json={"cmd": "ON", "params": {}}, headers=auth)
        msg = ws.receive_json()
        assert msg["type"] == "command_queued"
        assert msg["uid"] == uid
        assert msg["cmd"] == "ON"


def test_ws_two_clients_both_get_broadcast(client, auth, claimed_device):
    uid = claimed_device["uid"]
    with client.websocket_connect("/ws/app") as ws1, \
         client.websocket_connect("/ws/app") as ws2:
        ws1.receive_json()   # hello
        ws2.receive_json()   # hello
        client.post(f"/devices/{uid}/command", json={"cmd": "OFF", "params": {}}, headers=auth)
        assert ws1.receive_json()["cmd"] == "OFF"
        assert ws2.receive_json()["cmd"] == "OFF"
