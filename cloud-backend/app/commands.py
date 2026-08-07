"""The command vocabulary the relay can actually carry out.

WHY THIS EXISTS
---------------
``POST /devices/{uid}/command`` and ``POST /guests/{code}/command`` both took
``cmd: str`` and queued whatever arrived. Nothing checked it against anything.

That was safe by accident rather than by design. The controller's
``relayCommand()`` implements exactly the nine verbs below and silently ignores
anything else, so a queued ``FACTORY_RESET`` reached the house and did nothing.
The protection was a gap in a switch statement in a different language in a
different repository directory — and it would have disappeared the moment
somebody added another case to it.

Two things follow from validating here instead:

* A guest grant means "use these devices", not "send these devices arbitrary
  strings". The device allowlist was the only limit; now the verb is limited
  too, and adding an administrative command to the firmware cannot silently
  hand it to every guest who has ever been given a code.
* An unknown command fails at the API with a 400 instead of being accepted,
  queued, relayed, and dropped in silence. A caller with a typo currently gets
  ``{"queued": true}`` and no effect, which is the worst of both.

KEEPING IT IN STEP WITH THE FIRMWARE
------------------------------------
This list mirrors ``relayCommand()`` in ``devices/controller/main/main.cpp``.
If a verb is added there it must be added here or the cloud will refuse it;
that is the safe direction to drift in, and ``tests/test_commands.py`` pins the
list so the two cannot part company unnoticed.
"""

# Verbs the controller relays to a device. Per-type: the controller checks the
# device type before acting, so SET_BRIGHTNESS aimed at a lock is dropped there.
RELAY_COMMANDS: frozenset[str] = frozenset(
    {
        # Anything switchable
        "ON",
        "OFF",
        "TOGGLE",
        # Lights
        "SET_BRIGHTNESS",
        "SET_RGB",
        # Garage doors and blinds
        "OPEN",
        "CLOSE",
        "STOP",
        # Blinds
        "SET_POSITION",
        # Locks
        "LOCK",
        "UNLOCK",
        # Fans
        "SET_SPEED",
    }
)

# Deliberately absent, and why: the universal FnCommon codes — FACTORY_RESET,
# REBOOT, SET_NAME, OTA_CHECK, PAIR_DEVICE and friends. They apply to every
# device type and every one of them is administrative. Nothing should be able
# to reach them through a relay that a guest can also use; an owner standing in
# the house has the panel for that.
#
# Also absent, for a different reason: SET_COLOR_TEMP. The protocol has the
# function code and the phone app offers it, but the only light firmware in this
# repo answers NOT_SUPPORTED — it drives a single channel and has no colour
# temperature to set. Relaying it would mean inventing a byte encoding with
# nothing on the other end to read it, and a wire format with no consumer is a
# guess that later has to be honoured. It goes in when a light that supports it
# does.


def is_relayable(cmd: str) -> bool:
    """True if the relay knows what to do with @p cmd.

    Case-sensitive on purpose: the firmware compares with ``strcmp``, so "on"
    would be accepted here and then ignored there — exactly the silent failure
    this module exists to remove.
    """
    return cmd in RELAY_COMMANDS
