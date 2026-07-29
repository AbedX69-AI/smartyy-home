"""Locust load test — cloud-backend (FastAPI).

Run (with backend on :8000):
    locust -f tests/load/locustfile_cloud.py --headless -u 50 -r 10 -t 60s -H http://localhost:8000

Simulates the two real traffic sources:
  * AppUser   — a phone app: login, list devices, read telemetry, queue commands
  * DeviceSim — an ESP32: push telemetry, poll pending commands, check OTA manifest
"""
import random
import string

from locust import HttpUser, between, task


def _rand_email() -> str:
    return "load_" + "".join(random.choices(string.ascii_lowercase, k=10)) + "@test.com"


class AppUser(HttpUser):
    weight = 1
    wait_time = between(0.5, 2.0)

    def on_start(self):
        r = self.client.post("/auth/register",
                             json={"email": _rand_email(), "password": "loadtest123"})
        self.token = r.json()["access_token"]
        self.auth = {"Authorization": f"Bearer {self.token}"}

        prov = self.client.post("/devices/provision",
                                json={"device_type": "sensor_node"}).json()
        self.uid = prov["uid"]
        self.dev_hdr = {"X-Device-Uid": prov["uid"], "X-Device-Key": prov["device_key"]}
        self.client.post("/devices/claim", json={"claim_code": prov["claim_code"]},
                         headers=self.auth)

    @task(4)
    def list_devices(self):
        self.client.get("/devices", headers=self.auth)

    @task(3)
    def read_history(self):
        self.client.get(f"/devices/{self.uid}/telemetry?limit=50", headers=self.auth,
                        name="/devices/[uid]/telemetry")

    @task(2)
    def queue_command(self):
        self.client.post(f"/devices/{self.uid}/command",
                         json={"cmd": "SET_LEVEL", "params": {"level": random.randint(0, 255)}},
                         headers=self.auth, name="/devices/[uid]/command")

    @task(1)
    def me(self):
        self.client.get("/auth/me", headers=self.auth)


class DeviceSim(HttpUser):
    weight = 2
    wait_time = between(1.0, 3.0)

    def on_start(self):
        prov = self.client.post("/devices/provision",
                                json={"device_type": "smart_light"}).json()
        self.uid = prov["uid"]
        self.hdr = {"X-Device-Uid": prov["uid"], "X-Device-Key": prov["device_key"]}

    @task(5)
    def push_telemetry(self):
        self.client.post("/telemetry",
                         json={"readings": {"temperature": round(random.uniform(18, 32), 1),
                                            "humidity": round(random.uniform(30, 70), 1)},
                               "fw_version": "2.0.0"},
                         headers=self.hdr)

    @task(3)
    def poll_pending(self):
        self.client.get(f"/devices/{self.uid}/pending", headers=self.hdr,
                        name="/devices/[uid]/pending")

    @task(1)
    def ota_manifest(self):
        with self.client.get("/ota/smart_light/manifest.json",
                             catch_response=True) as r:
            if r.status_code == 404:
                r.success()   # no firmware uploaded is fine
