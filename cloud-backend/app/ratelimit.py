"""Shared rate limiter (slowapi). Keyed by client IP.

Disabled automatically under tests via SMARTYY_RATE_LIMIT=0 so the suite can
hammer /auth without tripping limits.
"""

from slowapi import Limiter
from slowapi.util import get_remote_address

from .config import settings

limiter = Limiter(key_func=get_remote_address, enabled=settings.RATE_LIMIT_ENABLED)
