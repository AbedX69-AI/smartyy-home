"""Auth: password hashing, JWT for app users, device-key auth for devices."""

import hashlib
import secrets
from datetime import timedelta

from fastapi import Depends, Header, HTTPException, status
from fastapi.security import OAuth2PasswordBearer
from jose import JWTError, jwt
from passlib.context import CryptContext
from sqlmodel import Session, select

from .clock import utcnow
from .config import settings
from .database import get_session
from .models import Device, User

pwd = CryptContext(schemes=["bcrypt"], deprecated="auto")
oauth2 = OAuth2PasswordBearer(tokenUrl="auth/login")


def hash_password(p: str) -> str:
    return pwd.hash(p)


def verify_password(p: str, h: str) -> bool:
    return pwd.verify(p, h)


def make_token(user_id: int) -> str:
    expire = utcnow() + timedelta(minutes=settings.ACCESS_TOKEN_MINUTES)
    payload = {"sub": str(user_id), "exp": expire}
    return jwt.encode(payload, settings.SECRET_KEY, algorithm=settings.ALGORITHM)


def new_secret(n: int = 24) -> str:
    return secrets.token_urlsafe(n)


def hash_device_key(key: str) -> str:
    """Hash a device key for storage. SHA-256, deliberately not bcrypt.

    Passwords get bcrypt because they are low-entropy and guessable: the whole
    point is to make each guess expensive. A device key is 24 random bytes from
    `secrets` — 192 bits — so brute force is not on the table and a slow KDF
    buys nothing. It would cost plenty, though: devices authenticate on every
    telemetry POST, and bcrypt at ~100 ms a call turns a fleet's normal
    reporting into a self-inflicted denial of service.

    What this does buy is that a dump of the devices table no longer hands over
    working credentials for every unit in the field.
    """
    return hashlib.sha256(key.encode()).hexdigest()


def _looks_hashed(stored: str) -> bool:
    """True if the stored value is one of our SHA-256 digests.

    Device keys are urlsafe base64 and contain '-' or '_' or are the wrong
    length, so a 64-character hex string is unambiguous. Lets a database
    written before keys were hashed keep working — see verify_device_key.
    """
    return len(stored) == 64 and all(c in "0123456789abcdef" for c in stored)


def verify_device_key(presented: str, stored: str) -> bool:
    """Constant-time check of a presented device key against the stored value.

    Accepts a legacy plaintext row so an existing database does not lock every
    device out the moment this ships. `provision` writes hashes from now on and
    `get_current_device` upgrades a legacy row in place on first use, so the
    fallback drains itself.
    """
    if _looks_hashed(stored):
        return secrets.compare_digest(hash_device_key(presented), stored)
    return secrets.compare_digest(presented, stored)


def new_claim_code() -> str:
    # human-friendly-ish, e.g. 8 hex chars
    return secrets.token_hex(4).upper()


def get_current_user(token: str = Depends(oauth2), session: Session = Depends(get_session)) -> User:
    cred_err = HTTPException(status.HTTP_401_UNAUTHORIZED, "Invalid credentials")
    try:
        payload = jwt.decode(token, settings.SECRET_KEY, algorithms=[settings.ALGORITHM])
        uid = int(payload.get("sub"))
    except (JWTError, TypeError, ValueError) as err:
        # `from err` keeps the underlying decode failure in the traceback;
        # without it a bad token and a malformed one are indistinguishable
        # in the logs.
        raise cred_err from err
    user = session.get(User, uid)
    if not user:
        raise cred_err
    return user


def get_current_admin(user: User = Depends(get_current_user)) -> User:
    """Require the authenticated user to be an admin (e.g. for firmware uploads)."""
    if not getattr(user, "is_admin", False):
        raise HTTPException(status.HTTP_403_FORBIDDEN, "Admin privileges required")
    return user


def require_provision_key(x_provision_key: str = Header(default="")) -> None:
    """Gate manufacturing-only endpoints behind a shared provisioning secret."""
    if not x_provision_key or not secrets.compare_digest(x_provision_key, settings.PROVISION_KEY):
        raise HTTPException(status.HTTP_401_UNAUTHORIZED, "Invalid provisioning key")


def require_fleet_key(x_fleet_key: str = Header(default="")) -> None:
    """Gate internal service-to-service reads behind a shared ops secret.

    Used by the admin panel, which mirrors device state so support staff can
    see hardware health alongside customer and ticket records. Read-only by
    design: the admin panel is an observer of device state, never a writer,
    so a leaked fleet key cannot be used to change anything.
    """
    if not x_fleet_key or not secrets.compare_digest(x_fleet_key, settings.FLEET_KEY):
        raise HTTPException(status.HTTP_401_UNAUTHORIZED, "Invalid fleet key")


def get_current_device(
    x_device_key: str = Header(default=""),
    x_device_uid: str = Header(default=""),
    session: Session = Depends(get_session),
) -> Device:
    """Devices authenticate with their per-device secret key + uid headers."""
    if not x_device_key or not x_device_uid:
        raise HTTPException(status.HTTP_401_UNAUTHORIZED, "Missing device credentials")
    device = session.exec(select(Device).where(Device.uid == x_device_uid)).first()
    if not device or not verify_device_key(x_device_key, device.device_key):
        raise HTTPException(status.HTTP_401_UNAUTHORIZED, "Bad device credentials")

    # Upgrade a legacy plaintext row the first time its device authenticates,
    # so the fallback in verify_device_key drains instead of lingering.
    if not _looks_hashed(device.device_key):
        device.device_key = hash_device_key(x_device_key)
        session.add(device)
        session.commit()

    return device
