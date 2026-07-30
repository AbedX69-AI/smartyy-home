# Security Hardening — Production / Consumer Checklist

**Target:** ship these devices to consumers (and/or license the design) with no obvious
attack surface. **Scope:** ESP-IDF firmware in this repo + the build/efuse steps that
**cannot** be done in C and must be done on your machine.

> Honest framing: the C code in this repo is clean and well-bounded (audited 2026-06-22 —
> no buffer/overflow bugs found in the hot paths). The security gap for a _shipped_ product
> is not memory bugs — it's **authenticity, confidentiality, and per-device secrets**. Most
> of that lives in `sdkconfig` + one-time efuse burns + signing keys, below.

---

## Done in code (this commit, local only)

- **OTA refuses non-HTTPS URLs** and **verifies the server certificate** via the mbedTLS
  cert bundle (`ota_manager.cpp`). Cleartext HTTP firmware download is the classic
  MITM firmware-injection hole; it's now blocked. Dev override: build with
  `-DOTA_ALLOW_INSECURE`.
    - Requires `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y` (default-on in IDF). Confirm with `idf.py menuconfig`.
    - Host your manifest/firmware over **https://** with a real cert.

---

## P0 — Authenticity (do before shipping a single unit)

### Signed application / Secure Boot V2

TLS proves you talked to the right _server_; it does NOT prove the _binary_ is yours. A
spoofed-but-valid image would still be accepted. Fix = signed images.

```bash
# 1. Generate a signing key ONCE, keep it OFFLINE and backed up. Losing it = no more updates.
espsecure.py generate_signing_key --version 2 smartyy_secure_boot_signing_key.pem

# 2. In: idf.py menuconfig  → Security features
#    [*] Enable hardware Secure Boot in bootloader   (Secure Boot V2)
#    [*] Sign binaries during build
#        (point it at the .pem above)
#    → also enables signature checks on OTA images (CONFIG_SECURE_SIGNED_ON_UPDATE)
```

After this, `esp_ota_end()` / the bootloader reject any image not signed by your key.
⚠️ Secure Boot burns efuses and is **irreversible** — test on a sacrificial board first.

---

## P1 — Confidentiality at rest

### Flash encryption

Without it, anyone with the device can dump your firmware (and any stored Wi-Fi creds /
keys) over the wire in minutes.

```
idf.py menuconfig → Security features → [*] Enable flash encryption on boot
# Use RELEASE mode for production (not DEVELOPMENT). Also irreversible — test first.
```

### NVS encryption

Your `config_store` / provisioning saves Wi-Fi credentials and pairing data to NVS.
Enable encrypted NVS so a flash dump doesn't leak them.

```
CONFIG_NVS_ENCRYPTION=y   (works together with flash encryption)
```

---

## P2 — Per-device identity & radio security

- **No shared/default secrets.** `setup_wizard` default `smarthome123` must NOT ship on
  units. Provision a **unique** per-device secret (and ESP-NOW LMK) at manufacturing time,
  stored in encrypted NVS.
- **Encrypt ESP-NOW traffic.** ESP-NOW supports per-peer encryption (PMK + per-peer LMK).
  Turn it on so neighbours can't sniff/spoof device commands. (You already pass `lmk` in
  `esp_now_manager` peer setup — make sure encryption is actually enabled, not left null.)
- **Authenticate pairing.** Partly done: `pairing` (v2) will not pair a device without an
  explicit accept from the controller, and the PAIR button on the main controller is what
  supplies it — so a device announcing itself is not enough. Still missing is a _proof_: the
  nonce identifies a candidate but does not authenticate it, so anything in radio range during
  the window can be accepted by mistake. Add a shared install code before shipping.

---

## P3 — Lock down the device

- **Disable JTAG / set secure download mode** efuses for production units.
- **Brownout detector + Task Watchdog** enabled (`CONFIG_ESP_BROWNOUT_DET`,
  `CONFIG_ESP_TASK_WDT_INIT`) so a power dip or hung task reboots cleanly.
- **Strip debug logs** in release (`CONFIG_LOG_DEFAULT_LEVEL_WARN` or lower) — they can leak
  internal state and slow boot.
- **HTTP server** (`wifi_http_server`) on the device: require auth, bind to local net only,
  and disable in shipped firmware if it's only a dev dashboard.

---

## Turn the compiler into an auditor (cheap, do now)

Add to each device app's build flags:

```
-Wall -Wextra -Wconversion -Wsign-conversion -Wshadow
```

`-Wconversion` will flag silent narrowing (`uint8_t = biggerValue`) across the whole tree
faster than any manual review. Then run a static analyzer locally:

```
cppcheck --enable=all --inconclusive --std=c++17 firmware/
```

---

## Quick status table

| Area                       | Code-side          | Config/efuse-side (your machine) |
| -------------------------- | ------------------ | -------------------------------- |
| OTA transport (TLS + cert) | ✅ done            | enable cert bundle (default on)  |
| Signed firmware images     | n/a (build)        | ⬜ Secure Boot V2 + signing key  |
| Flash / NVS encryption     | n/a (build)        | ⬜ enable, RELEASE mode          |
| Per-device secrets         | ⬜ provision flow  | ⬜ burn at manufacturing         |
| ESP-NOW encryption         | ⬜ verify LMK used | —                                |
| Watchdog / brownout        | —                  | ⬜ confirm enabled               |
| Default creds removed      | ⬜ setup_wizard    | —                                |

⬜ = still to do. None of the ⬜ build/efuse items can be done from here (no toolchain, no
keys, no hardware) — they're yours to run, but the steps above are exact.
