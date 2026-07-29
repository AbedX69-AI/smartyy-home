"""Minimal async load generator (httpx) — fallback for environments where
locust/gevent won't run. Same traffic mix as the locustfiles.

    python3 loadgen.py cloud http://localhost:8000 --users 40 --seconds 20
    python3 loadgen.py admin http://localhost:3000 --users 30 --seconds 20
"""

import argparse
import asyncio
import random
import string
import time
from collections import defaultdict

import httpx

STATS = defaultdict(list)  # name -> [latency_ms]
ERRORS = defaultdict(int)  # name -> count
STOP = False


def rec(name, ms, ok):
    if ok:
        STATS[name].append(ms)
    else:
        ERRORS[name] += 1


async def timed(client, name, method, url, **kw):
    t0 = time.perf_counter()
    try:
        r = await client.request(method, url, **kw)
        ok = r.status_code < 500
        rec(name, (time.perf_counter() - t0) * 1000, ok)
        if not ok:
            ERRORS[f"{name} [{r.status_code}]"] += 0  # keyed below
            ERRORS[name + f" HTTP{r.status_code}"] += 1
        return r
    except Exception as e:
        rec(name, (time.perf_counter() - t0) * 1000, False)
        ERRORS[name + " EXC:" + type(e).__name__] += 1
        return None


def rand_email():
    return "load_" + "".join(random.choices(string.ascii_lowercase, k=10)) + "@t.com"


# ── cloud-backend user loops ─────────────────────────────────────────
async def cloud_app_user(base):
    await asyncio.sleep(random.uniform(0, 5))  # STAGGER: ramp like locust spawn-rate
    async with httpx.AsyncClient(base_url=base, timeout=10) as c:
        r = await timed(
            c,
            "register",
            "POST",
            "/auth/register",
            json={"email": rand_email(), "password": "loadtest123"},
        )
        if not r or r.status_code != 201:
            return
        auth = {"Authorization": f"Bearer {r.json()['access_token']}"}
        prov = await timed(
            c, "provision", "POST", "/devices/provision", json={"device_type": "sensor_node"}
        )
        p = prov.json()
        await timed(
            c, "claim", "POST", "/devices/claim", json={"claim_code": p["claim_code"]}, headers=auth
        )
        uid = p["uid"]
        while not STOP:
            await timed(c, "list_devices", "GET", "/devices", headers=auth)
            await timed(c, "history", "GET", f"/devices/{uid}/telemetry?limit=50", headers=auth)
            await timed(
                c,
                "command",
                "POST",
                f"/devices/{uid}/command",
                json={"cmd": "ON", "params": {}},
                headers=auth,
            )
            await asyncio.sleep(random.uniform(0.05, 0.3))


async def cloud_device(base):
    await asyncio.sleep(random.uniform(0, 5))  # STAGGER
    async with httpx.AsyncClient(base_url=base, timeout=10) as c:
        prov = await timed(
            c, "provision", "POST", "/devices/provision", json={"device_type": "smart_light"}
        )
        if not prov:
            return
        p = prov.json()
        hdr = {"X-Device-Uid": p["uid"], "X-Device-Key": p["device_key"]}
        while not STOP:
            await timed(
                c,
                "telemetry",
                "POST",
                "/telemetry",
                json={"readings": {"temperature": random.uniform(18, 32)}},
                headers=hdr,
            )
            await timed(c, "pending", "GET", f"/devices/{p['uid']}/pending", headers=hdr)
            await asyncio.sleep(random.uniform(0.05, 0.3))


# ── admin-panel user loops ───────────────────────────────────────────


async def admin_user(base):
    await asyncio.sleep(random.uniform(0, 5))  # STAGGER
    async with httpx.AsyncClient(base_url=base, timeout=10) as c:
        r = await timed(
            c, "login", "POST", "/api/login", json={"username": "admin", "password": "admin123"}
        )
        if not r or r.status_code != 200:
            return
        auth = {"Authorization": f"Bearer {r.json()['token']}"}
        while not STOP:
            await timed(c, "dashboard", "GET", "/api/dashboard", headers=auth)
            await timed(c, "customers", "GET", "/api/customers", headers=auth)
            await timed(c, "tickets", "GET", "/api/tickets?status=open", headers=auth)
            await timed(c, "search", "GET", "/api/search?q=light", headers=auth)
            await asyncio.sleep(random.uniform(0.05, 0.3))


async def admin_devices(base):
    """Browse the mirrored device views.

    The old profile in this slot posted controller heartbeats to
    /api/heartbeat. That endpoint is gone - devices talk to the cloud backend
    now, and this panel mirrors state from it (see
    docs/architecture/BACKEND-BOUNDARY.md). The load that matters here is
    therefore staff reading device pages, not hardware writing to them.
    """
    await asyncio.sleep(random.uniform(0, 5))  # STAGGER
    async with httpx.AsyncClient(base_url=base, timeout=10) as c:
        r = await timed(
            c, "login", "POST", "/api/login", json={"username": "admin", "password": "admin123"}
        )
        if not r or r.status_code != 200:
            return
        auth = {"Authorization": f"Bearer {r.json()['token']}"}
        while not STOP:
            await timed(c, "devices", "GET", "/api/devices", headers=auth)
            await timed(c, "devices_online", "GET", "/api/devices?online=1", headers=auth)
            await timed(c, "installations", "GET", "/api/installations", headers=auth)
            await asyncio.sleep(random.uniform(0.2, 0.8))


async def main():
    global STOP
    ap = argparse.ArgumentParser()
    ap.add_argument("profile", choices=["cloud", "admin"])
    ap.add_argument("base")
    ap.add_argument("--users", type=int, default=30)
    ap.add_argument("--seconds", type=int, default=20)
    args = ap.parse_args()

    if args.profile == "cloud":
        tasks = [
            cloud_app_user(args.base) if i % 3 == 0 else cloud_device(args.base)
            for i in range(args.users)
        ]
    else:
        tasks = [
            admin_user(args.base) if i % 3 == 0 else admin_devices(args.base)
            for i in range(args.users)
        ]

    t0 = time.time()
    runners = [asyncio.create_task(t) for t in tasks]
    await asyncio.sleep(args.seconds)
    STOP = True
    await asyncio.gather(*runners, return_exceptions=True)
    dur = time.time() - t0

    total = sum(len(v) for v in STATS.values())
    print(f"\n=== {args.profile} @ {args.base} | {args.users} users | {dur:.1f}s ===")
    print(f"{'endpoint':<16}{'reqs':>7}{'rps':>8}{'p50ms':>8}{'p95ms':>8}{'maxms':>8}")
    for name, lat in sorted(STATS.items()):
        lat.sort()
        n = len(lat)
        p50 = lat[n // 2] if n else 0
        p95 = lat[int(n * 0.95)] if n else 0
        print(f"{name:<16}{n:>7}{n / dur:>8.1f}{p50:>8.1f}{p95:>8.1f}{lat[-1] if n else 0:>8.1f}")
    print(f"TOTAL: {total} requests, {total / dur:.1f} req/s overall")
    if ERRORS:
        print("ERRORS:")
        for k, v in ERRORS.items():
            if v:
                print(f"  {k}: {v}")
    else:
        print("ERRORS: none")


if __name__ == "__main__":
    asyncio.run(main())
