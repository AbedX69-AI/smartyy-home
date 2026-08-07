"""Device routes: provision, claim, list, get, patch, command queue, pending."""


def test_provision_mints_identity(client, prov_hdr):
    r = client.post(
        "/devices/provision",
        json={"device_type": "smart_light", "hw_revision": "B"},
        headers=prov_hdr,
    )
    assert r.status_code == 201
    body = r.json()
    assert body["uid"].startswith("smartyy-")
    assert len(body["claim_code"]) == 8
    assert body["device_key"]


def test_provision_without_key_401(client):
    r = client.post("/devices/provision", json={"device_type": "smart_light"})
    assert r.status_code == 401


def test_provision_wrong_key_401(client):
    r = client.post(
        "/devices/provision",
        json={"device_type": "smart_light"},
        headers={"X-Provision-Key": "wrong"},
    )
    assert r.status_code == 401


def test_claim_unknown_code_404(client, auth):
    r = client.post("/devices/claim", json={"claim_code": "DEADBEEF"}, headers=auth)
    assert r.status_code == 404


def test_claim_requires_auth(client, device):
    r = client.post("/devices/claim", json={"claim_code": device["claim_code"]})
    assert r.status_code == 401


def test_claim_sets_name_and_room(client, auth, device):
    r = client.post(
        "/devices/claim",
        json={"claim_code": device["claim_code"], "name": "Lamp", "room": "Office"},
        headers=auth,
    )
    assert r.status_code == 200
    assert r.json()["name"] == "Lamp"
    assert r.json()["room"] == "Office"


def test_claim_already_claimed_by_other_user_409(client, auth, other_auth, device):
    ok = client.post("/devices/claim", json={"claim_code": device["claim_code"]}, headers=auth)
    assert ok.status_code == 200
    r = client.post("/devices/claim", json={"claim_code": device["claim_code"]}, headers=other_auth)
    assert r.status_code == 409


def test_reclaim_by_same_owner_ok(client, auth, claimed_device):
    r = client.post(
        "/devices/claim", json={"claim_code": claimed_device["claim_code"]}, headers=auth
    )
    assert r.status_code == 200


def test_list_devices_only_own(client, auth, other_auth, claimed_device):
    mine = client.get("/devices", headers=auth).json()
    assert len(mine) == 1 and mine[0]["uid"] == claimed_device["uid"]
    theirs = client.get("/devices", headers=other_auth).json()
    assert theirs == []


def test_get_device_of_other_user_404(client, other_auth, claimed_device):
    r = client.get(f"/devices/{claimed_device['uid']}", headers=other_auth)
    assert r.status_code == 404


def test_patch_device(client, auth, claimed_device):
    r = client.patch(
        f"/devices/{claimed_device['uid']}",
        json={"name": "Renamed", "room": "Kitchen"},
        headers=auth,
    )
    assert r.status_code == 200
    assert r.json()["name"] == "Renamed"
    assert r.json()["room"] == "Kitchen"


def test_command_queue_and_pull(client, auth, claimed_device, dev_hdr):
    uid = claimed_device["uid"]
    q = client.post(
        f"/devices/{uid}/command",
        json={"cmd": "SET_BRIGHTNESS", "params": {"brightness": 42}},
        headers=auth,
    )
    assert q.status_code == 200
    assert q.json()["queued"] is True
    assert q.json()["pending"] == 1

    pulled = client.get(f"/devices/{uid}/pending", headers=dev_hdr).json()
    assert pulled["commands"] == [{"cmd": "SET_BRIGHTNESS", "params": {"brightness": 42}}]

    # queue drains after pull
    assert client.get(f"/devices/{uid}/pending", headers=dev_hdr).json()["commands"] == []


def test_commands_preserve_order(client, auth, claimed_device, dev_hdr):
    uid = claimed_device["uid"]
    for cmd in ("ON", "SET_BRIGHTNESS", "OFF"):
        client.post(f"/devices/{uid}/command", json={"cmd": cmd, "params": {}}, headers=auth)
    cmds = [
        c["cmd"] for c in client.get(f"/devices/{uid}/pending", headers=dev_hdr).json()["commands"]
    ]
    assert cmds == ["ON", "SET_BRIGHTNESS", "OFF"]


def test_command_on_unowned_device_404(client, other_auth, claimed_device):
    r = client.post(
        f"/devices/{claimed_device['uid']}/command",
        json={"cmd": "ON", "params": {}},
        headers=other_auth,
    )
    assert r.status_code == 404


def test_pending_requires_device_auth(client, claimed_device):
    r = client.get(f"/devices/{claimed_device['uid']}/pending")
    assert r.status_code == 401


def test_pending_uid_mismatch_403(client, auth, claimed_device, dev_hdr):
    """Device A's key must not pull device B's queue."""
    other = client.post(
        "/devices/provision",
        json={"device_type": "smart_light"},
        headers={"X-Provision-Key": "test-provision-key"},
    ).json()
    r = client.get(f"/devices/{other['uid']}/pending", headers=dev_hdr)
    assert r.status_code == 403


def test_pending_wrong_key_401(client, claimed_device):
    r = client.get(
        f"/devices/{claimed_device['uid']}/pending",
        headers={"X-Device-Uid": claimed_device["uid"], "X-Device-Key": "bogus"},
    )
    assert r.status_code == 401
