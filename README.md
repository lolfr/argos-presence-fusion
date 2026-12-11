# argos-presence-fusion

[![tests](https://github.com/lolfr/argos-presence-fusion/actions/workflows/tests.yml/badge.svg)](https://github.com/lolfr/argos-presence-fusion/actions/workflows/tests.yml)

A multi-sensor presence judge that fuses vision, thermal and BLE evidence into a confidence level from 0 to 3. The sensor module stays deliberately dumb and stores no identity; all decisions are made on a trusted host. **This is a proof of concept that runs on simulation.**

## Why this exists

The goal is a home screen whose content depends on *who is looking at it*, with no gesture or code. Showing private items (messages, tasks) takes more than "a known face is in the picture". The person must be alone, alive (not a photo or a video on a phone), facing the screen, and carrying their own phone. Each of those conditions is a separate piece of physical evidence from a separate sensor, and each sensor can fail or be fooled on its own. The project combines them so that no single weak signal is ever enough.

The architecture follows from one more constraint: **an ESP32 on a shelf can be dumped over USB in 30 seconds.** The module in the room must therefore hold nothing worth stealing: no reference face embedding and no Bluetooth key.

## What it demonstrates

- **"Dumb sensor, warm judge".** The perception module (ESP32-P4) and the BLE node (ESP32 / ESP32-S3 / ESP32-C6) publish *facts*, never a decision: boxes, landmarks, eye-open probabilities, face temperature, embeddings, raw rotating BLE addresses. Identity matching, thresholds and fusion run on the host, so enrolment and tuning never require a reflash.
- **Graded confidence with asymmetric hysteresis.** Going up is slow: the candidate level must hold for 5 consecutive perceptions (≈ 0.5 s at 10 Hz) with the same subject. Going down is immediate where privacy is at stake: a second face or body drops level 3 to level 1 *on the same frame*. Benign losses (head turned, a thermal dropout) get a 1.5 s grace period, and "nobody here" requires 2 s of absence.
- **Each level is guarded by its own evidence:**

  | Level | Meaning | Evidence required |
  |---|---|---|
  | 0 | empty | nothing detected for 2 s |
  | 1 | presence | at least one human (body or face) |
  | 2 | recognised | an enrolled subject's embedding matches (cosine ≥ 0.55); others may be present |
  | 3 | validated | that subject **alone**, **facing** the screen (pose from 5 landmarks), has **blinked** (open→closed→open), face at **30–38.5 °C and ≥ 5 °C above ambient** (MLX90640 thermal), and **their phone/watch is heard by the nearest BLE node** (IRK resolution, RSSI ≥ −72 dBm, ≤ 20 s old) |

  Each check exists to defeat a specific attack. A paper photo never blinks and sits at room temperature. A video on a phone blinks but is cold. A lookalike, or someone holding a stolen phone, only has half of the evidence.
- **BLE identity without trusting the node.** Phones rotate their BLE address roughly every 15 minutes. The node forwards only *resolvable private addresses* with their RSSI. The host resolves them with the AES-128 `ah()` function of the Bluetooth Core Spec (checked against the spec's test vector), using Identity Resolving Keys read from a secrets mount, never from configuration or logs. The judge only ever sees "device D of subject S, node N, RSSI R".
- **Deterministic, replayable judge.** Time comes only from message timestamps, so every scenario replays exactly. The same scenarios drive the tests, the terminal replay and the home-screen demo.
- **One contract checked across languages.** The firmware's C serialiser (JSON plus a float16/base64 embedding) is compiled on the host, and a test has the Python judge parse its output.

## Architecture

```
┌──────── perception module (ESP32-P4 + C6) ──────────┐   ┌──── BLE node (ESP32 / S3 / C6) ────┐
│ MIPI camera ─ ISP ─┬─ 224² ─ body detection         │   │ passive NimBLE scan                │
│                    └─ HD crop ─ faces + 5 landmarks │   │ keep resolvable private addresses  │
│                                 ├─ face embedding   │   │ max RSSI per address every 5 s     │
│                                 └─ eye crops → open?│   │ holds NO key                       │
│ MLX90640 (I²C) ─ max °C inside the face box         │   └──────────────┬─────────────────────┘
└───── publishes FACTS, never decisions ──────────────┘                  │ lifeos/ble/<node>/adv
                │ MQTT mTLS: lifeos/vision/<node>/perception             ▼
                ▼                                         ┌──── ble_irk (trusted host) ───────┐
┌──────────────── argos judge (Python, trusted host) ─┐   │ IrkRegistry: AES-128 ah(IRK,prand)│
│ embedding ↔ enrolled references (cosine)            │◄──│ IRKs from a secrets mount only    │
│ head pose (5 landmarks) · blink (time series)       │   │ → (subject, device, node, RSSI)   │
│ thermal plausibility · BLE proximity                │   └───────────────────────────────────┘
│ → level 0..3 + evidence, with hysteresis            │
└─────────────────────────────────────────────────────┘
                │ lifeos/vision/<node>/niveau (retained)
                ▼
        home screen · presence service · notifications
```

Moving identity off the module has three effects. Biometric references stay on an encrypted host and are never on a stealable object. Enrolment, thresholds and fusion logic change without a reflash. The judge can be tested on a PC with simulated data, which is how this POC runs. The price is that embeddings cross the bus, so the perception topic is mTLS-only and readable by the judge alone (ACL in [`docs/mqtt-contract.md`](docs/mqtt-contract.md)).

## Results

**On simulation.** `sim/scenarios.py` defines 13 scenarios at 10 Hz, and every decision below is made by the real judge (`python3 sim/scenarios.py --rejouer`):

| Scenario | Level transitions |
|---|---|
| subject alone, facing, alive, phone in pocket | 0.0 s N0 → 0.4 s N2 → **3.4 s N3** |
| validated, then a stranger walks in at t = 5 s | … 3.4 s N3 → **5.0 s N1** (same frame) → 5.5 s N2 |
| paper photo (never blinks, room temperature) | 0.4 s N2, never N3 |
| video on a phone (blinks, but cold) | 0.4 s N2, never N3 |
| alive and facing, phone left in another room | 0.4 s N2, never N3 |
| validated, head turned for 0.8 s | stays N3 (grace period) |
| validated, head turned for 3 s | N3 → N2 at 6.5 s |
| validated, then leaves the room at t = 5 s | N3 → N0 at 6.9 s (2 s absence grace) |

Level 2 is reached in 0.4 s. Level 3 has to wait for a natural blink, about 3.4 s in simulation. The tests check that no single frame reaches level 3 in the photo, screen, phone-elsewhere, profile, unknown-face or two-residents scenarios.

**From the deployed BLE part** (home lab, September–October 2026; the perception module itself has not been built):

- The resolver reproduces the Bluetooth spec test vector (Core Spec Vol 3 Part H, D.7). With a real iPhone IRK it resolved **138 advertisements in 25 s** at −62 to −42 dBm. A watch also resolves, about 10 dB weaker than the phone at 1 m.
- Two BLE nodes ran the same firmware, on an ESP32-S3 and an ESP32-C6. After 3 days in shadow mode, the BLE appear/vanish events matched real departures, and the presence input was switched on.
- **Negative result, kept on purpose:** RSSI cannot separate two areas of an open-plan room. A desk corner closer to the node read *stronger* than the far side of the same room (+5.8 dB median on the watch). The node was therefore restricted to asserting "at home", never a room. For the same reason, level 3 compares nodes ("the nearest node is the one beside the screen") instead of relying on an absolute RSSI threshold alone.

## Running it

```sh
python3 -m venv .venv && . .venv/bin/activate && pip install -r requirements.txt
python3 -m pytest -q                         # 40 tests: judge scenarios, IRK resolver, end-to-end fusion
python3 sim/scenarios.py --rejouer           # replay every scenario, print level transitions
python3 sim/scenarios.py --json photo        # raw perception messages of one scenario
python3 sim/exporter_demo.py                 # regenerate homeview/demo.js from the real judge
sh firmware/perception_node/test_hote/lancer.sh   # C serialiser ↔ Python judge contract (cc + numpy)
open homeview/index.html                     # demo: scenario buttons at the bottom of the screen
```

`tests/test_fusion_e2e.py` runs the whole chain: perception scenarios, BLE node batches built from a random IRK (`make_rpa`), resolution, judge. It checks that level 3 requires the resolved phone at the right node. An unknown phone, a phone heard better by another node, or a weak signal each cap the level at 2.

`judge/argos_mqtt.py` wires the judge to an MQTT broker (paho-mqtt, mTLS) and adds an enrolment command. It is written but has never been run against a broker. To use it, copy `judge/config.example.toml` to `config.toml`.

## Repository layout

| Path | Role | State |
|---|---|---|
| `judge/argos_juge.py` | pure fusion logic (no network) | tested |
| `judge/argos_mqtt.py` | MQTT wiring + enrolment | written, not exercised |
| `ble_irk/irk.py`, `bridge.py` | IRK resolution; BLE batches → judge evidence | tested (spec vector + random keys) |
| `sim/` | 13 scenarios: photo, screen, intruder, profile, departure… | drives tests and demo |
| `homeview/` | home screen, demo mode + MQTT/WebSocket mode | demo works (placeholder content) |
| `firmware/perception_node/` | ESP-IDF project, target `esp32p4`, cascade pipeline | **skeleton, never compiled**; portable parts host-tested |
| `firmware/ble_node/` | ESP-IDF passive BLE scanner | deployed in the home lab; not compiled here |
| `docs/` | MQTT contract; roadmap with an exit criterion per phase | |

### Glossary (code identifiers are in French)

`juge` judge · `niveau` level · `sujet` subject · `preuves` evidence · `seul` alone · `face` facing · `clignement` blink · `thermique` thermal · `empreinte` embedding · `visage` face · `corps` body · `yeux` eyes · `piste` track · `nœud` node · `appareil` device · `rejouer` replay · `attendu` expected.

## Status & limitations

- **POC on simulation.** No part of the perception module exists in hardware: the camera board has not been bought, and its firmware has never been compiled. ESP-DL and esp_video APIs change fast; `modeles.cpp` isolates them and is marked "to verify". The scenarios exercise every decision branch with plausible values; they do not model a real camera.
- The 0.55 cosine threshold and the embedding geometry are placeholders until real embeddings exist (roadmap phase P3).
- Liveness has limits. Blink plus thermal defeats a photo and a phone screen, not a heated mask. An IRK proves that an advertisement *came from* the phone, not that the phone *is answering now*, and an advertisement can be replayed for about 15 minutes. That is acceptable for a home screen; a door lock would need a signed challenge.
- Extracted from a personal home lab. The presence service that runs BLE resolution in production is not included: `ble_irk/` is a trimmed port of its resolver, and `bridge.py` replaces its MQTT wiring. Broker addresses are placeholders (`mqtt.example.internal`). Firmware comments, identifiers and the home-screen UI are in French.
- The perception firmware bundles the Melexis MLX90640 driver under its own Apache-2.0 licence (`firmware/perception_node/components/thermique_m2/melexis/LICENSE`).

## License

Copyright (C) 2026 Laurent.
Licensed under the GNU Affero General Public License v3.0 or later (see [`LICENSE`](LICENSE)), except for the third-party Melexis driver noted above.
