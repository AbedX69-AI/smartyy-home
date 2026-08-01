"""Smartyy Home — cloud backend (optional layer for the mobile app).

Local control of devices never depends on this server. This backend adds:
accounts, remote access, telemetry history, command relay, and OTA hosting.

Run:  uvicorn app.main:app --reload
Docs: http://localhost:8000/docs
"""

import logging
import os
from contextlib import asynccontextmanager

from fastapi import FastAPI
from fastapi.middleware.cors import CORSMiddleware
from slowapi import _rate_limit_exceeded_handler
from slowapi.errors import RateLimitExceeded

from .config import settings
from .database import init_db
from .headers import SecurityHeadersMiddleware
from .ratelimit import limiter
from .routers import auth, devices, fleet, gateway, guests, ota, push, telemetry, ws
from .state import start_state, stop_state

log = logging.getLogger("smartyy")


@asynccontextmanager
async def lifespan(app: FastAPI):
    init_db()
    # Was a side effect of importing the ota router, which meant importing the
    # app for any reason - a test, a script - created a directory.
    os.makedirs(settings.FIRMWARE_DIR, exist_ok=True)
    if settings.is_dev_secret:
        log.warning("Using the DEV secret key. Set SMARTYY_SECRET_KEY in production!")
    if settings.is_dev_provision_key:
        log.warning("Using the DEV provisioning key. Set SMARTYY_PROVISION_KEY in production!")
    if settings.is_dev_fleet_key:
        log.warning("Using the DEV fleet key. Set SMARTYY_FLEET_KEY in production!")
    await start_state()
    try:
        yield
    finally:
        await stop_state()


app = FastAPI(title="Smartyy Home Cloud API", version="0.1.0", lifespan=lifespan)

app.state.limiter = limiter
app.add_exception_handler(RateLimitExceeded, _rate_limit_exceeded_handler)

app.add_middleware(SecurityHeadersMiddleware)

app.add_middleware(
    CORSMiddleware,
    allow_origins=settings.CORS_ORIGINS,
    allow_credentials=True,
    allow_methods=["*"],
    allow_headers=["*"],
)

app.include_router(auth.router)
app.include_router(devices.router)
app.include_router(telemetry.router)
app.include_router(ota.router)
app.include_router(ws.router)
app.include_router(push.router)
app.include_router(guests.router)
app.include_router(fleet.router)
app.include_router(gateway.router)


@app.get("/health", tags=["meta"])
def health():
    return {"status": "ok", "service": "smartyy-cloud", "version": app.version}


@app.get("/", tags=["meta"])
def root():
    return {"name": "Smartyy Home Cloud API", "docs": "/docs", "health": "/health"}
