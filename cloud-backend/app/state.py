"""Runtime state: command queues + realtime fan-out.

Two things live here that a second worker would otherwise not share:

  * **Command queues.** A device polls `/devices/{uid}/pending`. If the queue
    lives in worker A's memory and the poll lands on worker B, the command is
    lost — silently, and only under load, which is the worst way to find out.

  * **Socket delivery.** WebSockets are objects, not data: a socket held by
    worker A cannot be written to from worker B, ever. So sockets stay local
    and the *event* is what crosses workers. Each worker subscribes to a bus
    and delivers to whatever sockets it happens to hold.

Both sit behind an interface with an in-memory implementation (the default —
one process, no dependencies) and a Redis one. Set `SMARTYY_REDIS_URL` to
switch; nothing above this module changes.
"""

from __future__ import annotations

import asyncio
import contextlib
import json
import logging
from abc import ABC, abstractmethod
from collections import defaultdict

from fastapi import WebSocket

from .config import settings

log = logging.getLogger("smartyy")

# Longest command backlog held for one device before the oldest are dropped.
#
# The queue only drains when the device polls. A device that is unplugged never
# drains, so without a cap anyone holding a valid guest code could grow it
# without limit. Dropping the oldest is the right end to lose from: for
# "ON, OFF, ON" the most recent command is the intent.
MAX_PENDING_PER_DEVICE = 32

# Redis channel carrying realtime events between workers.
EVENT_CHANNEL = "smartyy:events"


# ─── Command queue ────────────────────────────────────────────────────────


class CommandQueue(ABC):
    """Per-device command backlog."""

    @abstractmethod
    async def push(self, uid: str, command: dict) -> int:
        """Append a command, discarding the oldest past the cap. Returns depth."""

    @abstractmethod
    async def pop_all(self, uid: str) -> list[dict]:
        """Take everything queued for a device and clear it."""

    @abstractmethod
    async def depth(self, uid: str) -> int: ...

    @abstractmethod
    async def clear(self) -> None:
        """Drop everything. Used between tests."""


class MemoryCommandQueue(CommandQueue):
    def __init__(self):
        self._queues: dict[str, list[dict]] = defaultdict(list)

    async def push(self, uid: str, command: dict) -> int:
        queue = self._queues[uid]
        queue.append(command)
        if len(queue) > MAX_PENDING_PER_DEVICE:
            dropped = len(queue) - MAX_PENDING_PER_DEVICE
            del queue[:dropped]
            log.warning("device %s queue full; dropped %d oldest command(s)", uid, dropped)
        return len(queue)

    async def pop_all(self, uid: str) -> list[dict]:
        return self._queues.pop(uid, [])

    async def depth(self, uid: str) -> int:
        return len(self._queues.get(uid, []))

    async def clear(self) -> None:
        self._queues.clear()


class RedisCommandQueue(CommandQueue):
    """Queue backed by a Redis list, so every worker sees the same backlog."""

    def __init__(self, client):
        self._redis = client

    @staticmethod
    def _key(uid: str) -> str:
        return f"smartyy:pending:{uid}"

    async def push(self, uid: str, command: dict) -> int:
        key = self._key(uid)
        # RPUSH then LTRIM to the last N: one round trip, and the trim keeps
        # the newest, matching the in-memory behaviour.
        pipe = self._redis.pipeline()
        pipe.rpush(key, json.dumps(command))
        pipe.ltrim(key, -MAX_PENDING_PER_DEVICE, -1)
        pipe.llen(key)
        return (await pipe.execute())[-1]

    async def pop_all(self, uid: str) -> list[dict]:
        key = self._key(uid)
        pipe = self._redis.pipeline()
        pipe.lrange(key, 0, -1)
        pipe.delete(key)
        raw = (await pipe.execute())[0]
        return [json.loads(item) for item in raw]

    async def depth(self, uid: str) -> int:
        return await self._redis.llen(self._key(uid))

    async def clear(self) -> None:
        keys = [k async for k in self._redis.scan_iter("smartyy:pending:*")]
        if keys:
            await self._redis.delete(*keys)


# ─── Event bus ────────────────────────────────────────────────────────────


class EventBus(ABC):
    """Carries a realtime event to whichever worker holds the user's socket."""

    @abstractmethod
    async def publish(self, user_id: int, message: dict) -> None: ...

    # Optional hooks, not abstract: MemoryEventBus has nothing to tear down,
    # and forcing every implementation to write `pass` buys nothing.
    async def start(self, deliver) -> None:  # noqa: B027
        """Begin delivering incoming events to `deliver(user_id, message)`."""

    async def stop(self) -> None:  # noqa: B027
        """Stop delivering. Safe to call when never started."""


class MemoryEventBus(EventBus):
    """Single process: the socket is always right here."""

    def __init__(self):
        self._deliver = None

    async def publish(self, user_id: int, message: dict) -> None:
        if self._deliver is not None:
            await self._deliver(user_id, message)

    async def start(self, deliver) -> None:
        self._deliver = deliver


class RedisEventBus(EventBus):
    """Pub/sub fan-out. Every worker receives; only the one holding the socket
    has anywhere to put it."""

    def __init__(self, client):
        self._redis = client
        self._task: asyncio.Task | None = None
        self._pubsub = None

    async def publish(self, user_id: int, message: dict) -> None:
        await self._redis.publish(
            EVENT_CHANNEL, json.dumps({"user_id": user_id, "message": message})
        )

    async def start(self, deliver) -> None:
        self._pubsub = self._redis.pubsub()
        await self._pubsub.subscribe(EVENT_CHANNEL)

        async def pump():
            try:
                async for raw in self._pubsub.listen():
                    if raw is None or raw.get("type") != "message":
                        continue
                    try:
                        payload = json.loads(raw["data"])
                    except (TypeError, ValueError):
                        log.warning("undecodable event on %s", EVENT_CHANNEL)
                        continue
                    await deliver(payload["user_id"], payload["message"])
            except asyncio.CancelledError:
                raise
            except Exception:
                # Broad on purpose: the subscriber dying quietly would mean
                # realtime silently stops while the API looks healthy.
                log.exception("event bus subscriber stopped")

        self._task = asyncio.create_task(pump())

    async def stop(self) -> None:
        if self._task is not None:
            self._task.cancel()
            with contextlib.suppress(asyncio.CancelledError):
                await self._task
            self._task = None
        if self._pubsub is not None:
            await self._pubsub.unsubscribe(EVENT_CHANNEL)
            await self._pubsub.aclose()
            self._pubsub = None


# ─── Socket registry ──────────────────────────────────────────────────────


class WSManager:
    """Sockets held by *this* worker, keyed by authenticated user id.

    There is deliberately no "send to everyone": an earlier version broadcast
    every device's telemetry to every open socket, so any connected client saw
    every household's readings.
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
        """Publish an event addressed to one user.

        A device that is provisioned but unclaimed has no owner, so user_id is
        None and the event goes nowhere. That is correct — nobody is entitled
        to it yet.
        """
        if user_id is None:
            return
        await event_bus.publish(user_id, message)

    async def deliver_local(self, user_id: int, message: dict):
        """Write to this worker's own sockets. Called by the bus."""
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


# ─── Wiring ───────────────────────────────────────────────────────────────

ws_manager = WSManager()
command_queue: CommandQueue = MemoryCommandQueue()
event_bus: EventBus = MemoryEventBus()
_redis_client = None


async def start_state() -> None:
    """Choose the backends and start the subscriber. Called from the lifespan."""
    global command_queue, event_bus, _redis_client

    if settings.REDIS_URL:
        import redis.asyncio as aioredis

        _redis_client = aioredis.from_url(settings.REDIS_URL, decode_responses=True)
        command_queue = RedisCommandQueue(_redis_client)
        event_bus = RedisEventBus(_redis_client)
        log.info("shared state on Redis (%s) — safe to run multiple workers", settings.REDIS_URL)
    else:
        command_queue = MemoryCommandQueue()
        event_bus = MemoryEventBus()
        log.info("shared state in memory — run a single worker, or set SMARTYY_REDIS_URL")

    await event_bus.start(ws_manager.deliver_local)


async def stop_state() -> None:
    await event_bus.stop()
    if _redis_client is not None:
        await _redis_client.aclose()


async def queue_command(uid: str, command: dict) -> int:
    """Append a command for a device. Returns the queue depth."""
    return await command_queue.push(uid, command)
