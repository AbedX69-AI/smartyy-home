# Documentation index

Start with the root [`README.md`](../README.md) for what the project is and how
to run it. This directory holds the detail.

## Architecture and protocol

| Document                                                               | Read it when                                                |
| ---------------------------------------------------------------------- | ----------------------------------------------------------- |
| [`protocol/PROTOCOL-V2.md`](protocol/PROTOCOL-V2.md)                   | Changing anything that goes over the air                    |
| [`architecture/BACKEND-BOUNDARY.md`](architecture/BACKEND-BOUNDARY.md) | Adding an endpoint, or wondering why there are two backends |
| [`architecture/decisions/`](architecture/decisions/)                   | Wondering why something is the way it is                    |

## Reference

Generated from the tree, not from memory.

| Document                                             | Contents                                            |
| ---------------------------------------------------- | --------------------------------------------------- |
| [`reference/COMPONENTS.md`](reference/COMPONENTS.md) | All 39 components, and which have actually been run |
| [`reference/DEVICES.md`](reference/DEVICES.md)       | All 7 firmwares, their hardware and their behaviour |

## Running it

| Document                                                           | Read it when                                   |
| ------------------------------------------------------------------ | ---------------------------------------------- |
| [`guides/DEPLOYMENT.md`](guides/DEPLOYMENT.md)                     | Deploying, configuring, or something is broken |
| [`integrations/HOME-ASSISTANT.md`](integrations/HOME-ASSISTANT.md) | Wiring up MQTT, Siri, Alexa or Google          |

## Security

| Document                                         | Contents                                                       |
| ------------------------------------------------ | -------------------------------------------------------------- |
| [`SECURITY-HARDENING.md`](SECURITY-HARDENING.md) | Threat model, AES-256-GCM channel, key handling, rate limiting |

## Planning and history

These describe intent, not necessarily current reality. Each states its own
status at the top.

| Document                                                           | Status                                                                      |
| ------------------------------------------------------------------ | --------------------------------------------------------------------------- |
| [`planning/REDESIGN-PLAN.md`](planning/REDESIGN-PLAN.md)           | Partially implemented — protocol and registries done, modes and bridges not |
| [`planning/PRODUCTION-ROADMAP.md`](planning/PRODUCTION-ROADMAP.md) | Deferred — this is a POC, not a product                                     |
| [`ECOSYSTEM-EXPANSION.md`](ECOSYSTEM-EXPANSION.md)                 | Ideas, not commitments                                                      |
| [`FUTURE-PROOFING.md`](FUTURE-PROOFING.md)                         | Ideas, not commitments                                                      |
| [`AUDIT_2026-06-22.md`](AUDIT_2026-06-22.md)                       | Historical snapshot                                                         |
| [`ISSUES_REPORT.md`](ISSUES_REPORT.md)                             | Historical snapshot                                                         |
| [`WHATS-NEW.md`](WHATS-NEW.md)                                     | Running changelog                                                           |
| [`dev-log.md`](dev-log.md)                                         | Build diary                                                                 |

## Hardware and guides

| Document                                                             | Contents                    |
| -------------------------------------------------------------------- | --------------------------- |
| [`rotary_encoder_documentation.md`](rotary_encoder_documentation.md) | Encoder driver notes        |
| [`guides/system-guide.html`](guides/system-guide.html)               | Illustrated system overview |
| [`guides/system-guide-deep.html`](guides/system-guide-deep.html)     | The same, in depth          |

---

## A note on stale docs

This directory previously held a copy of the root README that had drifted badly
out of date — it listed a mobile app as "planned" while the app existed, and
described a `firmware/production/` layout that had been gone for months.

If a document here describes something that is no longer true, fix it or delete
it. A confidently wrong document costs more than a missing one.
