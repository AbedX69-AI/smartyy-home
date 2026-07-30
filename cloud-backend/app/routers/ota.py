"""OTA hosting — compatible with the firmware's ota_manager.

The firmware fetches  <base>/manifest.json  then  <base>/<file>.
Here base = /ota/{device_type}. Serve over HTTPS in production (the firmware
now refuses non-HTTPS URLs).
"""

import os

from fastapi import APIRouter, Depends, File, Form, HTTPException, UploadFile, status
from fastapi.responses import FileResponse
from sqlmodel import Session, select

from ..config import settings
from ..database import get_session
from ..models import Firmware, ManifestOut, User
from ..security import get_current_admin

router = APIRouter(prefix="/ota", tags=["ota"])

# Largest firmware image accepted. An ESP32-S3 app partition is a few MB, so
# 32 MB is generous; the point is that the number exists.
MAX_FIRMWARE_BYTES = 32 * 1024 * 1024

# Read the upload in chunks rather than one big read(). Keeps a large POST from
# being held in memory in its entirety.
UPLOAD_CHUNK_BYTES = 1024 * 1024


def _safe_filename(device_type: str, version: str) -> str:
    """Build the on-disk name, keeping it inside FIRMWARE_DIR.

    device_type comes from the URL path and version from the form, so both are
    attacker-controlled if the admin account is. Strip anything that could
    change the directory, then confirm the joined path really is under the
    firmware directory rather than trusting the sanitising.
    """
    raw = f"{device_type}-{version}.bin"
    cleaned = "".join(c if (c.isalnum() or c in "._-") else "_" for c in raw)
    cleaned = cleaned.lstrip(".") or "firmware.bin"
    return cleaned


def _resolve_under_firmware_dir(filename: str) -> str:
    root = os.path.realpath(settings.FIRMWARE_DIR)
    path = os.path.realpath(os.path.join(root, os.path.basename(filename)))
    if path != root and not path.startswith(root + os.sep):
        raise HTTPException(status.HTTP_400_BAD_REQUEST, "Invalid firmware path")
    return path


def _latest(device_type: str, session: Session) -> Firmware | None:
    rows = session.exec(select(Firmware).where(Firmware.device_type == device_type)).all()
    if not rows:
        return None
    # newest by created_at; for real semver compare, parse versions
    return sorted(rows, key=lambda f: f.created_at)[-1]


@router.post("/{device_type}", status_code=201)
async def upload_firmware(
    device_type: str,
    version: str = Form(...),
    min_compatible: str = Form("0.0.0"),
    notes: str = Form(""),
    file: UploadFile = File(...),
    user: User = Depends(get_current_admin),
    session: Session = Depends(get_session),
):
    """Admin uploads a signed firmware binary + metadata. Requires an admin account."""
    os.makedirs(settings.FIRMWARE_DIR, exist_ok=True)

    safe = _safe_filename(device_type, version)
    path = _resolve_under_firmware_dir(safe)

    written = 0
    try:
        with open(path, "wb") as fh:
            while chunk := await file.read(UPLOAD_CHUNK_BYTES):
                written += len(chunk)
                if written > MAX_FIRMWARE_BYTES:
                    raise HTTPException(
                        status.HTTP_413_REQUEST_ENTITY_TOO_LARGE,
                        f"Firmware exceeds {MAX_FIRMWARE_BYTES // (1024 * 1024)} MB",
                    )
                fh.write(chunk)
    except Exception:
        # Never leave a truncated image on disk for a device to flash.
        if os.path.exists(path):
            os.remove(path)
        raise

    if written == 0:
        os.remove(path)
        raise HTTPException(status.HTTP_400_BAD_REQUEST, "Empty firmware file")

    fw = Firmware(
        device_type=device_type,
        version=version,
        filename=safe,
        min_compatible=min_compatible,
        notes=notes,
    )
    session.add(fw)
    session.commit()
    return {"ok": True, "file": safe, "version": version, "bytes": written}


@router.get("/{device_type}/manifest.json", response_model=ManifestOut)
def manifest(device_type: str, session: Session = Depends(get_session)):
    fw = _latest(device_type, session)
    if not fw:
        raise HTTPException(status.HTTP_404_NOT_FOUND, "No firmware for this device type")
    return ManifestOut(version=fw.version, file=fw.filename, min_compatible=fw.min_compatible)


@router.get("/{device_type}/{filename}")
def download(device_type: str, filename: str):
    path = _resolve_under_firmware_dir(filename)
    if not os.path.isfile(path):
        raise HTTPException(status.HTTP_404_NOT_FOUND, "Firmware file not found")
    return FileResponse(
        path, media_type="application/octet-stream", filename=os.path.basename(path)
    )
