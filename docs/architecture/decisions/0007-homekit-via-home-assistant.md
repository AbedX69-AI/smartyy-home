# 7. HomeKit through Home Assistant, not native HAP

**Status:** Accepted
**Date:** 2026-07-30

## Context

The roadmap listed "MQTT and HomeKit voice bridges" as one item. MQTT is now
built: the controller publishes every paired device to Home Assistant with
auto-discovery, addressed by UID.

HomeKit is a separate question, and there are two ways to answer it.

**Native HAP on the ESP32.** Espressif ship `esp-homekit-sdk`, which
implements the Home Accessory Protocol on-device. The controller would become
a HomeKit bridge in its own right, and iOS would talk to it directly with no
other software involved.

**Home Assistant's HomeKit Bridge.** HA already has every device, because the
MQTT bridge put them there. Its HomeKit Bridge integration re-exposes whatever
it knows to iOS. Turning it on is a few lines of YAML.

## Decision

Go through Home Assistant. Do not implement native HAP.

## Why

**It is already done.** The devices are in HA the moment MQTT is configured.
HomeKit is then a config change, not a firmware project. The same is true of
Alexa and Google Assistant, which is the more important point: one bridge
covers all three assistants rather than three separate integrations.

**Native HAP is a large amount of unverifiable code.** `esp-homekit-sdk`
brings its own mDNS responder, pairing state machine, TLV encoding and
persistent accessory database. None of it can be compiled or exercised in this
development environment — there is no ESP-IDF toolchain here, and HAP cannot
be exercised on the host at all because the interesting parts are pairing and
mDNS. It would be several thousand lines whose first real test was a phone
failing to pair, with no way to tell which layer was wrong.

**It would compete for the controller's resources.** The controller already
runs LVGL on five displays, ESP-NOW, a WiFi AP, an HTTP server and an MQTT
client on an ESP32-S3. HAP wants its own mDNS responder and TLS session state.
The thing most likely to break is the UI responsiveness that makes the panel
feel like a product.

**Apple certification is a wall anyway.** Shipping a product that says
"Works with Apple HomeKit" requires MFi membership. Without it, native HAP
gets an uncertified accessory that iOS warns about — the same user experience
as the HA bridge, for vastly more work.

## Consequences

- HomeKit users need Home Assistant running somewhere. For a system whose
  cloud backend and MQTT bridge already assume a home server, that is not a
  new dependency.
- Siri control has a hop that native HAP would not: iOS → HA → MQTT →
  controller → ESP-NOW → device. Each hop is on the LAN and the added latency
  is tens of milliseconds, against a device that takes longer than that to
  physically actuate.
- Local control does not depend on any of this. Wall panels and room
  controllers keep working with Home Assistant switched off, which is the
  property the whole architecture is built around.
- If the project ever pursues MFi certification, this decision should be
  revisited — at that point native HAP is the point rather than a shortcut.

## What was actually built

- `docs/integrations/HOME-ASSISTANT.md` — MQTT setup, the topic contract, and
  the route to Siri, Alexa and Google.
- The MQTT bridge itself, rewritten to publish the whole directory rather than
  three hardcoded devices.
