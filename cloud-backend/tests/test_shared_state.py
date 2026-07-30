"""Both state backends must behave identically, and Redis must cross workers.

The in-memory backend is the default and is exercised by every other test in
the suite. What needs its own coverage is the Redis one, and specifically the
thing memory cannot do: a command queued on worker A being visible to worker
B, and an event published by A reaching a socket held by B.

fakeredis stands in for a server. It implements lists and pub/sub, which is
all this uses.
"""

import asyncio

import pytest

from app.state import (
    MAX_PENDING_PER_DEVICE,
    MemoryCommandQueue,
    MemoryEventBus,
    RedisCommandQueue,
    RedisEventBus,
)


def _fakeredis():
    fakeredis = pytest.importorskip("fakeredis")
    return fakeredis.aioredis.FakeRedis(decode_responses=True)


@pytest.fixture(params=["memory", "redis"])
def queue(request):
    """A fresh queue per test, once per implementation.

    Built as a fixture rather than a parametrize list so the two backends do
    not share instances across tests — state leaking between cases is exactly
    the kind of thing that makes a suite lie.
    """
    if request.param == "memory":
        return MemoryCommandQueue()
    return RedisCommandQueue(_fakeredis())


def test_push_then_pop_all_round_trips(queue):
    async def go():
        assert await queue.push("dev-1", {"cmd": "ON", "params": {}}) == 1
        assert await queue.push("dev-1", {"cmd": "OFF", "params": {"x": 1}}) == 2
        assert await queue.depth("dev-1") == 2

        items = await queue.pop_all("dev-1")
        assert [i["cmd"] for i in items] == ["ON", "OFF"]
        assert items[1]["params"] == {"x": 1}

        # Draining empties it.
        assert await queue.depth("dev-1") == 0
        assert await queue.pop_all("dev-1") == []

    asyncio.run(go())


def test_queue_is_capped_and_keeps_the_newest(queue):
    async def go():
        for i in range(MAX_PENDING_PER_DEVICE + 10):
            await queue.push("dev-2", {"cmd": f"C{i}"})
        assert await queue.depth("dev-2") == MAX_PENDING_PER_DEVICE

        items = await queue.pop_all("dev-2")
        assert items[-1]["cmd"] == f"C{MAX_PENDING_PER_DEVICE + 9}"
        assert items[0]["cmd"] == "C10"

    asyncio.run(go())


def test_devices_do_not_share_a_queue(queue):
    async def go():
        await queue.push("dev-a", {"cmd": "ON"})
        await queue.push("dev-b", {"cmd": "OFF"})
        assert [i["cmd"] for i in await queue.pop_all("dev-a")] == ["ON"]
        assert [i["cmd"] for i in await queue.pop_all("dev-b")] == ["OFF"]

    asyncio.run(go())


def test_a_command_queued_on_one_worker_is_visible_to_another():
    """The whole reason Redis is here. Two queue objects, one Redis."""

    async def go():
        shared = _fakeredis()
        worker_a = RedisCommandQueue(shared)
        worker_b = RedisCommandQueue(shared)

        await worker_a.push("dev-3", {"cmd": "UNLOCK"})
        # The device's poll lands on the other worker.
        assert [i["cmd"] for i in await worker_b.pop_all("dev-3")] == ["UNLOCK"]

    asyncio.run(go())


def test_memory_queues_really_are_isolated():
    """Contrast: this is the bug Redis exists to fix, pinned so the point of
    the abstraction is not lost."""

    async def go():
        worker_a = MemoryCommandQueue()
        worker_b = MemoryCommandQueue()
        await worker_a.push("dev-4", {"cmd": "UNLOCK"})
        assert await worker_b.pop_all("dev-4") == []

    asyncio.run(go())


def test_memory_bus_delivers_locally():
    async def go():
        seen = []

        async def deliver(user_id, message):
            seen.append((user_id, message))

        bus = MemoryEventBus()
        await bus.start(deliver)
        await bus.publish(7, {"type": "telemetry"})
        assert seen == [(7, {"type": "telemetry"})]

    asyncio.run(go())


def test_an_event_published_on_one_worker_reaches_a_socket_on_another():
    """Sockets cannot cross workers; events must."""

    async def go():
        shared = _fakeredis()
        publisher = RedisEventBus(shared)
        subscriber = RedisEventBus(shared)

        received = asyncio.Queue()

        async def deliver(user_id, message):
            await received.put((user_id, message))

        await subscriber.start(deliver)
        try:
            # Give the subscriber a moment to actually subscribe.
            await asyncio.sleep(0.05)
            await publisher.publish(42, {"type": "telemetry", "uid": "smartyy-x"})

            user_id, message = await asyncio.wait_for(received.get(), timeout=2.0)
            assert user_id == 42
            assert message["uid"] == "smartyy-x"
        finally:
            await subscriber.stop()

    asyncio.run(go())


def test_the_subscriber_shuts_down_cleanly():
    async def go():
        async def deliver(user_id, message):
            pass

        bus = RedisEventBus(_fakeredis())
        await bus.start(deliver)
        await bus.stop()
        assert bus._task is None

    asyncio.run(go())
