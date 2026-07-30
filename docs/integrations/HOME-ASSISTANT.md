# Home Assistant over MQTT

The main controller bridges the whole fleet to Home Assistant. Every paired
device appears on its own, addressed by UID — nothing is hardcoded, so a
device paired after setup shows up without touching config.

## Setting it up

1. Run an MQTT broker. The Mosquitto add-on inside Home Assistant is the
   easiest; a standalone Mosquitto works the same.
2. Add the MQTT integration in Home Assistant and point it at that broker.
3. Tell the controller where the broker is. These live in NVS via
   `ConfigStore`, so they survive a reflash:

    | Key         | Default               |
    | ----------- | --------------------- |
    | `mqtt_host` | `homeassistant.local` |
    | `mqtt_port` | `1883`                |
    | `mqtt_user` | _(empty)_             |
    | `mqtt_pass` | _(empty)_             |

4. Reboot the controller. Devices appear in Home Assistant within seconds.

## Topics

| Topic                                            | Direction | Retained |
| ------------------------------------------------ | --------- | -------- |
| `homeassistant/<component>/smartyy_<uid>/config` | → HA      | yes      |
| `smartyy/<uid>/state`                            | → HA      | yes      |
| `smartyy/<uid>/available`                        | → HA      | yes      |
| `smartyy/<uid>/set`                              | ← HA      | no       |

`<uid>` is the device's protocol UID as four uppercase hex digits, so
`smartyy/0101/set` addresses device `0x0101`. The controller subscribes to
`smartyy/+/set` once rather than one topic per device: that covers devices
paired later and cannot drift out of step with the directory.

State is one retained JSON document per device rather than a topic per field.
Home Assistant reads it with `value_template`, and a device that has not
reported since the broker restarted still shows its last known state.

## What maps to what

| Device type        | HA component | Notes                            |
| ------------------ | ------------ | -------------------------------- |
| `LIGHT`            | `light`      | JSON schema, brightness 0–100    |
| `SWITCH`, `OUTLET` | `switch`     |                                  |
| `FAN`              | `fan`        | on/off; speed not bridged yet    |
| `LOCK`             | `lock`       | explicit LOCK / UNLOCK only      |
| `GARAGE_DOOR`      | `cover`      | `device_class: garage`, position |
| `BLINDS`           | `cover`      | `device_class: shade`, position  |
| `SENSOR`           | `sensor`     | one entity per metric            |

Types with no sensible MQTT meaning — cameras, speakers, controllers — are
not published. That is a decision, not a gap.

**Brightness is 0–100.** The discovery config sets `brightness_scale: 100`
because that is what protocol v2 puts on the wire. An earlier version
advertised the MQTT default of 255, so Home Assistant sent values up to 255
and the bridge clamped anything over 100 — the slider appeared to do nothing
above roughly 39%.

## Lifecycle

- **Paired** → discovery published immediately; the entity appears.
- **Renamed** → discovery republished with the new name.
- **Online / offline** → `available` topic updated, so HA greys it out rather
  than showing stale state as current.
- **Unpaired** → the retained config is cleared with an empty payload, which
  is how MQTT discovery says "this entity is gone". Without it the entity
  would linger in HA forever as unavailable.
- **Broker restart** → the controller republishes everything on reconnect.

## Voice assistants

Home Assistant is the bridge to all three. Once devices are in HA:

- **Alexa** — Nabu Casa, or the manual Alexa Smart Home skill.
- **Google Assistant** — Nabu Casa, or a manual Actions project.
- **Siri / HomeKit** — HA's HomeKit Bridge integration. See
  [`docs/architecture/decisions/0007-homekit-via-home-assistant.md`](../architecture/decisions/0007-homekit-via-home-assistant.md)
  for why that rather than native HAP on the ESP32.

No firmware work is needed for any of them — they consume what is already on
MQTT.

## Checking it works

```bash
mosquitto_sub -h <broker> -t 'smartyy/#' -v          # state + availability
mosquitto_sub -h <broker> -t 'homeassistant/#' -v    # discovery configs
mosquitto_pub -h <broker> -t 'smartyy/0101/set' \
              -m '{"state":"ON","brightness":40}'    # drive a light
```
