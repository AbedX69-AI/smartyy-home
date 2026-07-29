"""Auth: password hashing, JWT for app users, device-key auth for devices."""
import secrets
from datetime import datetime, timedelta

from fastapi import Depends, Header, HTTPException, status
from fastapi.security import OAuth2PasswordBearer
from jose import JWTError, jwt
from passlib.context import CryptContext
from sqlmodel import Session, select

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
    expire = datetime.utcnow() + timedelta(minutes=settings.ACCESS_TOKEN_MINUTES)
    payload = {"sub": str(user_id), "exp": expire}
    return jwt.encode(payload, settings.SECRET_KEY, algorithm=settings.ALGORITHM)


def new_secret(n: int = 24) -> str:
    return secrets.token_urlsafe(n)


def new_claim_code() -> str:
    # human-friendly-ish, e.g. 8 hex chars
    return secrets.token_hex(4).upper()


def get_current_user(token: str = Depends(oauth2),
                     session: Session = Depends(get_session)) -> User:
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


def get_current_device(x_device_key: str = Header(default=""),
                       x_device_uid: str = Header(default=""),
                       session: Session = Depends(get_session)) -> Device:
    """Devices authenticate with their per-device secret key + uid headers."""
    if not x_device_key or not x_device_uid:
        raise HTTPException(status.HTTP_401_UNAUTHORIZED, "Missing device credentials")
    device = session.exec(select(Device).where(Device.uid == x_device_uid)).first()
    if not device or not secrets.compare_digest(device.device_key, x_device_key):
        raise HTTPException(status.HTTP_401_UNAUTHORIZED, "Bad device credentials")
    return device
