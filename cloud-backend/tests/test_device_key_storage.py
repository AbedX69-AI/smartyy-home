"""Device keys must not sit in the database in plaintext.

Passwords were bcrypt-hashed from the start; device keys were stored as-is, so
a dump of the devices table was a working credential for every unit in the
field. These tests pin the fix, including the path that keeps an existing
database usable.
"""

from sqlmodel import Session, select
from tests.conftest import PROVISION_HDR

from app.security import hash_device_key, verify_device_key


def _row(engine, uid):
    from app.models import Device

    with Session(engine) as s:
        return s.exec(select(Device).where(Device.uid == uid)).first()


def test_provision_returns_the_key_but_stores_only_its_hash(client, engine, prov_hdr):
    prov = client.post(
        "/devices/provision", json={"device_type": "sensor_node"}, headers=prov_hdr
    ).json()

    stored = _row(engine, prov["uid"]).device_key
    assert stored != prov["device_key"], "device key is still in the clear"
    assert stored == hash_device_key(prov["device_key"])
    assert len(stored) == 64


def test_the_returned_key_still_authenticates(client, auth, prov_hdr):
    prov = client.post(
        "/devices/provision", json={"device_type": "sensor_node"}, headers=prov_hdr
    ).json()
    client.post("/devices/claim", json={"claim_code": prov["claim_code"]}, headers=auth)

    r = client.post(
        "/telemetry",
        json={"readings": {"temperature": 20.0}},
        headers={"X-Device-Uid": prov["uid"], "X-Device-Key": prov["device_key"]},
    )
    assert r.status_code == 200, r.text


def test_the_stored_hash_is_not_itself_a_valid_key(client, engine, auth, prov_hdr):
    """Replaying the hash from a leaked dump must not get you in."""
    prov = client.post(
        "/devices/provision", json={"device_type": "sensor_node"}, headers=prov_hdr
    ).json()
    client.post("/devices/claim", json={"claim_code": prov["claim_code"]}, headers=auth)
    stolen = _row(engine, prov["uid"]).device_key

    r = client.post(
        "/telemetry",
        json={"readings": {"temperature": 20.0}},
        headers={"X-Device-Uid": prov["uid"], "X-Device-Key": stolen},
    )
    assert r.status_code == 401


def test_a_legacy_plaintext_row_still_works_and_is_upgraded(client, engine, auth, prov_hdr):
    """A database written before this change must not lock its devices out."""
    from app.models import Device

    prov = client.post(
        "/devices/provision", json={"device_type": "sensor_node"}, headers=prov_hdr
    ).json()
    client.post("/devices/claim", json={"claim_code": prov["claim_code"]}, headers=auth)

    # Rewind the row to how the old code would have left it.
    with Session(engine) as s:
        dev = s.exec(select(Device).where(Device.uid == prov["uid"])).first()
        dev.device_key = prov["device_key"]
        s.add(dev)
        s.commit()

    r = client.post(
        "/telemetry",
        json={"readings": {"temperature": 20.0}},
        headers={"X-Device-Uid": prov["uid"], "X-Device-Key": prov["device_key"]},
    )
    assert r.status_code == 200, "a legacy device was locked out"

    # ...and the row is no longer plaintext.
    assert _row(engine, prov["uid"]).device_key == hash_device_key(prov["device_key"])


def test_verify_handles_both_shapes():
    key = "abc-def_ghi"
    assert verify_device_key(key, hash_device_key(key))
    assert verify_device_key(key, key)  # legacy
    assert not verify_device_key("wrong", hash_device_key(key))
    assert not verify_device_key("wrong", key)


def test_provision_still_needs_the_manufacturing_key(client):
    r = client.post("/devices/provision", json={"device_type": "sensor_node"})
    assert r.status_code == 401
    r = client.post(
        "/devices/provision",
        json={"device_type": "sensor_node"},
        headers={"X-Provision-Key": PROVISION_HDR["X-Provision-Key"] + "x"},
    )
    assert r.status_code == 401


def test_pending_queue_is_bounded(client, auth, claimed_device):
    """An undrained queue must not grow without limit.

    It only empties when the device polls /pending, so an unplugged device
    plus anyone holding a valid guest code is otherwise unbounded memory.
    """
    from app.state import MAX_PENDING_PER_DEVICE

    uid = claimed_device["uid"]
    # Distinguishable by params rather than by verb: the API now refuses
    # commands the relay cannot carry out, and this test needs to tell one
    # queued item from another to prove which end gets dropped.
    for i in range(MAX_PENDING_PER_DEVICE + 25):
        r = client.post(
            f"/devices/{uid}/command",
            json={"cmd": "SET_BRIGHTNESS", "params": {"n": i}},
            headers=auth,
        )
        assert r.status_code == 200
        depth = r.json()["pending"]

    assert depth == MAX_PENDING_PER_DEVICE

    # The newest survive; the oldest are the ones dropped.
    drained = client.get(
        f"/devices/{uid}/pending",
        headers={
            "X-Device-Uid": claimed_device["uid"],
            "X-Device-Key": claimed_device["device_key"],
        },
    )
    cmds = drained.json()["commands"]
    assert len(cmds) == MAX_PENDING_PER_DEVICE
    assert cmds[-1]["params"]["n"] == MAX_PENDING_PER_DEVICE + 24
    assert cmds[0]["params"]["n"] == 25
