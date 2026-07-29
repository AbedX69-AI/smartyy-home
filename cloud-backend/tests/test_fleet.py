"""Tests for the internal /fleet endpoint the admin panel mirrors.

The boundary this endpoint defines matters more than its shape: the cloud
backend is the only device API, and the ops panel is a read-only observer.
These tests pin both halves of that — the auth gate, and the absence of any
write path.
"""
from app.config import settings

FLEET_HEADER = {"X-Fleet-Key": settings.FLEET_KEY}
PROVISION_HEADER = {"X-Provision-Key": settings.PROVISION_KEY}


def _provision(client, device_type="smart_light"):
    r = client.post("/devices/provision", json={"device_type": device_type},
                    headers=PROVISION_HEADER)
    assert r.status_code == 201
    return r.json()


# --------------------------------------------------------------------------
# Auth
# --------------------------------------------------------------------------
def test_fleet_requires_a_key(client):
    assert client.get("/fleet").status_code == 401


def test_fleet_rejects_a_wrong_key(client):
    assert client.get("/fleet", headers={"X-Fleet-Key": "nope"}).status_code == 401


def test_provision_key_does_not_open_the_fleet(client):
    """The two service secrets must not be interchangeable.

    They are separate so that leaking the read-only ops key cannot be
    escalated into minting device identities. Accepting either key for either
    endpoint would quietly undo that.
    """
    r = client.get("/fleet", headers={"X-Fleet-Key": settings.PROVISION_KEY})
    assert r.status_code == 401


def test_fleet_key_does_not_open_provisioning(client):
    r = client.post("/devices/provision", json={"device_type": "smart_light"},
                    headers={"X-Provision-Key": settings.FLEET_KEY})
    assert r.status_code == 401


# --------------------------------------------------------------------------
# Listing
# --------------------------------------------------------------------------
def test_empty_fleet_has_a_zeroed_summary(client):
    body = client.get("/fleet", headers=FLEET_HEADER).json()
    assert body["devices"] == []
    assert body["summary"] == {"total": 0, "online": 0, "offline": 0, "unclaimed": 0}


def test_fleet_lists_provisioned_devices(client):
    dev = _provision(client)
    body = client.get("/fleet", headers=FLEET_HEADER).json()

    assert body["summary"]["total"] == 1
    assert body["summary"]["unclaimed"] == 1
    row = body["devices"][0]
    assert row["uid"] == dev["uid"]
    assert row["device_type"] == "smart_light"
    assert row["claimed"] is False
    assert row["owner_email"] is None


def test_fleet_never_leaks_device_secrets(client):
    """The claim code and device key are credentials, not fleet metadata.

    Support staff have no reason to see them, and the panel mirrors this
    payload into its own database — so anything returned here ends up in a
    second store with a different security posture.
    """
    _provision(client)
    row = client.get("/fleet", headers=FLEET_HEADER).json()["devices"][0]
    assert "device_key" not in row
    assert "claim_code" not in row


def test_fleet_resolves_owner_after_claiming(client, auth):
    dev = _provision(client)
    claim = client.post("/devices/claim", json={"claim_code": dev["claim_code"],
                                                "name": "Hall Light"},
                        headers=auth)
    assert claim.status_code == 200

    body = client.get("/fleet", headers=FLEET_HEADER).json()
    row = body["devices"][0]
    assert row["claimed"] is True
    assert row["owner_email"]
    assert row["name"] == "Hall Light"
    assert body["summary"]["unclaimed"] == 0


def test_fleet_filters(client, auth):
    a = _provision(client, "smart_light")
    _provision(client, "sensor_node")
    client.post("/devices/claim", json={"claim_code": a["claim_code"]},
                headers=auth)

    only_lights = client.get("/fleet?device_type=smart_light", headers=FLEET_HEADER).json()
    assert len(only_lights["devices"]) == 1
    assert only_lights["devices"][0]["device_type"] == "smart_light"

    unclaimed = client.get("/fleet?claimed=false", headers=FLEET_HEADER).json()
    assert len(unclaimed["devices"]) == 1
    assert unclaimed["devices"][0]["device_type"] == "sensor_node"

    # Summary counts the whole fleet, not the filtered page, so the dashboard
    # totals do not shift as staff filter.
    assert unclaimed["summary"]["total"] == 2


def test_fleet_pagination_is_bounded(client):
    for _ in range(5):
        _provision(client)

    page = client.get("/fleet?limit=2", headers=FLEET_HEADER).json()
    assert len(page["devices"]) == 2
    assert page["summary"]["total"] == 5

    second = client.get("/fleet?limit=2&offset=2", headers=FLEET_HEADER).json()
    assert len(second["devices"]) == 2
    assert {d["uid"] for d in page["devices"]} & {d["uid"] for d in second["devices"]} == set()

    # An ops tool must not be able to ask for an unbounded dump.
    assert client.get("/fleet?limit=99999", headers=FLEET_HEADER).status_code == 422


# --------------------------------------------------------------------------
# Health
# --------------------------------------------------------------------------
def test_device_health_counts_recent_telemetry(client):
    dev = _provision(client, "sensor_node")
    device_headers = {"X-Device-Uid": dev["uid"], "X-Device-Key": dev["device_key"]}
    client.post("/telemetry", json={"readings": {"temperature": 21.5, "humidity": 48.0}},
                headers=device_headers)

    health = client.get(f"/fleet/{dev['uid']}/health", headers=FLEET_HEADER).json()
    assert health["uid"] == dev["uid"]
    assert health["readings_24h"] == 2
    assert health["metrics"] == ["humidity", "temperature"]


def test_health_of_unknown_device_is_empty_not_an_error(client):
    """A support agent pasting a wrong uid is routine, not exceptional."""
    health = client.get("/fleet/smartyy-nope/health", headers=FLEET_HEADER).json()
    assert health["readings_24h"] == 0
    assert health["online"] is False


# --------------------------------------------------------------------------
# Boundary
# --------------------------------------------------------------------------
def test_fleet_exposes_no_write_methods(client):
    """The ops panel observes device state; it never changes it.

    If a write route is ever added here, this fails and forces the decision to
    be made deliberately rather than by accident.
    """
    for method in (client.post, client.put, client.patch, client.delete):
        assert method("/fleet", headers=FLEET_HEADER).status_code == 405
