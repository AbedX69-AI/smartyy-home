"""Auth routes: register, login, me, token validation."""


def test_register_returns_token(client):
    r = client.post("/auth/register", json={"email": "new@test.com", "password": "secret123"})
    assert r.status_code == 201
    body = r.json()
    assert body["access_token"]
    assert body["token_type"] == "bearer"


def test_register_duplicate_email_409(client):
    payload = {"email": "dup@test.com", "password": "secret123"}
    assert client.post("/auth/register", json=payload).status_code == 201
    assert client.post("/auth/register", json=payload).status_code == 409


def test_register_invalid_email_422(client):
    r = client.post("/auth/register", json={"email": "not-an-email", "password": "x"})
    assert r.status_code == 422


def test_login_ok(client):
    client.post("/auth/register", json={"email": "l@test.com", "password": "secret123"})
    r = client.post("/auth/login", data={"username": "l@test.com", "password": "secret123"})
    assert r.status_code == 200
    assert r.json()["access_token"]


def test_login_wrong_password_401(client):
    client.post("/auth/register", json={"email": "wp@test.com", "password": "secret123"})
    r = client.post("/auth/login", data={"username": "wp@test.com", "password": "WRONG"})
    assert r.status_code == 401


def test_login_unknown_user_401(client):
    r = client.post("/auth/login", data={"username": "ghost@test.com", "password": "x"})
    assert r.status_code == 401


def test_me_requires_token(client):
    assert client.get("/auth/me").status_code == 401


def test_me_with_token(client, auth):
    r = client.get("/auth/me", headers=auth)
    assert r.status_code == 200
    assert r.json()["email"] == "user@test.com"


def test_me_with_garbage_token_401(client):
    r = client.get("/auth/me", headers={"Authorization": "Bearer garbage.token.here"})
    assert r.status_code == 401
