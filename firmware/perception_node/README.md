# Perception node firmware (ESP32-P4 + C6) — skeleton, NOT compiled

Two kinds of code live here and must not be confused:

| File | Nature | Verified |
|---|---|---|
| `main/suivi.c` | IoU face tracking | ✔ host tests |
| `main/thermique_visage.c` | camera box → MLX90640 pixels → max °C | ✔ host tests |
| `main/publication.c` (serialisation) | contract JSON, float16/base64 embedding | ✔ host tests **+ re-read by the Python judge** |
| `main/publication.c` (MQTT) | mTLS, LWT, status — modelled on the BLE node | no |
| `main/main.c` | cascade, rates, start-up | no |
| `main/modeles.cpp` | camera (esp_video/V4L2) + ESP-DL | **no — marked "VÉRIFIER" (to verify)** |
| `components/thermique_m2/` | MLX90640 reading, copied from a thermal bench project (ESP32-S3) | ✔ on that bench |

All hardware uncertainty is confined to `modeles.cpp` behind `modeles.h`: when the
esp_video or ESP-DL APIs move, nothing else changes.

The module stores **no identity**: no reference embedding, no IRK. It publishes facts
(bodies, faces, 5 landmarks, eye state, face temperature, embedding); the level is
computed by the judge.

## Host tests (run without ESP-IDF)

```sh
sh test_hote/lancer.sh      # cc + numpy; also checks that the Python judge re-reads the C-produced JSON
```

## First build (phase P1, not done yet)

```sh
. $IDF_PATH/export.sh                # ESP-IDF ≥ 5.4 (ESP32-P4 supported)
idf.py set-target esp32p4
idf.py reconfigure                   # fetches the components listed in main/idf_component.yml
# certificates: main/certs/README.md (CN = vision-<node>)
idf.py build
```

Suggested order to clear the "VÉRIFIER" markers: camera alone (one frame in the log),
then `detecter_corps`, then `detecter_visages`. Embedding and eyes stay stubs until
phases P3 and P4: without an embedding the judge caps at level 1, without eyes at
level 2 — by design, each missing proof blocks the level it guards.

`components/thermique_m2/melexis/` is the Melexis MLX90640 driver under its own
Apache-2.0 licence (see the LICENSE file in that folder).
