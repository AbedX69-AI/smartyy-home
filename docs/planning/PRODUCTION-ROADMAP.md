# Production Roadmap & Priorities — Smart Home ESP32 Ecosystem

**Author of project:** AbedX69 · **Map written:** 2026-06-22
**Goal stated:** assembled finished products, sold globally/online, mains Smart Socket/Switch included.
**Scope of this doc:** broad, honest, ranked gap analysis from "works on my bench" → "legally sellable product." No sugarcoating.

> Reality check up front: your **firmware and hardware work is genuinely strong** — 15+ tested drivers, 7 device apps, dual-transport networking, provisioning, OTA, scene engine. The gap to _selling assembled mains-powered devices globally_ is **not mostly code**. It's certification, safety, manufacturing, and liability. Code is maybe 30% of what's left; the other 70% is real-world process. That's the honest split.

---

## 0. What you already have (credit where due)

| Area             | State   | Notes                                                                                                                                                                                                                                 |
| ---------------- | ------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Hardware drivers | Strong  | `components/hardware/*` — displays (SSD1306, GC9A01, ST7789, ILI9341, e-paper), touch (XPT2046/TTP223), encoder, button, buzzer, vibration, relay, PWM dimmer, MOSFET driver, MAX98357 audio, PCA9548A mux. Bench-tested per dev-log. |
| System services  | Strong  | `components/system/*` — provisioning portal, config store, device registry, room registry, scene engine, scheduler, sleep manager, event logger, auto-pair, setup wizard, message protocol.                                           |
| Wireless         | Broad   | `components/wireless/*` — esp_now, esp_mesh + hybrid_transport, wifi (+http client/server), ble, lora, zigbee, ota.                                                                                                                   |
| Device apps      | Present | `devices/*` — controller (1239-line main + web API), room-controller, sensor-node, smart-light, smart-socket, garage-door. (intercom is empty.)                                                                                       |
| Docs/process     | Strong  | dev-log, issues report (critical/high all fixed), checklist, redesign plan.                                                                                                                                                           |

This is well past "concept." The problems below are about _finishing, hardening, and legalizing_, not starting.

---

## P0 — Do these first (blocking / cheap / high-risk-if-ignored)

### P0.1 — Fix the git repo before you lose work ⚠️

Your repo is mid-reorg and **stuck**:

- A stale **`.git/index.lock`** (0 bytes) is blocking all git writes.
- **50 files** are still tracked under the OLD `firmware/components/...` layout.
- The REAL current code (`components/`, `devices/`, `_archive/`, etc.) is **untracked** on disk.
- ~59 `.DS_Store` files and large media (mp4, phone-footage, screen-recordings) are polluting the tree.

**Safe fix (run on your Mac, in the project folder):**

```bash
# 0. BACK UP FIRST (belt + suspenders)
cd "/Users/abednashef/Claude/Projects/smartyy home/embedded-project"
zip -rq smart-home-backup-$(date +%Y%m%d).zip smart-home-ecosystem
cd smart-home-ecosystem

# 1. clear the stuck lock (safe: no git process is running)
rm -f .git/index.lock

# 2. work on a branch so main is never at risk
git checkout -b restructure-2026

# 3. add a .gitignore so junk/media stop getting tracked (see P0.2)
#    ...create the file, then:

# 4. review, then commit the new layout as the new truth
git add -A
git status            # confirm: old firmware/components deleted, new components/ added
git commit -m "Restructure to root components/ + devices/ layout; ignore media & OS junk"
```

Your old code is **not** lost — it stays in history. This just makes the new layout the tracked truth.

### P0.2 — Add a `.gitignore` (your repo is 39 MB, mostly media)

Media and build artifacts do not belong in git. Suggested:

```
# OS / editor
.DS_Store
.vscode/
# ESP-IDF build output
**/build/
sdkconfig
sdkconfig.old
managed_components/
# media — keep these in cloud storage or Git LFS, not the repo
*.mp4
*.mov
phone-footage/
screen-recordings/
edited-videos/
*.zip
```

If you want videos versioned, use **Git LFS** rather than raw blobs.

### P0.3 — Decide the canonical source of truth

You have THREE overlapping copies: the live tree, `_archive/` (ecosystem_v1, complete_project_v2), and `updated stuff/` (zips). Pick ONE as canonical (the live tree), then:

- Merge anything newer from `updated stuff/` into it (see P1.1).
- Move `_archive/` OUT of the repo (zip it, store separately). Keeping two old full copies in-tree invites editing the wrong file.

---

## P1 — Finish the firmware (the part I can actually help with)

### P1.1 — Integrate the "updated stuff" display drivers

The zips are **newer than in-tree** (verified: `gc9a01.cpp/.h` differ). Affected: e-paper, gc9a01, ili9341, st7789, ssd1357, plus `mesh_2` (already identical/merged). `debug_dashboard` was also on this list and has since been deleted — it was Arduino-framework code that could not compile under ESP-IDF, and it served an unauthenticated read/write/call interface. Do not reintegrate it; see [`../SECURITY-HARDENING.md`](../SECURITY-HARDENING.md).

- For each: diff zip vs in-tree, confirm the zip is the newer/fixed one, replace, rebuild, re-test on hardware.
- ⚠️ `ssd1357` was **canceled** per your dev-log — don't reintegrate it unless you've changed your mind.
- I can do the diffs and produce clean merged files for you to flash.

### P1.2 — Implement the protocol redesign (it's documented, not built)

`REDESIGN-PLAN.md` specs a **16-byte** `MessagePacket`; the code is still the **32-byte** version (`static_assert(sizeof==32)`). So the redesign hasn't landed. Decide:

- **Ship 32-byte as-is** (it works) and treat the redesign as v2, OR
- **Cut over to 16-byte now** — smaller airtime, but it touches `message_protocol`, every device's parse/build, ACK matching, and announcement packets. This is a coordinated change across the whole fleet; do it before you have units in the field, not after.
- I can implement the 16-byte protocol + migrate all call sites, with a version byte so old/new can coexist during rollout.

### P1.3 — Production-hardening audit (toward "sellable", not "demo")

Things assembled products need that bench code often skips. Status is "needs verification" since I can't compile here:

- **Provisioning without hardcoded secrets** — you have `provision_portal`/`setup_wizard`; confirm no Wi-Fi creds or keys are compiled in, and that factory-reset wipes them.
- **OTA security** — signed images + rollback. You have `ota_manager`; verify signature verification + anti-rollback are ON, not just OTA-capable.
- **Secure transport** — ESP-NOW/mesh payloads should be encrypted + replay-protected (seq_id helps; add a MAC/nonce). Otherwise neighbors can spoof your devices.
- **Watchdog + brownout** — task watchdog enabled, brownout detector configured, safe reboot on hang.
- **Fail-safe defaults for the mains Socket/Switch** — relay defaults OFF on boot/reset; defined behavior on Wi-Fi/mesh loss; debounced local control that works fully offline. (Safety-critical.)
- **NVS wear + corruption handling** — config writes rate-limited, survives power loss mid-write.
- **Unique identity & pairing trust** — how a device proves it's yours and not an attacker's during auto-pair.
- I can review each subsystem against this checklist and write the missing pieces.

### P1.4 — Finish/decide the empty pieces

`devices/intercom` is empty; `lora`/`zigbee`/`ble` are present but unclear if wired into the device apps. Decide what's in v1 vs later, and cut the rest from the build so you're not certifying radios you don't ship.

---

## P2 — The real gate: certification, safety, manufacturing (you, not me)

This is why "great firmware" ≠ "sellable product." For **assembled, mains-powered, globally-sold** devices:

- **Radio certification (mandatory):** every device with Wi-Fi/BLE needs **FCC** (US) and **CE/UKCA + RED** (EU/UK) before sale. Using a **pre-certified ESP32 module** (e.g., ESP32-WROOM/WROVER) carries the _module's_ radio cert and dramatically cuts cost — but the _finished product_ still needs its own testing (unintentional-radiator/EMC). Budget thousands per region.
- **Electrical safety (mandatory for the mains Socket/Switch):** **UL/ETL** (US), **CE LVD** (EU). This is the expensive, slow, non-negotiable one. An uncertified mains device is illegal to sell in most markets and a fire/shock liability. Realistically: certified enclosure, certified relay/PSU, proper creepage/clearance on the PCB, fusing, and lab testing.
- **Manufacturing:** hand-soldered prototypes don't scale. You need real **PCBs** (not dev boards + jumpers), a contract assembler, and **injection-molded or certified enclosures** — your 3D-printed cases won't pass safety for mains.
- **Liability & business:** product liability insurance, a legal entity, warranty/returns policy, RoHS/REACH (EU), WEEE (e-waste), and battery shipping rules (UN38.3) for any LiPo devices.
- **Marketplace gates:** Amazon and most retailers will demand the cert documents above before listing electronics — so "global/online" doesn't bypass certification.

**Honest implication:** the mains Socket/Switch is your slowest, most expensive, highest-liability product. Strong case for shipping the **low-voltage/battery devices first** (sensor-node, room-controller, smart-light at low voltage, garage-door logic) and treating the mains socket as a later, separately-certified SKU — even though you chose to keep it in v1.

---

## P3 — Go-to-market (parallel track, once P1 is moving)

- A real storefront/pre-order page (the website work already done can become this).
- Pricing & unit economics from your BOM → landed cost → margin (don't price below true cost incl. certification amortization).
- Product listings, photos (you have footage), spec sheets, manuals.
- Consider **crowdfunding** to fund certification before mass production — validates demand and de-risks the cash outlay.

---

## Recommended sequence

1. **P0.1–P0.3** — rescue git, add .gitignore, pick canonical source. _(You, ~1 evening. Do this now.)_
2. **P1.1** — merge updated display drivers. _(Me + your flashing/testing.)_
3. **P1.3** — production-hardening audit + fixes. _(Me, subsystem by subsystem.)_
4. **P1.2** — protocol redesign decision + implementation. _(Me, if you choose to cut over.)_
5. **P2** — start certification scoping in parallel (it has long lead times — begin early).
6. **P3** — storefront + pricing once you have a cert path and a firm v1 device list.

---

## What I can start on immediately (just say which)

- [ ] Diff + merge the updated display drivers into clean files.
- [ ] Subsystem-by-subsystem production-hardening review (start with OTA + provisioning + mains fail-safe).
- [ ] Implement the 16-byte protocol with a version byte for safe rollout.
- [ ] Draft the `.gitignore` + a clean repo-structure proposal.
- [ ] Build the storefront / pricing model from your BOM.

I can't: compile ESP-IDF here, flash hardware, or obtain certifications — those are on your machine and in the real world.
