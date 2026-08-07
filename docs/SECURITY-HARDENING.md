# Security Hardening — Production / Consumer Checklist

**Target:** ship these devices to consumers (and/or license the design) with no obvious
attack surface. **Scope:** ESP-IDF firmware in this repo + the build/efuse steps that
**cannot** be done in C and must be done on your machine.

> Honest framing: the C code in this repo is clean and well-bounded (audited 2026-06-22 —
> no buffer/overflow bugs found in the hot paths). The security gap for a _shipped_ product
> is not memory bugs — it's **authenticity, confidentiality, and per-device secrets**. Most
> of that lives in `sdkconfig` + one-time efuse burns + signing keys, below.

---

## Done in code

> This section previously claimed the OTA hardening below was already done. It
> was not — `setUpdateURL()` accepted any URL, neither HTTP client attached a
> certificate bundle, and the example shipped an `http://` address. The claim
> was written before the code. It is true now; the entry is left with this note
> because a security document that has been wrong once should say so.

- **OTA refuses non-HTTPS URLs.** `OTAManager::urlIsAllowed()` gates both
  `setUpdateURL()` and the download path. Firmware over an unauthenticated
  channel is permanent, total control of the device, so this fails closed.
  Bench override: build with `-DOTA_ALLOW_INSECURE_HTTP=1`, which logs a
  warning on every use.
- **OTA verifies the server certificate** via `esp_crt_bundle_attach` on both
  the manifest and the download clients. Without it TLS only proves the
  connection is encrypted to whoever answered — no protection against someone
  on the path.
    - Requires `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y` (default-on in IDF).
    - Host the manifest and firmware over **https://** with a real certificate.
- **Wire frames are AES-256-GCM and fail-secure.** Once a network key is set,
  an unauthenticated frame is dropped rather than processed. The single
  exception is an unpaired device's announcement, which carries no secrets and
  confers no authority — without it a factory-fresh device could never join.
- **The doorbell will not open a door for a non-controller.** `RELEASE_DOOR`
  checks `uidIsController(src_uid)`; the release duration is clamped to 10 s
  whatever is requested, and the strike is dropped on shutdown so a reboot
  mid-release cannot leave the coil energised.
- **The doorbell's video stream has no default token.** An unconfigured unit
  refuses to stream rather than serving the front door to whoever finds the
  port. Token comparison is constant-time.

### Cloud backend

- **Device keys are stored as SHA-256, never in the clear.** A dump of the
  `device` table is no longer a working credential for every unit in the field.
  SHA-256 rather than bcrypt deliberately: the key is 192 random bits, so a
  slow KDF buys nothing against brute force and would cost ~100 ms on every
  telemetry POST.
- **The realtime socket is authenticated and owner-scoped.** `/ws/app` requires
  a JWT and closes with 1008 without one; every push is addressed to the user
  who owns the device it concerns. It previously accepted anyone and broadcast
  every household's telemetry to every open socket.
- **Passwords have a length policy.** Minimum 8, maximum 72 — the upper bound
  because bcrypt silently truncates there, so without it two different long
  passwords hash identically and both would log in. There was no minimum at
  all before: `"a"` was a valid account password.
- **Security response headers** on every response, including errors:
  `X-Content-Type-Options`, `X-Frame-Options`, `Referrer-Policy`,
  `Permissions-Policy`, and a strict CSP everywhere except `/docs`. HSTS is
  sent only when `SMARTYY_PUBLIC_ORIGIN` is an `https://` URL, so local
  development is not pinned to `https://localhost`.
- **Firmware upload is bounded and path-safe.** Streamed in chunks with a
  32 MB cap, filenames sanitised, and the resolved path checked to be inside
  the firmware directory rather than trusted to be.
- **Command queues are bounded**, so an unplugged device plus a valid guest
  code is not unbounded memory.

### Admin panel

- **Security headers and a strict CSP**, matching the backend. `script-src`
  gets no `'unsafe-inline'`.
- **CORS fails closed in production.** An unset `ALLOWED_ORIGINS` used to print
  a warning and then allow every origin anyway. A warning in a log nobody reads
  is not a control; it now refuses to start.
- **Request bodies are capped at 64 kB.**
- Login is bcrypt-checked and rate-limited; `JWT_SECRET` is a hard requirement
  in production.

### Known dangerous component

- **`debug_dashboard` has been deleted.** It exposed every registered variable and function
  over HTTP with no authentication at all — on a device driving a relay or a door strike, that is
  remote physical control with no credential.

    It also could not compile. It was Arduino-framework code (`<WiFi.h>`, `<WebServer.h>`,
    `<ArduinoJson.h>`) left over from v1, in a project that is ESP-IDF only, and its CMakeLists
    declared ESP-IDF dependencies it did not use while omitting the Arduino ones that do not exist
    here. Nothing in `devices/` included it, which is the only reason the build stayed green — and
    why COMPONENTS.md listing it as `built` was wrong.

    1414 lines of dead code that would have been a remote-control hole if anyone had ever revived
    it. If bench tuning is wanted again, it needs writing against ESP-IDF, with authentication, as
    a new thing.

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

The **install code** lives in NVS too, under `install_code`. It is the shared secret that gates
pairing, so a flash dump that leaks it lets the reader pair anything into that house. Encrypted
NVS is what stops that.

---

## P2 — Per-device identity & radio security

- **No shared/default secrets.** `setup_wizard` default `smarthome123` must NOT ship on
  units. Provision a **unique** per-device secret (and ESP-NOW LMK) at manufacturing time,
  stored in encrypted NVS.
- **Encrypt ESP-NOW traffic.** ESP-NOW supports per-peer encryption (PMK + per-peer LMK).
  Turn it on so neighbours can't sniff/spoof device commands. (You already pass `lmk` in
  `esp_now_manager` peer setup — make sure encryption is actually enabled, not left null.)
- **Anti-replay failed open when its table was full.** Fixed.

    Every frame carries a per-sender counter that only goes up, and a receiver refuses anything at
    or below the highest it has seen — that is what stops a captured "unlock" being sent again.
    The table held 32 senders. The registry allows 256 devices.

    Past 32, the old code admitted the frame and recorded nothing. That is worse than one lapse:
    with no slot, _every_ frame that sender ever sent afterwards also skipped the check. A house
    with more than 32 devices had extras with no replay protection at all, permanently and
    silently. It now evicts the least recently heard sender instead, and the table is sized to 64
    so eviction should never fire in a real installation.

    This logic is now `ReplayWindow` in its own file with 17 tests. It had none before, because it
    lived inside `SecureChannel`, which needs mbedTLS and NVS and is stubbed out in every host
    suite — so its real code had never run on any machine. That is how the fail-open survived.

- **Replay protection now survives a reboot.** Fixed, with a bounded window.

    The per-sender high-water marks used to live only in RAM, so a power cut wiped them and the
    first frame from each sender was admitted whatever its counter — capture an unlock, cut the
    power, replay. They are written to NVS now and restored at boot.

    Writing on every frame would be exact and would destroy the flash. Writing rarely leaves a
    window. There is no third option, so the window is explicit and named:
    `ReplayWindow::PERSIST_INTERVAL_US`, five minutes by default. **After an unclean power loss,
    frames received in the last five minutes can each be replayed once.** Shorten the interval to
    shrink that, at a linear cost in flash life.

    A _deliberate_ reboot loses nothing: `DeviceRuntime` calls `SecureChannel::flush()` before both
    REBOOT and FACTORY\_RESET, so the window applies to power cuts and crashes, not to restarts the
    device chose. Call `flush()` from any other shutdown path you add — OTA, deep sleep.

    The obvious trick from the send side does not transfer. A sender reserves a block of counters
    ahead of itself so it can never reuse one; a receiver cannot write down `last_seen + block` and
    refuse anything below it, because that rejects the sender's next genuine frames until its
    counter climbs past the mark — at one heartbeat every few seconds, the better part of an hour
    of silence.

    Writes are skipped entirely when nothing changed, so a quiet network costs nothing and a flood
    of replays — which change nothing — cannot be used to wear the flash out.

    Serialisation and the write-timing decision live in `ReplayWindow` with 33 host tests, so the
    only unverifiable part is the NVS read and write themselves, which mirror the counter-floor
    code beside them.

- **The plaintext-announcement exemption is now narrowed to unpaired devices.** Fixed.

    When a network key is provisioned, every frame is sealed with AES-256-GCM and unauthenticated
    frames are dropped — with one deliberate exception, so that a factory-fresh device with no key
    can still announce itself and join. That exception used to cover _every_ announcement.

    It should not have. An announcement carrying an already-assigned UID reaches
    `DeviceDirectory::applyAnnouncement()`, which overwrites that device's `supported_transports`,
    `fw_version` and `hw_revision` — and persists them. So an attacker with no key and no install
    code, standing in radio range, could send one plaintext frame claiming a paired light's UID
    with a transport mask of zero. The controller would then believe that light was unreachable on
    every radio it owns, and the write survived a reboot. A silent, persistent denial of service
    against an otherwise fully encrypted network.

    The rationale recorded for the exemption was that an announcement "carries no secrets and
    confers no authority". The first half was true. The second was not.

    The exemption now applies only when the announcement's UID is unassigned — which is exactly
    the bootstrap case it existed for. A device that already holds a UID also already holds the
    key, so it has no reason to speak in the clear.

- **Authenticate pairing.** Done, with a known limit.

    A device now proves it knows the house **install code** before it can become a pairing
    candidate at all. The proof is four bytes of HMAC-SHA256 over the announcement's nonce,
    device type, firmware version and hardware revision, keyed by the code; the code itself never
    goes on the air. A controller with a code set drops any announcement whose proof does not
    verify — it never reaches the queue, so the user is never asked about it.

    This does **not** replace the accept button, it decides what is allowed to reach it. Both
    checks are in the path.

    Generate and provision a code with:

    ```bash
    python3 tools/install-code.py --out install.csv
    python3 $IDF_PATH/components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py \
        generate install.csv install.bin 0x6000
    esptool.py write_flash 0x9000 install.bin
    ```

    Every unit in one house needs the same code. There is deliberately **no default** — a shipped
    default is public knowledge, and one that looks like protection is worse than none. A
    controller with no code configured logs a warning at boot and pairs exactly as it did before.

    **What it still does not stop: replay.** An attacker who captures a genuine announcement holds
    a valid `(nonce, proof)` pair and can retransmit it. De-duplication by nonce means this does
    not create a second candidate, but if the real device is then powered off or carried away,
    the attacker can answer the `PAIR_DEVICE` broadcast in its place and take the UID.

    Closing that needs freshness the _controller_ chooses — a challenge out, a response back.
    `PAIR_DEVICE` already uses 8 of the 10 available parameter bytes, so there is no room for one
    without changing the wire format and reflashing every device. That is a deliberate deferral.
    The bar it raises in the meantime: an attacker must already have been in radio range while a
    genuine device of _this house_ was pairing, rather than merely being in range at all.

    **On the four-byte tag.** It rides in `AnnouncementPacket::reserved`, which is what keeps
    already-flashed devices working; a wider tag changes the frame length and `protoInspect()`
    would reject every older announcement as malformed. Thirty-two bits is short, and would be
    indefensible if a forgery were worth much alone — it is not. A forged tag only gets a
    candidate into a queue that holds a handful of entries, expires in two minutes, and still
    needs a person to press accept.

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
