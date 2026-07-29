"""Data models. SQLModel tables + lightweight request/response schemas."""
from datetime import datetime
from typing import Optional
from sqlmodel import SQLModel, Field
from pydantic import BaseModel, EmailStr


# ----------------------------- DB tables -----------------------------
class User(SQLModel, table=True):
    id: Optional[int] = Field(default=None, primary_key=True)
    email: str = Field(index=True, unique=True)
    hashed_password: str
    is_admin: bool = False
    created_at: datetime = Field(default_factory=datetime.utcnow)


class Device(SQLModel, table=True):
    id: Optional[int] = Field(default=None, primary_key=True)
    uid: str = Field(index=True, unique=True)          # stable device id (e.g. smartyy-xxxx)
    device_type: str                                   # "sensor_node", "smart_light", ...
    name: str = "New Device"
    room: str = ""
    owner_id: Optional[int] = Field(default=None, foreign_key="user.id", index=True)
    claim_code: str = Field(index=True)                # printed on the device / QR for pairing
    device_key: str                                    # secret the device uses to authenticate
    fw_version: str = "0.0.0"
    hw_revision: str = "A"
    online: bool = False
    last_seen: Optional[datetime] = None
    created_at: datetime = Field(default_factory=datetime.utcnow)


class GuestGrant(SQLModel, table=True):
    id: Optional[int] = Field(default=None, primary_key=True)
    owner_id: int = Field(foreign_key="user.id", index=True)
    code: str = Field(index=True, unique=True)         # the shareable access code
    label: str = ""                                    # e.g. "Dog sitter"
    device_uids: str = ""                              # comma-separated allowed uids
    expires_at: datetime
    created_at: datetime = Field(default_factory=datetime.utcnow)


class PushToken(SQLModel, table=True):
    id: Optional[int] = Field(default=None, primary_key=True)
    user_id: int = Field(foreign_key="user.id", index=True)
    expo_token: str = Field(index=True, unique=True)
    platform: str = ""                                 # "ios" | "android"
    created_at: datetime = Field(default_factory=datetime.utcnow)


class Telemetry(SQLModel, table=True):
    id: Optional[int] = Field(default=None, primary_key=True)
    device_uid: str = Field(index=True)
    metric: str                                        # "temperature", "co2", "occupancy", ...
    value: float
    ts: datetime = Field(default_factory=datetime.utcnow, index=True)


class Firmware(SQLModel, table=True):
    id: Optional[int] = Field(default=None, primary_key=True)
    device_type: str = Field(index=True)
    version: str
    filename: str
    min_compatible: str = "0.0.0"                       # future-proofing: oldest interop version
    notes: str = ""
    created_at: datetime = Field(default_factory=datetime.utcnow)


# --------------------------- API schemas -----------------------------
class RegisterIn(BaseModel):
    email: EmailStr
    password: str


class TokenOut(BaseModel):
    access_token: str
    token_type: str = "bearer"


class PushRegisterIn(BaseModel):
    expo_token: str
    platform: str = ""


class GuestCreate(BaseModel):
    label: str = ""
    device_uids: list[str]
    hours: int = 24                                    # grant lifetime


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
    device_key: str            # returned ONCE at manufacturing; flashed into the device


class ClaimIn(BaseModel):
    claim_code: str
    name: Optional[str] = None
    room: Optional[str] = None


class DeviceOut(BaseModel):
    uid: str
    device_type: str
    name: str
    room: str
    fw_version: str
    online: bool
    last_seen: Optional[datetime] = None


class DevicePatch(BaseModel):
    name: Optional[str] = None
    room: Optional[str] = None


class CommandIn(BaseModel):
    cmd: str                   # e.g. "ON", "OFF", "SET_LEVEL"
    params: dict = {}


class TelemetryIn(BaseModel):
    readings: dict             # {"temperature": 22.4, "co2": 610}
    fw_version: Optional[str] = None


class ManifestOut(BaseModel):
    version: str
    file: str
    min_compatible: str
