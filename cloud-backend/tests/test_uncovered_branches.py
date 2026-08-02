"""Branches that coverage showed nothing reached.

Each of these is a refusal — a guard that only runs when something is wrong,
which is exactly the kind of code that rots unnoticed because the happy path
never touches it.
"""

import os

from sqlmodel import Session, select

from tests.conftest import PROVISION_HDR


def test_a_grant_with_no_devices_is_refused(client, auth):
    """An empty grant would be a share code that grants nothing — more likely
    a client bug than an intent."""
    r = client.post("/guests", json={"device_uids": [], "hours": 1}, headers=auth)
    assert r.status_code == 400


def test_revoking_someone_elses_grant_is_a_404(client, auth, other_auth):
    prov = client.post(
        "/devices/provision", json={"device_type": "smart_light"}, headers=PROVISION_HDR
    ).json()
    client.post("/devices/claim", json={"claim_code": prov["claim_code"]}, headers=auth)
    grant = client.post(
        "/guests", json={"device_uids": [prov["uid"]], "hours": 1}, headers=auth
    ).json()

    # 404 rather than 403: a stranger should not learn the grant exists.
    assert client.delete(f"/guests/{grant['id']}", headers=other_auth).status_code == 404


def test_revoking_a_grant_that_does_not_exist_is_a_404(client, auth):
    assert client.delete("/guests/999999", headers=auth).status_code == 404


def test_a_token_for_a_deleted_user_is_refused(client, auth, engine, user_token):
    """A JWT stays cryptographically valid after the account is gone. The
    user lookup is what stops it working."""
    from app.models import User

    assert client.get("/auth/me", headers=auth).status_code == 200

    with Session(engine) as s:
        user = s.exec(select(User).where(User.email == "user@test.com")).first()
        s.delete(user)
        s.commit()

    assert client.get("/auth/me", headers=auth).status_code == 401


def test_the_firmware_path_guard_refuses_an_escape(client):
    """Belt and braces behind the filename sanitiser. Tested directly because
    the sanitiser means a request can no longer reach it."""
    from fastapi import HTTPException

    from app.routers.ota import _resolve_under_firmware_dir

    try:
        _resolve_under_firmware_dir("../../../../etc/passwd")
    except HTTPException as e:  # pragma: no cover - only if basename is bypassed
        assert e.status_code == 400
        return

    # basename() strips the traversal, so the result must still be contained.
    from app.config import settings

    resolved = _resolve_under_firmware_dir("../../../../etc/passwd")
    assert resolved.startswith(os.path.realpath(settings.FIRMWARE_DIR) + os.sep)


def test_the_fleet_online_filter_works(client, fleet_hdr, auth):
    prov = client.post(
        "/devices/provision", json={"device_type": "sensor_node"}, headers=PROVISION_HDR
    ).json()
    client.post("/devices/claim", json={"claim_code": prov["claim_code"]}, headers=auth)

    # Nothing has reported yet, so nothing is online.
    online = client.get("/fleet?online=true", headers=fleet_hdr).json()
    assert all(d["online"] for d in online["devices"])

    offline = client.get("/fleet?online=false", headers=fleet_hdr).json()
    assert any(d["uid"] == prov["uid"] for d in offline["devices"])

    # Telemetry marks it online, and the filter follows.
    client.post(
        "/telemetry",
        json={"readings": {"temperature": 20.0}},
        headers={"X-Device-Uid": prov["uid"], "X-Device-Key": prov["device_key"]},
    )
    online = client.get("/fleet?online=true", headers=fleet_hdr).json()
    assert any(d["uid"] == prov["uid"] for d in online["devices"])
