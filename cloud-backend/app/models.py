"""Data models. SQLModel tables + lightweight request/response schemas."""

from datetime import datetime

from pydantic import BaseModel, EmailStr
from pydantic import Field as PydanticField
from sqlalchemy import Index
from sqlmodel import Field, SQLModel

from .clock import utcnow


# ----------------------------- DB tables -----------------------------
class User(SQLModel, table=True):
    id: int | None = Field(default=None, primary_key=True)
    email: str = Field(index=True, unique=True)
    hashed_password: str
    is_admin: bool = False
    created_at: datetime = Field(default_factory=utcnow)


class Device(SQLModel, table=True):
    id: int | None = Field(default=None, primary_key=True)
    uid: str = Field(index=True, unique=True)  # stable device id (e.g. smartyy-xxxx)
    device_type: str  # "sensor_node", "smart_light", ...
    name: str = "New Device"
    room: str = ""
    owner_id: int | None = Field(default=None, foreign_key="user.id", index=True)
    claim_code: str = Field(index=True)  # printed on the device / QR for pairing
    # The device's address on the wireless protocol, learned when a controller
    # claims it. Null until then — a device claimed straight from the app has
    # no controller and so nothing can relay to it. See routers/gateway.py.
    protocol_uid: int | None = Field(default=None, index=True)
    device_key: str  # SHA-256 of the device's secret, never the secret itself
    fw_version: str = "0.0.0"
    hw_revision: str = "A"
    online: bool = False
    last_seen: datetime | None = None
    created_at: datetime = Field(default_factory=utcnow)


class GuestGrant(SQLModel, table=True):
    id: int | None = Field(default=None, primary_key=True)
    owner_id: int = Field(foreign_key="user.id", index=True)
    code: str = Field(index=True, unique=True)  # the shareable access code
    label: str = ""  # e.g. "Dog sitter"
    device_uids: str = ""  # comma-separated allowed uids
    expires_at: datetime
    created_at: datetime = Field(default_factory=utcnow)


class PushToken(SQLModel, table=True):
    id: int | None = Field(default=None, primary_key=True)
    user_id: int = Field(foreign_key="user.id", index=True)
    expo_token: str = Field(index=True, unique=True)
    platform: str = ""  # "ios" | "android"
    created_at: datetime = Field(default_factory=utcnow)


class Telemetry(SQLModel, table=True):
    """A single reading. This is the table that actually grows.

    Every read of it filters on device_uid and orders by ts descending, so the
    composite index is what that query needs — with only the two separate
    single-column indexes the planner picks one and sorts the rest by hand.
    """

    __table_args__ = (Index("ix_telemetry_device_ts", "device_uid", "ts"),)

    id: int | None = Field(default=None, primary_key=True)
    device_uid: str = Field(index=True)
    metric: str  # "temperature", "co2", "occupancy", ...
    value: float
    ts: datetime = Field(default_factory=utcnow, index=True)


class Firmware(SQLModel, table=True):
    id: int | None = Field(default=None, primary_key=True)
    device_type: str = Field(index=True)
    version: str
    filename: str
    min_compatible: str = "0.0.0"  # future-proofing: oldest interop version
    notes: str = ""
    created_at: datetime = Field(default_factory=utcnow)


# --------------------------- API schemas -----------------------------
# Minimum password length. Eight is the NIST floor and the shortest thing
# worth calling a password; there was no minimum at all before, so "a" was a
# valid account password.
PASSWORD_MIN_LENGTH = 8

# Upper bound because bcrypt silently truncates at 72 bytes: without this, two
# different long passwords can hash the same and both would log in.
PASSWORD_MAX_LENGTH = 72


class RegisterIn(BaseModel):
    email: EmailStr
    password: str = PydanticField(
        min_length=PASSWORD_MIN_LENGTH,
        max_length=PASSWORD_MAX_LENGTH,
    )


class TokenOut(BaseModel):
    access_token: str
    token_type: str = "bearer"


class PushRegisterIn(BaseModel):
    expo_token: str
    platform: str = ""


class GuestCreate(BaseModel):
    label: str = ""
    device_uids: list[str]
    hours: int = 24  # grant lifetime


class GuestOut(BaseModel):
    id: int
    code: str
    label: str
    device_uids: list[str]
    expires_at: datetime


class GuestCommandIn(BaseModel):
    uid: str
    cmd: str
    params: dict = {}


class ProvisionIn(BaseModel):
    device_type: str
    hw_revision: str = "A"


class ProvisionOut(BaseModel):
    uid: str
    claim_code: str
    device_key: str  # returned ONCE at manufacturing; flashed into the device


class ClaimIn(BaseModel):
    claim_code: str
    name: str | None = None
    room: str | None = None


class GatewayClaimIn(ClaimIn):
    """A claim performed by a controller on behalf of its owner.

    Carries the protocol UID the controller assigned when it paired the
    device, which is the whole point: claiming and pairing become one act, so
    the two identifier spaces are linked at the moment both are known.
    """

    protocol_uid: int


class DeviceOut(BaseModel):
    uid: str
    device_type: str
    name: str
    room: str
    fw_version: str
    online: bool
    last_seen: datetime | None = None


class DevicePatch(BaseModel):
    name: str | None = None
    room: str | None = None


class CommandIn(BaseModel):
    cmd: str  # e.g. "ON", "OFF", "SET_LEVEL"
    params: dict = {}


class TelemetryIn(BaseModel):
    readings: dict  # {"temperature": 22.4, "co2": 610}
    fw_version: str | None = None


class ManifestOut(BaseModel):
    version: str
    file: str
    min_compatible: str
