"""In-memory runtime state for the scaffold: command queues + WS subscribers.

NOTE: in-memory is fine for a single-process dev/demo server. For production
scale, back these with Redis / a message broker so multiple workers share state.
"""
from collections import defaultdict
from typing import Dict, List
from fastapi import WebSocket

# pending commands per device uid: list of {"cmd":..., "params":...}
pending_commands: Dict[str, List[dict]] = defaultdict(list)


class WSManager:
    """Tracks connected app clients and broadcasts device updates to them."""
    def __init__(self):
        self.clients: List[WebSocket] = []

    async def connect(self, ws: WebSocket):
        await ws.accept()
        self.clients.append(ws)

    def disconnect(self, ws: WebSocket):
        if ws in self.clients:
            self.clients.remove(ws)

    async def broadcast(self, message: dict):
        dead = []
        for ws in self.clients:
            try:
                await ws.send_json(message)
            except Exception:
                dead.append(ws)
        for ws in dead:
            self.disconnect(ws)


ws_manager = WSManager()
