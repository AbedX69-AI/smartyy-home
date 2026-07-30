"""Guest access: create/list/revoke grants + scoped, expiring guest commands."""


def test_create_requires_auth(client, claimed_device):
    r = client.post("/guests", json={"device_uids": [claimed_device["uid"]]})
    assert r.status_code == 401


def test_create_rejects_unowned_device(client, auth, device):
    # `device` is provisioned but not claimed by this user → not owned.
    r = client.post("/guests", json={"device_uids": [device["uid"]]}, headers=auth)
    assert r.status_code == 403


def test_create_and_guest_command_flow(client, auth, claimed_device, dev_hdr):
    uid = claimed_device["uid"]
    # owner mints a code
    r = client.post(
        "/guests", json={"label": "Sitter", "device_uids": [uid], "hours": 2}, headers=auth
    )
    assert r.status_code == 201, r.text
    code = r.json()["code"]
    assert r.json()["device_uids"] == [uid]

    # guest (no account) reads allowed devices
    dv = client.get(f"/guests/{code}/devices")
    assert dv.status_code == 200 and dv.json() == [uid]

    # guest queues a command → device pulls it
    q = client.post(f"/guests/{code}/command", json={"uid": uid, "cmd": "ON", "params": {}})
    assert q.status_code == 200 and q.json()["queued"] is True
    pulled = client.get(f"/devices/{uid}/pending", headers=dev_hdr).json()
    assert pulled["commands"][0]["cmd"] == "ON"


def test_guest_command_bad_code_401(client):
    r = client.post("/guests/nope/command", json={"uid": "x", "cmd": "ON"})
    assert r.status_code == 401


def test_guest_command_device_not_in_grant_403(client, auth, claimed_device):
    r = client.post("/guests", json={"device_uids": [claimed_device["uid"]]}, headers=auth)
    code = r.json()["code"]
    r2 = client.post(f"/guests/{code}/command", json={"uid": "smartyy-other", "cmd": "ON"})
    assert r2.status_code == 403


def test_list_and_revoke(client, auth, claimed_device):
    uid = claimed_device["uid"]
    gid = client.post("/guests", json={"device_uids": [uid]}, headers=auth).json()["id"]
    assert len(client.get("/guests", headers=auth).json()) == 1
    assert client.delete(f"/guests/{gid}", headers=auth).status_code == 204
    assert client.get("/guests", headers=auth).json() == []


def test_expired_grant_rejected(client, auth, claimed_device, engine):
    from datetime import timedelta

    from sqlmodel import Session, select

    from app.clock import utcnow
    from app.models import GuestGrant

    uid = claimed_device["uid"]
    code = client.post("/guests", json={"device_uids": [uid]}, headers=auth).json()["code"]
    # force-expire it
    with Session(engine) as s:
        g = s.exec(select(GuestGrant).where(GuestGrant.code == code)).first()
        g.expires_at = utcnow() - timedelta(hours=1)
        s.add(g)
        s.commit()
    r = client.post(f"/guests/{code}/command", json={"uid": uid, "cmd": "ON"})
    assert r.status_code == 403
