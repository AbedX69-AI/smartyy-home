"""OTA hosting — compatible with the firmware's ota_manager.

The firmware fetches  <base>/manifest.json  then  <base>/<file>.
Here base = /ota/{device_type}. Serve over HTTPS in production (the firmware
now refuses non-HTTPS URLs).
"""
import os
from fastapi import APIRouter, Depends, HTTPException, status, UploadFile, File, Form
from fastapi.responses import FileResponse
from sqlmodel import Session, select

from ..config import settings
from ..database import get_session
from ..models import User, Firmware, ManifestOut
from ..security import get_current_user

router = APIRouter(prefix="/ota", tags=["ota"])

os.makedirs(settings.FIRMWARE_DIR, exist_ok=True)


def _latest(device_type: str, session: Session) -> Firmware | None:
    rows = session.exec(select(Firmware).where(Firmware.device_type == device_type)).all()
    if not rows:
        return None
    # newest by created_at; for real semver compare, parse versions
    return sorted(rows, key=lambda f: f.created_at)[-1]


@router.post("/{device_type}", status_code=201)
async def upload_firmware(device_type: str, version: str = Form(...),
                          min_compatible: str = Form("0.0.0"), notes: str = Form(""),
                          file: UploadFile = File(...),
                          user: User = Depends(get_current_user),
                          session: Session = Depends(get_session)):
    """Admin uploads a signed firmware binary + metadata. (Add an admin/role
    check before production; any authenticated user can upload in this scaffold.)"""
    safe = f"{device_type}-{version}.bin".replace("/", "_")
    path = os.path.join(settings.FIRMWARE_DIR, safe)
    with open(path, "wb") as fh:
        fh.write(await file.read())
    fw = Firmware(device_type=device_type, version=version,
                  filename=safe, min_compatible=min_compatible, notes=notes)
    session.add(fw)
    session.commit()
    return {"ok": True, "file": safe, "version": version}


@router.get("/{device_type}/manifest.json", response_model=ManifestOut)
def manifest(device_type: str, session: Session = Depends(get_session)):
    fw = _latest(device_type, session)
    if not fw:
        raise HTTPException(status.HTTP_404_NOT_FOUND, "No firmware for this device type")
    return ManifestOut(version=fw.version, file=fw.filename, min_compatible=fw.min_compatible)


@router.get("/{device_type}/{filename}")
def download(device_type: str, filename: str):
    path = os.path.join(settings.FIRMWARE_DIR, os.path.basename(filename))
    if not os.path.isfile(path):
        raise HTTPException(status.HTTP_404_NOT_FOUND, "Firmware file not found")
    return FileResponse(path, media_type="application/octet-stream", filename=filename)
