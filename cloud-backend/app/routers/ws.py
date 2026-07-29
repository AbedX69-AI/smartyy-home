"""WebSocket for the app: live device telemetry + command events."""

from fastapi import APIRouter, WebSocket, WebSocketDisconnect

from ..state import ws_manager

router = APIRouter()


@router.websocket("/ws/app")
async def app_ws(ws: WebSocket):
    await ws_manager.connect(ws)
    try:
        await ws.send_json({"type": "hello", "msg": "connected to Smartyy realtime"})
        while True:
            # keep the connection open; clients may send pings/filters here
            await ws.receive_text()
    except WebSocketDisconnect:
        ws_manager.disconnect(ws)
    except Exception:
        ws_manager.disconnect(ws)
