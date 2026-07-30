# Future-Proofing Rules — keep today's devices compatible for years

**Goal:** a device sold in 2026 must still pair, talk, and update cleanly alongside devices
you ship in 2031 — and you must be able to push safe updates to the whole installed fleet.
These are concrete, enforceable rules, grounded in your existing design.

> You already have the right bones: the announcement packet carries `fw_version`,
> `hw_revision`, `capabilities`, `supported_transports` (bitmask) and `reserved[10]`. The
> rules below make that headroom actually pay off instead of rotting.

---

## 1. Protocol — the #1 thing to get right before you ship units

Once devices are in customers' homes, you can't change the wire format without bricking
interop. Bake these in **now**:

1. **Versioned header.** Keep the magic bytes AND add a 1-byte `proto_version`. A receiver
   that sees a newer version it doesn't understand must **ignore the packet, not crash**.
2. **Append-only enums.** Never reuse or renumber an existing `device_type` / `function_code`
   value. New features get **new** codes. Old devices ignore codes they don't know.
3. **Graceful-ignore by default.** Unknown `device_type`, `function_code`, or `msg_type` →
   log + drop, return "unsupported", never assert/crash. (Your `processMessage` already has a
   `default:` branch — keep that discipline everywhere.)
4. **TLV payloads, not fixed offsets.** Instead of "byte 0 = level, byte 1 = ms", encode the
   payload as Type-Length-Value triplets. Then you can add a new field later and old parsers
   skip it. Fixed offsets are the thing that ages worst.
5. **Reserved = must-be-zero.** Senders zero `reserved[]`; receivers ignore it. That's your
   space to add fields later without changing the struct size.
6. **Capability negotiation.** A controller must decide what a device can do from its
   advertised `capabilities` bitmask — never from "I assume firmware ≥ X behaves like Y."
7. **Address headroom.** `uint16` UID = 65 k devices per fabric. Fine now; document it as a
   known ceiling so a future "site/fabric id" can extend it.

> Status: landed. The protocol layer is `components/system/protocol/` (v2), and the rules
> above were applied while writing it rather than retrofitted — see `docs/protocol/PROTOCOL-V2.md`
> for the wire format and `docs/architecture/decisions/` for why each choice was made. Point 7
> (address headroom) is the one still open: `uint16` UID is documented as the ceiling, with no
> site/fabric id to extend it.

---

## 2. Firmware & OTA — update the fleet for a decade

- **Semantic versioning** (`MAJOR.MINOR.PATCH`) on every build; embed in `esp_app_desc`.
- **Signed + rollback + staged.** Signed images (Secure Boot V2), auto-rollback on failed
  boot (you have this), and **staged rollout** (canary % first) so a bad update can't brick
  the whole fleet at once.
- **`min_compatible_proto` field.** Each firmware declares the oldest protocol version it
  interoperates with, so the fleet can mix versions safely during a rollout.
- **Never force-obsolete.** A new controller must keep talking to 3-year-old leaf nodes.
  Test this explicitly (see §6).

---

## 3. Config — new firmware must read old saved data

- Store a **`config_schema_version`** in NVS alongside the data.
- On boot, if the stored version is older, run a **migration** to the new layout; if newer
  (downgrade), fall back to safe defaults rather than misreading.
- Keep keys additive; never silently change the meaning of an existing key.

---

## 4. Hardware abstraction — survive new chips and board revisions

- **No hardcoded pins in logic.** Put pin maps in a per-board config header
  (`board_config/<board>.h`) selected by build flag. You already build for esp32 / s3 /
  c3 / c6 — keep all device logic chip-agnostic so a new ESP32 variant (C6 Thread/Zigbee,
  H2, P4) is a config change, not a rewrite.
- **Stable component APIs.** Treat each component's `.h` as a contract: add functions, don't
  break signatures. Version components (a line in the header) so consumers know what they
  depend on.
- **`hw_revision` everywhere.** Already in the announcement packet — use it so firmware can
  adapt to board rev quirks instead of forking firmware per batch.

---

## 5. Transport & interop — leave doors open

- Keep the transport-agnostic design (one packet over ESP-NOW / mesh / Wi-Fi / BLE / LoRa /
  Zigbee). **Reserve `supported_transports` bits** for Thread, UWB and a Matter bridge so
  future devices announce them without a format change.
- Plan a **Matter bridge** as a first-class controller role — it's how you stay compatible
  with whatever ecosystem wins, without re-certifying every device.

---

## 6. Crypto agility — security that ages well

- **Don't hardcode one key or cipher.** Store a `key_version` / `cipher_suite_id` so you can
  rotate keys and migrate algorithms over the product's life.
- **Per-device unique secrets**, provisioned at manufacturing (never a shared default).
- Plan a **key-rotation path** now; retrofitting it onto fielded devices is painful.
  (See `SECURITY-HARDENING.md` for the build/efuse side.)

---

## 7. Process — so future-you (and a team) can extend it

- **One firmware core, many devices** — keep the "device = declare capabilities + handlers"
  pattern; it's your moat against complexity as the lineup grows.
- **Compatibility test in the loop:** keep one "golden old device" on the oldest shipped
  firmware and verify every new release still pairs/controls/updates it. Automate if you can.
- **Deprecation policy:** mark, don't delete. Keep old codes working ≥ 2 major versions.
- **Changelog + git tags per release;** the fleet's field debugging depends on knowing
  exactly what shipped.

---

## Priority order (do before the first production run)

1. Lock the **versioned protocol + TLV payloads + append-only enums** (§1). Hardest to change later.
2. **Signed + staged OTA** and `min_compatible_proto` (§2).
3. **Config schema versioning** (§3) and **per-board pin abstraction** (§4).
4. **Crypto agility + per-device keys** (§6).

Everything else can evolve. These four, once units are in homes, cannot — so they're the
real definition of "future-proofed."
