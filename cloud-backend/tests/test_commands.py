"""The relay command vocabulary, and that it matches the firmware.

Both command endpoints used to take ``cmd: str`` and queue whatever arrived.
Nothing checked it. That was safe only because the controller's
``relayCommand()`` implements nine verbs and silently ignores everything else —
protection that lived in a switch statement in another language, and would have
vanished the moment somebody added a case to it.

The last test here reads that switch statement and compares it to the Python
list, so the two cannot drift apart without something failing.
"""

import re
from pathlib import Path

import pytest

from app.commands import RELAY_COMMANDS, is_relayable


def test_the_everyday_verbs_are_relayable():
    for cmd in ("ON", "OFF", "TOGGLE", "SET_BRIGHTNESS", "OPEN", "CLOSE", "STOP"):
        assert is_relayable(cmd), cmd


def test_lock_verbs_are_relayable():
    # A grant that includes a lock is meant to be usable; the owner chose to
    # put the lock in it.
    assert is_relayable("LOCK")
    assert is_relayable("UNLOCK")


@pytest.mark.parametrize(
    "cmd",
    ["FACTORY_RESET", "REBOOT", "SET_NAME", "OTA_CHECK", "PAIR_DEVICE", "IDENTIFY"],
)
def test_administrative_commands_are_not_relayable(cmd):
    """The universal FnCommon codes apply to every device type and every one of
    them is administrative. None should be reachable through a path a guest can
    also use."""
    assert not is_relayable(cmd)


@pytest.mark.parametrize("cmd", ["", "on", "Off", "DROP TABLE devices", "ON ", " ON"])
def test_junk_is_not_relayable(cmd):
    """Case matters: the firmware compares with strcmp, so "on" would be
    accepted here and ignored there — the silent failure this exists to stop."""
    assert not is_relayable(cmd)


def test_an_owner_cannot_queue_an_unknown_command(client, auth, claimed_device):
    r = client.post(
        f"/devices/{claimed_device['uid']}/command",
        json={"cmd": "FACTORY_RESET", "params": {}},
        headers=auth,
    )
    assert r.status_code == 400
    assert "relayable" in r.json()["detail"]


def test_an_owner_can_still_queue_a_real_command(client, auth, claimed_device):
    r = client.post(
        f"/devices/{claimed_device['uid']}/command",
        json={"cmd": "ON", "params": {}},
        headers=auth,
    )
    assert r.status_code == 200
    assert r.json()["queued"] is True


def test_a_guest_cannot_queue_an_unknown_command(client, auth, claimed_device):
    """The point of the whole module. A grant limits which devices; until now it
    did not limit what could be sent to them."""
    grant = client.post(
        "/guests",
        json={"label": "dog sitter", "device_uids": [claimed_device["uid"]], "hours": 4},
        headers=auth,
    )
    assert grant.status_code == 201
    code = grant.json()["code"]

    r = client.post(
        f"/guests/{code}/command",
        json={"uid": claimed_device["uid"], "cmd": "FACTORY_RESET", "params": {}},
    )
    assert r.status_code == 400

    # And a real one still works, so the grant is not broken by the check.
    ok = client.post(
        f"/guests/{code}/command", json={"uid": claimed_device["uid"], "cmd": "OFF", "params": {}}
    )
    assert ok.status_code == 200


def test_the_python_list_matches_the_firmware_switch():
    """Read relayCommand() and compare.

    A verb added to the firmware but not here means the cloud refuses something
    the house could have done — annoying, and the safe direction. A verb here
    but not in the firmware means the cloud accepts something that will be
    queued, relayed and silently dropped, which is the failure this module was
    written to remove. Either way the two should not drift quietly.
    """
    main = Path(__file__).resolve().parents[2] / "devices" / "controller" / "main" / "main.cpp"
    if not main.is_file():
        pytest.skip("firmware source not available")

    source = main.read_text()
    start = source.index("bool relayCommand(")
    # The function ends at the next top-level closing brace at column zero.
    end = source.index("\n}\n", start)
    body = source[start:end]

    in_firmware = set(re.findall(r'strcmp\(command\.cmd,\s*"([A-Z_]+)"\)', body))
    assert in_firmware, "no command comparisons found; the parser needs updating"
    assert in_firmware == set(RELAY_COMMANDS), (
        f"firmware has {sorted(in_firmware - set(RELAY_COMMANDS))} that the cloud rejects; "
        f"cloud has {sorted(set(RELAY_COMMANDS) - in_firmware)} the firmware ignores"
    )
