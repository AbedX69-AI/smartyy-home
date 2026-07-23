"""Shared fixtures: isolated in-memory DB per test session + auth helpers."""
import os
import tempfile

# Must be set BEFORE importing app modules (config reads env at import time).
os.environ["SMARTYY_DB_URL"] = "sqlite://"          # in-memory
os.environ["SMARTYY_FIRMWARE_DIR"] = tempfile.mkdtemp(prefix="smartyy_fw_")

import pytest
from fastapi.testclient import TestClient
from sqlmodel import SQLModel, Session, create_engine
from sqlmodel.pool import StaticPool

from app.main import app
from app.database import get_session
from app import state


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
    state.pending_commands.clear()
    with TestClient(app) as c:
        yield c
    app.dependency_overrides.clear()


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
def device(client):
    """Provisioned (unclaimed) device: returns dict with uid/claim_code/device_key."""
    r = client.post("/devices/provision", json={"device_type": "sensor_node"})
    assert r.status_code == 201, r.text
    return r.json()


@pytest.fixture()
def claimed_device(client, auth, device):
    r = client.post("/devices/claim",
                    json={"claim_code": device["claim_code"], "name": "Sensor", "room": "Lab"},
                    headers=auth)
    assert r.status_code == 200, r.text
    return device


@pytest.fixture()
def dev_hdr(device):
    return {"X-Device-Uid": device["uid"], "X-Device-Key": device["device_key"]}
