"""WebSocket for the app: live device telemetry + command events.

Authenticated on connect and scoped to the caller's own devices. Browsers and
React Native cannot set headers on a WebSocket handshake, so the JWT arrives as
a query parameter — the standard workaround. It must therefore be treated as
short-lived, and the connection must be wss:// in production or the token ends
up in proxy access logs.
"""

import logging

from fastapi import APIRouter, Depends, Query, WebSocket, WebSocketDisconnect, status
from jose import JWTError, jwt
from sqlmodel import Session

from ..config import settings
from ..database import get_session
from ..models import User
from ..state import ws_manager

router = APIRouter()
log = logging.getLogger("smartyy")


def _user_id_from_token(token: str, session: Session) -> int | None:
    """Resolve a JWT to a real user id, or None if it is not usable.

    This repeats the decode from security.get_current_user rather than reusing
    it, because that dependency is built on OAuth2PasswordBearer and reads an
    Authorization header that a WebSocket handshake cannot carry. The rules
    must stay identical: same key, same algorithm, and the user still has to
    exist. The session is injected rather than opened here so tests can point
    it at their own engine.
    """
    try:
        payload = jwt.decode(token, settings.SECRET_KEY, algorithms=[settings.ALGORITHM])
        user_id = int(payload.get("sub"))
    except (JWTError, TypeError, ValueError):
        return None

    return user_id if session.get(User, user_id) is not None else None


@router.websocket("/ws/app")
async def app_ws(
    ws: WebSocket,
    token: str = Query(default=""),
    session: Session = Depends(get_session),
):
    user_id = _user_id_from_token(token, session) if token else None
    if user_id is None:
        # Close before accepting, so an unauthenticated client never reaches a
        # state where it could receive a single message.
        await ws.close(code=status.WS_1008_POLICY_VIOLATION)
        return

    await ws_manager.connect(ws, user_id)
    try:
        await ws.send_json({"type": "hello", "msg": "connected to Smartyy realtime"})
        while True:
            # Keep the connection open; clients may send pings/filters here.
            await ws.receive_text()
    except WebSocketDisconnect:
        pass
    except Exception:
        # Broad on purpose: one bad socket must not take down the worker.
        log.exception("websocket error for user %s", user_id)
    finally:
        ws_manager.disconnect(ws, user_id)
