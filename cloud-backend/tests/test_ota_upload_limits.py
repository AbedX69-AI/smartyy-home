"""Firmware upload: bounded, sanitised, and never left half-written.

The old handler did `fh.write(await file.read())` — the whole body in memory,
no ceiling — and built its filename with a bare `.replace("/", "_")`.
"""

import os

from app.config import settings
from app.routers import ota


def _upload(client, admin_auth, device_type, version, body, filename="fw.bin"):
    return client.post(
        f"/ota/{device_type}",
        data={"version": version, "min_compatible": "0.0.0", "notes": ""},
        files={"file": (filename, body, "application/octet-stream")},
        headers=admin_auth,
    )


def test_normal_upload_reports_its_size(client, admin_auth):
    r = _upload(client, admin_auth, "sensor_node", "2.0.0", b"\x00" * 2048)
    assert r.status_code == 201, r.text
    assert r.json()["bytes"] == 2048
    assert r.json()["file"] == "sensor_node-2.0.0.bin"


def test_oversized_upload_is_refused(client, admin_auth, monkeypatch):
    monkeypatch.setattr(ota, "MAX_FIRMWARE_BYTES", 1024)
    monkeypatch.setattr(ota, "UPLOAD_CHUNK_BYTES", 256)
    r = _upload(client, admin_auth, "sensor_node", "2.0.1", b"\x00" * 4096)
    assert r.status_code == 413


def test_a_refused_upload_leaves_nothing_behind(client, admin_auth, monkeypatch):
    """A truncated image on disk is worse than no image — a device might flash it."""
    monkeypatch.setattr(ota, "MAX_FIRMWARE_BYTES", 1024)
    monkeypatch.setattr(ota, "UPLOAD_CHUNK_BYTES", 256)
    _upload(client, admin_auth, "sensor_node", "9.9.9", b"\x00" * 4096)
    assert not os.path.exists(os.path.join(settings.FIRMWARE_DIR, "sensor_node-9.9.9.bin"))


def test_empty_upload_is_refused(client, admin_auth):
    r = _upload(client, admin_auth, "sensor_node", "2.0.2", b"")
    assert r.status_code == 400
    assert not os.path.exists(os.path.join(settings.FIRMWARE_DIR, "sensor_node-2.0.2.bin"))


def test_a_traversing_version_cannot_escape_the_firmware_dir(client, admin_auth):
    r = _upload(client, admin_auth, "sensor_node", "../../../../tmp/pwned", b"\x01" * 16)
    assert r.status_code == 201, r.text
    written = r.json()["file"]

    # Dots surviving in the middle of the name are fine — ".." only means
    # anything next to a separator, and separators are what got replaced.
    assert os.sep not in written
    assert not written.startswith(".")

    resolved = os.path.realpath(os.path.join(settings.FIRMWARE_DIR, written))
    assert resolved.startswith(os.path.realpath(settings.FIRMWARE_DIR) + os.sep)
    assert not os.path.exists("/tmp/pwned")


def test_safe_filename_handles_degenerate_input():
    """Unit-level, because the URL layer normalises `/ota/..` to `/` before
    the handler ever sees it — these inputs are unreachable over HTTP but the
    function must not depend on that."""
    for device_type, version in [
        ("..", ".."),
        (".", "."),
        ("", ""),
        ("..", "../../etc/passwd"),
        ("a/b", "c\\d"),
    ]:
        name = ota._safe_filename(device_type, version)
        assert os.sep not in name
        assert "\\" not in name
        assert not name.startswith(".")
        assert name  # never empty
        resolved = os.path.realpath(os.path.join(settings.FIRMWARE_DIR, name))
        assert resolved.startswith(os.path.realpath(settings.FIRMWARE_DIR) + os.sep)


def test_download_cannot_read_outside_the_firmware_dir(client, admin_auth):
    _upload(client, admin_auth, "sensor_node", "2.0.3", b"\x02" * 32)
    r = client.get("/ota/sensor_node/sensor_node-2.0.3.bin")
    assert r.status_code == 200
    assert r.content == b"\x02" * 32

    r = client.get("/ota/sensor_node/..%2f..%2f..%2fetc%2fpasswd")
    assert r.status_code == 404


def test_upload_still_requires_an_admin(client, auth):
    r = client.post(
        "/ota/sensor_node",
        data={"version": "1.0.0"},
        files={"file": ("fw.bin", b"\x00" * 8, "application/octet-stream")},
        headers=auth,
    )
    assert r.status_code == 403
