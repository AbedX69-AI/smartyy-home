"""Configuration — read from environment with safe dev defaults."""
import os


class Settings:
    SECRET_KEY: str = os.environ.get("SMARTYY_SECRET_KEY", "dev-only-change-me")
    DB_URL: str = os.environ.get("SMARTYY_DB_URL", "sqlite:///./smartyy.db")
    ACCESS_TOKEN_MINUTES: int = int(os.environ.get("SMARTYY_ACCESS_TOKEN_MINUTES", "43200"))
    FIRMWARE_DIR: str = os.environ.get("SMARTYY_FIRMWARE_DIR", "./firmware_store")
    CORS_ORIGINS: list = os.environ.get("SMARTYY_CORS_ORIGINS", "*").split(",")
    ALGORITHM: str = "HS256"

    @property
    def is_dev_secret(self) -> bool:
        return self.SECRET_KEY == "dev-only-change-me"


settings = Settings()
