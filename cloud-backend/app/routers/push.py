"""Push registration + a helper to send Expo push notifications.

The phone app POSTs its Expo push token here after sign-in. Other parts of the
backend (e.g. telemetry alerting) can then call send_push_to_user() to notify a
user's devices via Expo's push service.
"""
import logging

import httpx
from fastapi import APIRouter, Depends
from sqlmodel import Session, select

from ..database import get_session
from ..models import User, PushToken, PushRegisterIn
from ..security import get_current_user

log = logging.getLogger("smartyy.push")
router = APIRouter(prefix="/push", tags=["push"])

EXPO_PUSH_URL = "https://exp.host/--/api/v2/push/send"


@router.post("/register")
def register(body: PushRegisterIn,
             user: User = Depends(get_current_user),
             session: Session = Depends(get_session)):
    """Store (or update) this user's Expo push token. Idempotent per token."""
    existing = session.exec(
        select(PushToken).where(PushToken.expo_token == body.expo_token)
    ).first()
    if existing:
        existing.user_id = user.id
        existing.platform = body.platform or existing.platform
        session.add(existing)
    else:
        session.add(PushToken(user_id=user.id, expo_token=body.expo_token,
                              platform=body.platform))
    session.commit()
    return {"ok": True}


async def send_push_to_user(session: Session, user_id: int, title: str, body: str,
                            data: dict | None = None) -> int:
    """Best-effort push to all of a user's registered devices via Expo.
    Returns the number of messages accepted. Safe to call from alert hooks."""
    tokens = session.exec(
        select(PushToken).where(PushToken.user_id == user_id)
    ).all()
    if not tokens:
        return 0
    messages = [{"to": t.expo_token, "title": title, "body": body,
                 "data": data or {}} for t in tokens]
    try:
        async with httpx.AsyncClient(timeout=10) as client:
            resp = await client.post(EXPO_PUSH_URL, json=messages)
            resp.raise_for_status()
    except Exception as e:  # network/credential issues shouldn't break callers
        log.warning("Expo push send failed: %s", e)
        return 0
    return len(messages)
