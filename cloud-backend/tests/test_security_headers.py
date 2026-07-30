"""Password policy and response security headers.

Neither existed: "a" was a valid account password, and every response went out
with no security headers at all.
"""

import pytest

from app.models import PASSWORD_MAX_LENGTH, PASSWORD_MIN_LENGTH


@pytest.mark.parametrize("password", ["", "a", "short", "1234567"])
def test_short_passwords_are_refused(client, password):
    r = client.post("/auth/register", json={"email": "x@test.com", "password": password})
    assert r.status_code == 422, f"accepted a {len(password)}-character password"


def test_a_password_at_the_minimum_is_accepted(client):
    r = client.post(
        "/auth/register", json={"email": "ok@test.com", "password": "a" * PASSWORD_MIN_LENGTH}
    )
    assert r.status_code == 201, r.text


def test_a_password_past_bcrypts_limit_is_refused(client):
    """bcrypt truncates at 72 bytes.

    Without an upper bound two different long passwords hash identically and
    both would log in — the failure is silent, which is what makes it worth a
    test rather than a comment.
    """
    r = client.post(
        "/auth/register",
        json={"email": "long@test.com", "password": "a" * (PASSWORD_MAX_LENGTH + 1)},
    )
    assert r.status_code == 422


def test_security_headers_are_present(client):
    r = client.get("/health")
    assert r.headers["X-Content-Type-Options"] == "nosniff"
    assert r.headers["X-Frame-Options"] == "DENY"
    assert r.headers["Referrer-Policy"] == "no-referrer"
    assert "geolocation=()" in r.headers["Permissions-Policy"]
    assert "frame-ancestors 'none'" in r.headers["Content-Security-Policy"]


def test_the_strict_csp_does_not_break_the_docs_ui(client):
    """Swagger loads scripts from a CDN; default-src 'none' would blank it."""
    r = client.get("/docs")
    assert r.status_code == 200
    assert "Content-Security-Policy" not in r.headers


def test_hsts_is_off_without_an_https_origin(client):
    """Sent over plain http it would pin a browser to https://localhost."""
    r = client.get("/health")
    assert "Strict-Transport-Security" not in r.headers


def test_hsts_is_on_for_an_https_deployment(monkeypatch):
    from fastapi import FastAPI
    from fastapi.testclient import TestClient

    from app.headers import SecurityHeadersMiddleware

    probe = FastAPI()
    probe.add_middleware(SecurityHeadersMiddleware, hsts=True)

    @probe.get("/ping")
    def ping():
        return {"ok": True}

    with TestClient(probe) as c:
        r = c.get("/ping")
        assert "max-age=31536000" in r.headers["Strict-Transport-Security"]


def test_headers_are_on_error_responses_too(client):
    """A 401 is exactly where a browser most needs telling not to sniff."""
    r = client.get("/devices")
    assert r.status_code == 401
    assert r.headers["X-Content-Type-Options"] == "nosniff"
