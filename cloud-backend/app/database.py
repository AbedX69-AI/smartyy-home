"""Database engine + session helper (SQLModel / SQLite by default)."""

import logging
from pathlib import Path

from sqlmodel import Session, create_engine

from .config import settings

log = logging.getLogger("smartyy")

connect_args = {"check_same_thread": False} if settings.DB_URL.startswith("sqlite") else {}
engine = create_engine(settings.DB_URL, echo=False, connect_args=connect_args)


def run_migrations() -> None:
    """Bring the database up to the latest revision.

    Schema used to come from SQLModel.metadata.create_all, which only ever
    creates what is missing — it cannot alter or drop, so any change to a model
    silently did nothing to an existing database. Alembic owns the schema now
    and create_all is gone from the app path.
    """
    from alembic import command
    from alembic.config import Config

    ini = Path(__file__).resolve().parent.parent / "alembic.ini"
    cfg = Config(str(ini))
    cfg.set_main_option("script_location", str(ini.parent / "migrations"))
    cfg.set_main_option("sqlalchemy.url", settings.DB_URL)
    command.upgrade(cfg, "head")


def init_db() -> None:
    """Prepare the database for serving.

    Migrating on boot is convenient for a single-process deployment and wrong
    for several: N workers would race to run the same DDL. Hence the switch —
    leave it on for dev, turn it off in production and run
    `alembic upgrade head` as an explicit deploy step.
    """
    if not settings.AUTO_MIGRATE:
        log.info("AUTO_MIGRATE off; assuming the schema is already current")
        return
    run_migrations()


def get_session():
    with Session(engine) as session:
        yield session
