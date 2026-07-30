"""Configuration — read from environment with safe dev defaults."""

import os
from typing import ClassVar


class Settings:
    SECRET_KEY: str = os.environ.get("SMARTYY_SECRET_KEY", "dev-only-change-me")
    DB_URL: str = os.environ.get("SMARTYY_DB_URL", "sqlite:///./smartyy.db")
    # Token lifetime: default 12h. Set via env for longer-lived sessions.
    ACCESS_TOKEN_MINUTES: int = int(os.environ.get("SMARTYY_ACCESS_TOKEN_MINUTES", "720"))
    FIRMWARE_DIR: str = os.environ.get("SMARTYY_FIRMWARE_DIR", "./firmware_store")
    # CORS: comma-separated allowlist. Defaults to localhost dev origins only —
    # NOT "*", so a misconfigured prod deploy fails closed instead of open.
    CORS_ORIGINS: ClassVar[list[str]] = [
        o.strip()
        for o in os.environ.get(
            "SMARTYY_CORS_ORIGINS",
            "http://localhost:8081,http://localhost:19006,http://localhost:3000",
        ).split(",")
        if o.strip()
    ]
    # Shared secret required to mint device identities (/devices/provision).
    # Manufacturing/provisioning tooling sends this; end users never see it.
    PROVISION_KEY: str = os.environ.get("SMARTYY_PROVISION_KEY", "dev-provision-key-change-me")
    # Shared secret for internal service-to-service reads (/fleet).
    # Used by the admin panel to mirror device state for support staff.
    # Distinct from PROVISION_KEY so leaking the read-only ops key cannot be
    # escalated into minting device identities.
    FLEET_KEY: str = os.environ.get("SMARTYY_FLEET_KEY", "dev-fleet-key-change-me")
    # Rate limiting on auth endpoints. Disable (set "0") only for tests.
    RATE_LIMIT_ENABLED: bool = os.environ.get("SMARTYY_RATE_LIMIT", "1") != "0"
    # Run `alembic upgrade head` on startup. Right for one process, wrong
    # for several racing to run the same DDL - see database.init_db.
    AUTO_MIGRATE: bool = os.environ.get("SMARTYY_AUTO_MIGRATE", "1") != "0"
    # Shared state for multi-worker deploys. Empty = in-memory, single
    # worker. Set to e.g. redis://localhost:6379/0 to scale out.
    REDIS_URL: str = os.environ.get("SMARTYY_REDIS_URL", "")
    # Public https:// origin, if there is one. Presence of this is what
    # turns on HSTS — setting it during local http development would pin a
    # browser to https://localhost.
    PUBLIC_ORIGIN: str = os.environ.get("SMARTYY_PUBLIC_ORIGIN", "")
    ALGORITHM: str = "HS256"

    @property
    def is_https_deployment(self) -> bool:
        return self.PUBLIC_ORIGIN.startswith("https://")

    @property
    def is_dev_secret(self) -> bool:
        return self.SECRET_KEY == "dev-only-change-me"

    @property
    def is_dev_provision_key(self) -> bool:
        return self.PROVISION_KEY == "dev-provision-key-change-me"

    @property
    def is_dev_fleet_key(self) -> bool:
        return self.FLEET_KEY == "dev-fleet-key-change-me"


settings = Settings()
