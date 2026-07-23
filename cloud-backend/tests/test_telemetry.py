"""Telemetry routes: device push (device-auth) + user history reads."""


def test_push_requires_device_auth(client):
    r = client.post("/telemetry", json={"readings": {"temperature": 20.0}})
    assert r.status_code == 401


def test_push_bad_key_401(client, device):
    r = client.post("/telemetry", json={"readings": {"temperature": 20.0}},
                    headers={"X-Device-Uid": device["uid"], "X-Device-Key": "nope"})
    assert r.status_code == 401


def test_push_and_read_history(client, auth, claimed_device, dev_hdr):
    uid = claimed_device["uid"]
    r = client.post("/telemetry",
                    json={"readings": {"temperature": 23.5, "humidity": 41.0},
                          "fw_version": "2.0.0"},
                    headers=dev_hdr)
    assert r.status_code == 200 and r.json()["ok"] is True

    hist = client.get(f"/devices/{uid}/telemetry", headers=auth).json()
    metrics = {h["metric"]: h["value"] for h in hist}
    assert metrics["temperature"] == 23.5
    assert metrics["humidity"] == 41.0


def test_push_marks_device_online_and_updates_fw(client, auth, claimed_device, dev_hdr):
    uid = claimed_device["uid"]
    client.post("/telemetry", json={"readings": {"t": 1.0}, "fw_version": "3.1.4"},
                headers=dev_hdr)
    dev = client.get(f"/devices/{uid}", headers=auth).json()
    assert dev["online"] is True
    assert dev["fw_version"] == "3.1.4"
    assert dev["last_seen"] is not None


def test_non_numeric_readings_skipped(client, auth, claimed_device, dev_hdr):
    uid = claimed_device["uid"]
    r = client.post("/telemetry",
                    json={"readings": {"temperature": 21.0, "status": "fine", "nested": {"x": 1}}},
                    headers=dev_hdr)
    assert r.status_code == 200
    hist = client.get(f"/devices/{uid}/telemetry", headers=auth).json()
    metrics = [h["metric"] for h in hist]
    assert "temperature" in metrics
    assert "status" not in metrics
    assert "nested" not in metrics


def test_history_metric_filter(client, auth, claimed_device, dev_hdr):
    uid = claimed_device["uid"]
    client.post("/telemetry", json={"readings": {"temperature": 20.0, "co2": 500}},
                headers=dev_hdr)
    only_co2 = client.get(f"/devices/{uid}/telemetry?metric=co2", headers=auth).json()
    assert only_co2 and all(h["metric"] == "co2" for h in only_co2)


def test_history_limit(client, auth, claimed_device, dev_hdr):
    uid = claimed_device["uid"]
    for i in range(5):
        client.post("/telemetry", json={"readings": {"n": float(i)}}, headers=dev_hdr)
    rows = client.get(f"/devices/{uid}/telemetry?limit=3", headers=auth).json()
    assert len(rows) == 3


def test_history_of_unowned_device_404(client, other_auth, claimed_device):
    r = client.get(f"/devices/{claimed_device['uid']}/telemetry", headers=other_auth)
    assert r.status_code == 404
