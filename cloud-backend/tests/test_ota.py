"""OTA routes: upload, manifest, download — mirrors firmware ota_manager's flow."""

FW_BYTES = b"\xE9\x01\x02\x03fake-esp32-image"


def _upload(client, auth, device_type="sensor_node", version="1.0.0", **form):
    return client.post(f"/ota/{device_type}",
                       data={"version": version, "min_compatible": form.get("min_compatible", "0.0.0"),
                             "notes": form.get("notes", "")},
                       files={"file": (f"fw-{version}.bin", FW_BYTES, "application/octet-stream")},
                       headers=auth)


def test_upload_requires_auth(client):
    r = client.post("/ota/sensor_node", data={"version": "1.0.0"},
                    files={"file": ("fw.bin", FW_BYTES)})
    assert r.status_code == 401


def test_upload_non_admin_forbidden(client, auth):
    """A regular (non-admin) user must not be able to publish firmware."""
    r = _upload(client, auth, version="1.0.0")
    assert r.status_code == 403


def test_upload_and_manifest(client, admin_auth):
    up = _upload(client, admin_auth, version="1.2.3", min_compatible="1.0.0")
    assert up.status_code == 201
    man = client.get("/ota/sensor_node/manifest.json")
    assert man.status_code == 200
    body = man.json()
    assert body["version"] == "1.2.3"
    assert body["min_compatible"] == "1.0.0"
    assert body["file"].endswith(".bin")


def test_manifest_no_firmware_404(client):
    assert client.get("/ota/nonexistent_type/manifest.json").status_code == 404


def test_manifest_returns_newest_upload(client, admin_auth):
    _upload(client, admin_auth, version="1.0.0")
    _upload(client, admin_auth, version="1.1.0")
    man = client.get("/ota/sensor_node/manifest.json").json()
    assert man["version"] == "1.1.0"


def test_download_roundtrip(client, admin_auth):
    _upload(client, admin_auth, version="2.0.0")
    man = client.get("/ota/sensor_node/manifest.json").json()
    dl = client.get(f"/ota/sensor_node/{man['file']}")
    assert dl.status_code == 200
    assert dl.content == FW_BYTES


def test_download_missing_file_404(client):
    assert client.get("/ota/sensor_node/nope.bin").status_code == 404


def test_download_path_traversal_blocked(client, auth):
    """Filename is basename()d server-side — ../../etc/passwd must not resolve."""
    r = client.get("/ota/sensor_node/..%2F..%2F..%2Fetc%2Fpasswd")
    assert r.status_code == 404
