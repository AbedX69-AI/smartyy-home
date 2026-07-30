"""Migrations must build the same schema the models describe.

The risk with Alembic is drift: someone edits a model, forgets the migration,
tests keep passing because the test fixtures call create_all. These tests fail
in exactly that case.
"""

import os
import subprocess
import sys
from pathlib import Path

from sqlalchemy import create_engine, inspect
from sqlmodel import SQLModel

BACKEND = Path(__file__).resolve().parent.parent


def _alembic(args, db_url):
    """Run alembic in a subprocess so it reads DB_URL fresh.

    app.config snapshots the environment at import, so setting SMARTYY_DB_URL
    in-process after the test session has already imported the app would have
    no effect. Inherit os.environ rather than building one from scratch, or the
    child loses the paths that make `-m alembic` resolvable.
    """
    env = {**os.environ, "SMARTYY_DB_URL": db_url}
    return subprocess.run(
        [sys.executable, "-m", "alembic", *args],
        cwd=BACKEND,
        env=env,
        capture_output=True,
        text=True,
    )


def _schema(engine):
    """{table: (sorted columns, sorted index column-tuples)}."""
    insp = inspect(engine)
    out = {}
    for table in sorted(insp.get_table_names()):
        if table == "alembic_version":
            continue
        cols = sorted(c["name"] for c in insp.get_columns(table))
        idx = sorted(tuple(i["column_names"]) for i in insp.get_indexes(table))
        out[table] = (cols, idx)
    return out


def test_migrations_produce_the_schema_the_models_describe(tmp_path):
    migrated_path = tmp_path / "migrated.db"
    r = _alembic(["upgrade", "head"], f"sqlite:///{migrated_path}")
    assert r.returncode == 0, r.stderr

    from app import models  # noqa: F401

    direct_path = tmp_path / "direct.db"
    direct = create_engine(f"sqlite:///{direct_path}")
    SQLModel.metadata.create_all(direct)

    migrated = create_engine(f"sqlite:///{migrated_path}")
    assert _schema(migrated) == _schema(direct)


def test_no_model_change_is_missing_a_migration(tmp_path):
    """`alembic check` is the guard against editing a model and forgetting."""
    db = tmp_path / "check.db"
    up = _alembic(["upgrade", "head"], f"sqlite:///{db}")
    assert up.returncode == 0, up.stderr

    r = _alembic(["check"], f"sqlite:///{db}")
    assert r.returncode == 0, (
        "models and migrations disagree — run "
        "`alembic revision --autogenerate -m '<what changed>'`\n" + r.stdout + r.stderr
    )


def test_downgrade_of_the_baseline_is_reversible(tmp_path):
    db = tmp_path / "rev.db"
    url = f"sqlite:///{db}"
    assert _alembic(["upgrade", "head"], url).returncode == 0
    assert _alembic(["downgrade", "base"], url).returncode == 0

    engine = create_engine(url)
    assert _schema(engine) == {}, "downgrade left tables behind"

    assert _alembic(["upgrade", "head"], url).returncode == 0
    assert "device" in _schema(create_engine(url))
