"""Shared fixtures: isolated in-memory DB per test session + auth helpers."""

import os
import tempfile

# Must be set BEFORE importing app modules (config reads env at import time).
os.environ["SMARTYY_DB_URL"] = "sqlite://"  # in-memory
os.environ["SMARTYY_FIRMWARE_DIR"] = tempfile.mkdtemp(prefix="smartyy_fw_")
os.environ["SMARTYY_PROVISION_KEY"] = "test-provision-key"  # known key for provision tests
os.environ["SMARTYY_FLEET_KEY"] = "test-fleet-key"  # known key for ops/fleet tests
os.environ["SMARTYY_RATE_LIMIT"] = "0"  # disable rate limiting under test
# Each test builds its own schema on a throwaway engine (see the `engine`
# fixture), so migrating the real DB_URL on every TestClient boot is pure
# overhead. test_migrations.py exercises the migration path directly.
os.environ["SMARTYY_AUTO_MIGRATE"] = "0"

PROVISION_HDR = {"X-Provision-Key": "test-provision-key"}
FLEET_HDR = {"X-Fleet-Key": "test-fleet-key"}

import asyncio

import pytest
from fastapi.testclient import TestClient
from sqlmodel import Session, SQLModel, create_engine
from sqlmodel.pool import StaticPool

from app import state
from app.database import get_session
from app.main import app


@pytest.fixture()
def engine():
    """Fresh in-memory DB per test — no cross-test leakage."""
    eng = create_engine(
        "sqlite://",
        connect_args={"check_same_thread": False},
        poolclass=StaticPool,
    )
    SQLModel.metadata.create_all(eng)
    yield eng
    eng.dispose()


@pytest.fixture()
def client(engine):
    def _session_override():
        with Session(engine) as s:
            yield s

    app.dependency_overrides[get_session] = _session_override
    state.ws_manager.clear()
    with TestClient(app) as c:
        yield c
    app.dependency_overrides.clear()
    state.ws_manager.clear()
    asyncio.run(state.command_queue.clear())


@pytest.fixture()
def user_token(client):
    r = client.post("/auth/register", json={"email": "user@test.com", "password": "pw123456"})
    assert r.status_code == 201, r.text
    return r.json()["access_token"]


@pytest.fixture()
def auth(user_token):
    return {"Authorization": f"Bearer {user_token}"}


@pytest.fixture()
def other_auth(client):
    r = client.post("/auth/register", json={"email": "other@test.com", "password": "pw123456"})
    return {"Authorization": f"Bearer {r.json()['access_token']}"}


@pytest.fixture()
def fleet_hdr():
    """Header carrying the internal service key for /fleet reads."""
    return dict(FLEET_HDR)


@pytest.fixture()
def prov_hdr():
    """Header carrying the manufacturing provisioning key."""
    return dict(PROVISION_HDR)


@pytest.fixture()
def admin_auth(client, engine):
    """A registered user promoted to admin (for OTA upload tests)."""
    from sqlmodel import Session, select

    from app.models import User

    r = client.post("/auth/register", json={"email": "admin@test.com", "password": "pw123456"})
    assert r.status_code == 201, r.text
    with Session(engine) as s:
        u = s.exec(select(User).where(User.email == "admin@test.com")).first()
        u.is_admin = True
        s.add(u)
        s.commit()
    return {"Authorization": f"Bearer {r.json()['access_token']}"}


@pytest.fixture()
def device(client):
    """Provisioned (unclaimed) device: returns dict with uid/claim_code/device_key."""
    r = client.post(
        "/devices/provision", json={"device_type": "sensor_node"}, headers=PROVISION_HDR
    )
    assert r.status_code == 201, r.text
    return r.json()


@pytest.fixture()
def claimed_device(client, auth, device):
    r = client.post(
        "/devices/claim",
        json={"claim_code": device["claim_code"], "name": "Sensor", "room": "Lab"},
        headers=auth,
    )
    assert r.status_code == 200, r.text
    return device


@pytest.fixture()
def dev_hdr(device):
    return {"X-Device-Uid": device["uid"], "X-Device-Key": device["device_key"]}
