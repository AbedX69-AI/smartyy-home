"""In-memory runtime state for the scaffold: command queues + WS subscribers.

NOTE: in-memory is fine for a single-process dev/demo server. For production
scale, back these with Redis / a message broker so multiple workers share state.
"""

import logging
from collections import defaultdict

from fastapi import WebSocket

log = logging.getLogger("smartyy")

# Longest command backlog held for one device before the oldest are dropped.
#
# The queue only drains when the device polls /devices/{uid}/pending. A device
# that is unplugged never drains, so without a cap anyone holding a valid guest
# code could grow it without limit. Dropping the oldest is the right end to lose
# from: for "ON, OFF, ON" the most recent command is the intent.
MAX_PENDING_PER_DEVICE = 32

# pending commands per device uid: list of {"cmd":..., "params":...}
pending_commands: dict[str, list[dict]] = defaultdict(list)


def queue_command(uid: str, command: dict) -> int:
    """Append a command for a device, discarding the oldest past the cap.

    Returns the queue depth after the append.
    """
    queue = pending_commands[uid]
    queue.append(command)
    if len(queue) > MAX_PENDING_PER_DEVICE:
        dropped = len(queue) - MAX_PENDING_PER_DEVICE
        del queue[:dropped]
        log.warning("device %s queue full; dropped %d oldest command(s)", uid, dropped)
    return len(queue)


class WSManager:
    """Tracks connected app clients and pushes updates to the right ones.

    Sockets are keyed by authenticated user id. There is deliberately no
    "send to everyone" method: the previous version broadcast every device's
    telemetry to every open socket, so any connected client saw every
    household's sensor readings.
    """

    def __init__(self):
        self._clients: dict[int, list[WebSocket]] = defaultdict(list)

    async def connect(self, ws: WebSocket, user_id: int):
        await ws.accept()
        self._clients[user_id].append(ws)

    def disconnect(self, ws: WebSocket, user_id: int):
        sockets = self._clients.get(user_id)
        if not sockets:
            return
        if ws in sockets:
            sockets.remove(ws)
        if not sockets:
            del self._clients[user_id]

    def connection_count(self, user_id: int | None = None) -> int:
        if user_id is None:
            return sum(len(v) for v in self._clients.values())
        return len(self._clients.get(user_id, []))

    async def send_to_user(self, user_id: int | None, message: dict):
        """Deliver to every socket belonging to one user.

        A device that is provisioned but unclaimed has no owner, so user_id is
        None and its traffic goes nowhere. That is correct: nobody is entitled
        to it yet.
        """
        if user_id is None:
            return
        dead = []
        for ws in list(self._clients.get(user_id, [])):
            try:
                await ws.send_json(message)
            # Broad on purpose: one broken socket must not stop the rest.
            except Exception:
                dead.append(ws)
        for ws in dead:
            self.disconnect(ws, user_id)

    def clear(self):
        """Drop all tracked sockets. Test helper."""
        self._clients.clear()


ws_manager = WSManager()
