"""Locust load test — admin-panel (Express).

Run (with panel on :3000, seeded DB):
    locust -f tests/load/locustfile_admin.py --headless -u 30 -r 5 -t 60s -H http://localhost:3000

Simulates:
  * AdminUser     — dashboard views, customer lists, ticket queues, search
  * DeviceBrowser — staff reading the mirrored device views
    (device traffic goes to the cloud backend, not here)
"""
import random
from locust import HttpUser, task, between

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


class DeviceBrowser(HttpUser):
    """Staff paging through device views.

    Was ControllerSim, which POSTed heartbeats to /api/heartbeat. That
    endpoint is gone - devices report to the cloud backend and this panel
    mirrors that state, so the load worth measuring here is reads.
    """
    weight = 2
    wait_time = between(2.0, 5.0)

    def on_start(self):
        r = self.client.post("/api/login",
                             json={"username": "admin", "password": "admin123"})
        self.auth = {"Authorization": f"Bearer {r.json()['token']}"}

    @task
    def browse_devices(self):
        """Read the mirrored device views.

        Replaces a heartbeat POST: /api/heartbeat no longer exists. Devices
        report to the cloud backend and this panel mirrors that state, so the
        realistic load on the panel is staff reading, not devices writing.
        """
        self.client.get("/api/devices", headers=self.auth, name="/api/devices")
        self.client.get("/api/devices?online=1", headers=self.auth,
                        name="/api/devices?online")
