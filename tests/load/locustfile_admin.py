"""Locust load test — admin-panel (Express).

Run (with panel on :3000, seeded DB):
    locust -f tests/load/locustfile_admin.py --headless -u 30 -r 5 -t 60s -H http://localhost:3000

Simulates:
  * AdminUser     — dashboard views, customer lists, ticket queues, search
  * ControllerSim — ESP32 controllers phoning home via /api/heartbeat
    (uses the same payload shape as admin-panel/tools/mock-heartbeat.js)
"""
import random
from locust import HttpUser, task, between

ROLES = ["controller", "light", "garage", "socket", "sensor", "room_ctrl"]
# Seeded controller MACs from database.js seedDemoData
SEEDED_MACS = [f"AA:BB:CC:DD:EE:{i:02d}" for i in range(1, 7)]


class AdminUser(HttpUser):
    weight = 1
    wait_time = between(1.0, 3.0)

    def on_start(self):
        r = self.client.post("/api/login",
                             json={"username": "admin", "password": "admin123"})
        self.auth = {"Authorization": f"Bearer {r.json()['token']}"}

    @task(4)
    def dashboard(self):
        self.client.get("/api/dashboard", headers=self.auth)

    @task(3)
    def customers(self):
        self.client.get("/api/customers", headers=self.auth)

    @task(2)
    def tickets(self):
        self.client.get("/api/tickets?status=open", headers=self.auth)

    @task(2)
    def devices(self):
        self.client.get("/api/devices", headers=self.auth)

    @task(1)
    def search(self):
        self.client.get("/api/search?q=light", headers=self.auth)


class ControllerSim(HttpUser):
    weight = 2
    wait_time = between(2.0, 5.0)

    def on_start(self):
        self.mac = random.choice(SEEDED_MACS)

    @task
    def heartbeat(self):
        devices = [{
            "mac": f"DE:AD:BE:EF:{i:02d}:01",
            "name": f"{ROLES[i % len(ROLES)]} {i}",
            "role": ROLES[i % len(ROLES)],
            "fw_major": 2, "fw_minor": 0,
            "board_type": "ESP32-C6",
            "error_count": 0,
        } for i in range(4)]
        self.client.post("/api/heartbeat",
                         json={"controller_mac": self.mac,
                               "ip": "192.168.1.50",
                               "fw_version": "2.1.0",
                               "wifi_ssid": "LoadNet",
                               "devices": devices})
