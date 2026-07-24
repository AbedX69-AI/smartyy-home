"""Push registration route."""


def test_register_requires_auth(client):
    r = client.post("/push/register", json={"expo_token": "ExponentPushToken[x]"})
    assert r.status_code == 401


def test_register_stores_token(client, auth):
    r = client.post("/push/register",
                    json={"expo_token": "ExponentPushToken[abc]", "platform": "ios"},
                    headers=auth)
    assert r.status_code == 200
    assert r.json()["ok"] is True


def test_register_is_idempotent(client, auth):
    payload = {"expo_token": "ExponentPushToken[dup]", "platform": "android"}
    assert client.post("/push/register", json=payload, headers=auth).status_code == 200
    # same token again — should update, not error
    assert client.post("/push/register", json=payload, headers=auth).status_code == 200
