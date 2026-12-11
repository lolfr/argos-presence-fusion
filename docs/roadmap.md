# Roadmap — argos

Every phase has a measurable exit criterion; the next phase does not start without it.

| Phase | Content | Exit criterion |
|---|---|---|
| **P0** ✔ | Design, MQTT contract, judge tested on simulation, home screen demo | `pytest` green, readable demo |
| **P1** | ESP32-P4 board + camera: body detection (224²) then faces (HD crop), IoU tracking, `perception` without `emb`/`yeux`/`tmax` | ≥ 10 Hz with one face, ≥ 15 Hz empty scene; home screen reaches level 1 live |
| **P2** | MLX90640: reuse the thermal bench code, calibrate camera ↔ thermal alignment (offset + scale, measured with a hot mug at 3 distances) | paper photo **and** phone screen rejected 20 times out of 20 |
| **P3** | Embedding: ESP-DL face recognition component, send `emb`; enrolment on the judge (30 s capture, one person, several angles) | 3 people, 1–2 m: no false accept over 200 trials; false rejects < 5 % |
| **P4** | Eyes: home-made dataset (open/closed crops, day/evening, glasses), small CNN, int8 quantisation for ESP-DL | blink detected at 1.5 m in 9 cases out of 10 |
| **P5** | BLE: plug into the real presence-service contract; home screen in bus mode | level 3 reached in < 3 s; drop to level 1 in < 300 ms when a second person enters |

## Open questions

1. **Where does the judge run?** Next to the broker on a Raspberry Pi 5 or on a desktop Mac.
   The computation is light (dot products against a few embeddings): the Pi is enough.
2. **Exact P4 board** — it decides the camera sensor and whether a C6 is on board.
3. **Viewing distance** — sets the minimum face size in HD, hence the lens. A home screen
   is looked at from 0.5–2 m: a normal field of view is enough.
4. **Night** — the colour camera needs light; options: 850 nm LED + sensor without IR
   filter, or stay at level 1 at night (thermal alone is enough for "someone is here").
5. **Glasses / mask / backlight** — to be measured in P3–P4 rather than guessed.

## What the POC does not cover

- The perception firmware has not been compiled: ESP-DL / esp_video APIs move fast; it is
  a software wiring plan, not code ready to flash.
- The similarity threshold (0.55 by default) depends on the recognition model: to be
  recalibrated in P3 on real embeddings.
- The home screen shows placeholder data; in bus mode it only consumes the level.
