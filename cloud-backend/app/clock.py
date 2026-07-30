"""One clock for the whole backend.

Every timestamp in this service is naive UTC. Mixing naive and aware datetimes
is a TypeError waiting for the first comparison, so there is exactly one way to
ask what time it is.
"""

from datetime import datetime, timezone


def utcnow() -> datetime:
    """Current UTC time, as a naive datetime.

    `datetime.utcnow()` is deprecated from Python 3.12. Its obvious
    replacement, `datetime.now(timezone.utc)`, returns an *aware* value — and
    that cannot be dropped in blindly here, because these timestamps round-trip
    through SQLite columns declared without a timezone. An aware datetime is
    stored with its offset discarded and comes back naive, so the next
    comparison against an aware "now" raises:

        TypeError: can't compare offset-naive and offset-aware datetimes

    That would surface at runtime on the guest-expiry check, not at import, and
    only once a grant had been written and read back.

    So: read an aware clock, then drop the tzinfo deliberately. The whole
    system stays naive-UTC and the deprecation is gone. Making the columns
    timezone-aware is the better long-term answer and needs a migration.
    """
    # ruff suggests the datetime.UTC alias (UP017). Not taken: it is 3.11+,
    # timezone.utc is identical and also runs on 3.10, and a clock helper is
    # the last place worth narrowing the interpreter range over style.
    return datetime.now(timezone.utc).replace(tzinfo=None)  # noqa: UP017
