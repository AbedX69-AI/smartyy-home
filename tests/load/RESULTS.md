# Load test results — 2026-07-16 (Cowork sandbox, 4-core arm64, both servers single-process)

Tooling: `locustfile_cloud.py` / `locustfile_admin.py` for locust (use these on
a real machine/CI); numbers below from `loadgen.py` (asyncio fallback — locust's
gevent doesn't run in this sandbox).

## cloud-backend (uvicorn, 1 worker, SQLite)

| scenario                                      | result                                                  |
| --------------------------------------------- | ------------------------------------------------------- |
| 30 users, 20 s                                | **331 req/s, 0 errors**, hot-path p95 ≤ 26 ms           |
| 80 users (staggered ramp), 14 s               | **379 req/s, 0 errors**, p95 ≤ 204 ms                   |
| 100 users, all connecting at the same instant | **BREAKS** — every register/provision times out (>10 s) |

The breakage is the cold-start stampede only: bcrypt hashing (~100 ms CPU each)
on 100 simultaneous `/auth/register` + `/devices/provision` calls saturates the
single worker before any request completes. With any realistic ramp the same
100 users are fine. Fixes if it ever matters: run >1 uvicorn worker, or move
hashing off the default threadpool. Not fixed — POC-acceptable, flagged.

Slow-by-design endpoints: register p50 ≈ 460 ms, provision p50 ≈ 145 ms
(bcrypt / token generation — intentional cost, once per account/device).

## admin-panel (node, better-sqlite3 WAL)

| scenario       | result                               |
| -------------- | ------------------------------------ |
| 30 users, 20 s | **234 req/s, 0 errors**, p95 ≤ 4 ms  |
| 80 users, 14 s | **479 req/s, 0 errors**, p95 ≤ 93 ms |

No breakage found. Heartbeat upserts (the ESP32 phone-home path, via the mock
sender payloads) sustained ~82 req/s alongside dashboard traffic — that's ~800×
more controllers than the POC will ever have.

## Reproduce

```bash
# terminal 1                                   # terminal 2
cd cloud-backend && uvicorn app.main:app       locust -f tests/load/locustfile_cloud.py \
                                                 --headless -u 50 -r 10 -t 60s -H http://localhost:8000

cd admin-panel && npm start                    locust -f tests/load/locustfile_admin.py \
                                                 --headless -u 30 -r 5 -t 60s -H http://localhost:3000

# no locust available? same mix:
python3 tests/load/loadgen.py cloud http://localhost:8000 --users 40 --seconds 30
python3 tests/load/loadgen.py admin http://localhost:3000 --users 30 --seconds 30
```
