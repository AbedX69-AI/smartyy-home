"""End-to-end smoke test of the full device lifecycle. Run: pytest -q"""
import os
os.environ["SMARTYY_DB_URL"] = "sqlite:///./test_smoke.db"
os.environ["SMARTYY_FIRMWARE_DIR"] = "./test_fw_store"

from fastapi.testclient import TestClient
from app.main import app
from app.database import init_db

init_db()  # create tables (lifespan startup doesn't run with a bare TestClient)
client = TestClient(app)


def test_full_flow():
    # health
    assert client.get("/health").json()["status"] == "ok"

    # register + login
    r = client.post("/auth/register", json={"email": "a@b.com", "password": "pw123456"})
    assert r.status_code == 201, r.text
    token = r.json()["access_token"]
    auth = {"Authorization": f"Bearer {token}"}
    assert client.get("/auth/me", headers=auth).json()["email"] == "a@b.com"

    # provision a device (manufacturing), then claim it (user)
    prov = client.post("/devices/provision",
                       json={"device_type": "sensor_node"}).json()
    uid, key, code = prov["uid"], prov["device_key"], prov["claim_code"]

    claimed = client.post("/devices/claim",
                          json={"claim_code": code, "name": "Living Room", "room": "Living"},
                          headers=auth)
    assert claimed.status_code == 200, claimed.text
    assert claimed.json()["name"] == "Living Room"

    # device pushes telemetry (device-auth headers)
    dev_hdr = {"X-Device-Uid": uid, "X-Device-Key": key}
    t = client.post("/telemetry",
                    json={"readings": {"temperature": 22.4, "co2": 610}, "fw_version": "1.2.0"},
                    headers=dev_hdr)
    assert t.status_code == 200, t.text

    # app reads history
    hist = client.get(f"/devices/{uid}/telemetry", headers=auth).json()
    assert any(h["metric"] == "temperature" and h["value"] == 22.4 for h in hist)

    # app queues a command; device pulls it
    q = client.post(f"/devices/{uid}/command",
                    json={"cmd": "ON", "params": {"level": 80}}, headers=auth)
    assert q.json()["queued"] is True
    pulled = client.get(f"/devices/{uid}/pending", headers=dev_hdr).json()
    assert pulled["commands"][0]["cmd"] == "ON"
    # queue cleared after pull
    assert client.get(f"/devices/{uid}/pending", headers=dev_hdr).json()["commands"] == []

    # bad device key rejected
    bad = client.post("/telemetry", json={"readings": {"x": 1}},
                      headers={"X-Device-Uid": uid, "X-Device-Key": "wrong"})
    assert bad.status_code == 401

    # OTA: upload firmware, then fetch manifest like the device would
    up = client.post("/ota/sensor_node",
                     data={"version": "1.2.0", "min_compatible": "1.0.0"},
                     files={"file": ("fw.bin", b"\x00\x01\x02demo", "application/octet-stream")},
                     headers=auth)
    assert up.status_code == 201, up.text
    man = client.get("/ota/sensor_node/manifest.json").json()
    assert man["version"] == "1.2.0" and man["file"].endswith(".bin")
    dl = client.get(f"/ota/sensor_node/{man['file']}")
    assert dl.status_code == 200 and dl.content == b"\x00\x01\x02demo"

    print("ALL SMOKE CHECKS PASSED")
