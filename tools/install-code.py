#!/usr/bin/env python3
"""Generate a house install code and the NVS data to flash it.

The install code is what stops anything in radio range being offered to the
user during pairing. It is one secret shared by a controller and every device
it will ever pair, so it has to be generated once and then written to each
unit at provisioning time.

There is deliberately no default code anywhere in the firmware: a shipped
default is public knowledge, and one that looks like protection is worse than
none at all. That makes generating one a step somebody has to take, so this
exists to make it a short step.

    # make a code and the CSV to flash it
    python3 tools/install-code.py --out install.csv

    # turn that into a partition image (nvs_partition_gen.py ships with ESP-IDF)
    python3 $IDF_PATH/components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py \\
        generate install.csv install.bin 0x6000

    # and write it to a unit
    esptool.py write_flash 0x9000 install.bin

Run it once per house, not once per device: every unit in the house needs the
same code, or they will not pair with each other.
"""

import argparse
import pathlib
import re
import secrets
import sys

# These four values have to agree with the firmware exactly, and nothing at
# build time would catch it if they drifted: a wrong namespace produces a
# perfectly valid partition holding a key the firmware never looks at, and the
# only symptom is that pairing quietly refuses every device. It cost one such
# bug already. So they are read out of the headers rather than copied here,
# with the literals kept only as a fallback for running this outside the repo.
_FALLBACK = {
    "min": 8,
    "max": 32,
    "namespace": "smarthome",
    "key": "install_code",
}


def _from_headers() -> dict:
    """Read the constants out of the firmware headers, if they are to hand."""
    root = pathlib.Path(__file__).resolve().parent.parent
    out = dict(_FALLBACK)
    try:
        ic = (root / "components/system/pairing/install_code.h").read_text()
        cs = (root / "components/system/config_store/config_store.h").read_text()
        pr = (root / "components/system/pairing/pairing.h").read_text()
    except OSError:
        return out

    for name, pattern in (
        ("min", r"#define\s+INSTALL_CODE_MIN\s+(\d+)"),
        ("max", r"#define\s+INSTALL_CODE_MAX\s+(\d+)"),
    ):
        m = re.search(pattern, ic)
        if m:
            out[name] = int(m.group(1))

    m = re.search(r'#define\s+CONFIG_NAMESPACE_DEFAULT\s+"([^"]+)"', cs)
    if m:
        out["namespace"] = m.group(1)

    m = re.search(r'#define\s+PAIRING_INSTALL_CODE_KEY\s+"([^"]+)"', pr)
    if m:
        out["key"] = m.group(1)

    return out


_CONST = _from_headers()

INSTALL_CODE_MIN = _CONST["min"]
INSTALL_CODE_MAX = _CONST["max"]
NVS_NAMESPACE = _CONST["namespace"]
NVS_KEY = _CONST["key"]

# No look-alike characters. Someone is going to read this off a label and type
# it into a small touchscreen, and a code that is hard to transcribe gets
# written down somewhere convenient instead.
ALPHABET = "abcdefghijkmnpqrstuvwxyz23456789"


def generate(length: int) -> str:
    """A random code, grouped for legibility."""
    if not INSTALL_CODE_MIN <= length <= INSTALL_CODE_MAX:
        raise ValueError(f"length must be {INSTALL_CODE_MIN}-{INSTALL_CODE_MAX}")

    # secrets, not random: this is a credential, and random's Mersenne Twister
    # is reconstructible from its output.
    raw = "".join(secrets.choice(ALPHABET) for _ in range(length))

    # Hyphenate into groups of four, as long as the separators still leave the
    # result inside the length the firmware accepts.
    grouped = "-".join(raw[i : i + 4] for i in range(0, len(raw), 4))
    return grouped if len(grouped) <= INSTALL_CODE_MAX else raw


def entropy_bits(code: str) -> float:
    """Bits of entropy, counting only the randomly chosen characters."""
    import math

    n = sum(1 for c in code if c != "-")
    return n * math.log2(len(ALPHABET))


def to_csv(code: str) -> str:
    """An nvs_partition_gen.py CSV that stores the code."""
    return f"key,type,encoding,value\n{NVS_NAMESPACE},namespace,,\n{NVS_KEY},data,string,{code}\n"


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Generate a Smartyy Home install code and the NVS CSV to flash it.",
        epilog="Every unit in one house needs the same code.",
    )
    ap.add_argument(
        "--length",
        type=int,
        default=16,
        help=f"random characters before grouping ({INSTALL_CODE_MIN}-{INSTALL_CODE_MAX}, default 16)",
    )
    ap.add_argument(
        "--code",
        help="use this code instead of generating one, e.g. to provision another device for a house that already has one",
    )
    ap.add_argument("--out", help="write the NVS CSV here (default: stdout)")
    args = ap.parse_args()

    if args.code is not None:
        code = args.code
        if not INSTALL_CODE_MIN <= len(code) <= INSTALL_CODE_MAX:
            print(
                f"error: code must be {INSTALL_CODE_MIN}-{INSTALL_CODE_MAX} characters, got {len(code)}",
                file=sys.stderr,
            )
            return 1
    else:
        try:
            code = generate(args.length)
        except ValueError as exc:
            print(f"error: {exc}", file=sys.stderr)
            return 1

    # Entropy is only reportable for a code drawn from our own alphabet.
    # Printing a number for a user-supplied passphrase would be a guess
    # dressed up as a measurement.
    bits = None if args.code is not None else entropy_bits(code)

    csv = to_csv(code)
    if args.out:
        with open(args.out, "w", encoding="utf-8") as fh:
            fh.write(csv)
        # The code goes to stderr, never into the file's own output stream, so
        # that piping this around does not scatter copies of it.
        print(f"install code: {code}", file=sys.stderr)
        if bits is not None:
            print(f"entropy:      ~{bits:.0f} bits", file=sys.stderr)
        print(f"namespace:    {NVS_NAMESPACE} / {NVS_KEY}", file=sys.stderr)
        print(f"wrote:        {args.out}", file=sys.stderr)
        print(
            "\nWrite the code on the enclosure. Losing it means re-provisioning\n"
            "every device in the house, because nothing stores it in the clear.",
            file=sys.stderr,
        )
    else:
        if bits is not None:
            print(f"# install code: {code}   (~{bits:.0f} bits)")
        else:
            print(f"# install code: {code}")
        print(csv, end="")

    return 0


if __name__ == "__main__":
    sys.exit(main())
