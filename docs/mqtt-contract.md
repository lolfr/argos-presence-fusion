# MQTT contract — argos

Conventions shared with the BLE node: mTLS broker (`mqtts://mqtt.example.internal:8884`),
the client certificate CN is the MQTT username, and every component publishes a
liveness status on `lifeos/sys/<entity>/status` (retained, LWT `{"status":"offline"}`).

Coordinates are always **normalised to 0..1** over the full HD image (independent of
the inference resolution). Time: `t` = epoch milliseconds (time series);
`ts` = ISO 8601 UTC (human-readable fields).

Field names are French in the payloads (the home lab's language); a glossary is in the README.

## 1. `lifeos/vision/<node>/perception` — module → judge

QoS 0, not retained. ~10 Hz while at least one face is visible, 1 Hz otherwise (an
empty scene, `corps: []`, is a fact too).

```json
{
  "n": "salon",
  "t": 1794614400123,
  "amb": 22.4,
  "corps": [ { "b": [0.31, 0.12, 0.22, 0.80], "s": 0.84 } ],
  "visages": [
    {
      "id": 7,
      "b": [0.38, 0.15, 0.09, 0.14],
      "s": 0.93,
      "kp": [[0.405,0.20],[0.445,0.20],[0.425,0.23],[0.41,0.26],[0.44,0.26]],
      "yeux": [0.97, 0.95],
      "tmax": 34.8,
      "emb": "base64…"
    }
  ]
}
```

| Field | Meaning |
|---|---|
| `amb` | ambient temperature seen by the MLX90640 (`Ta`), °C |
| `corps[].b` / `.s` | body (person) box `[x, y, w, h]` and detection score |
| `visages[].id` | track id (IoU tracking on the module), stable while the face stays visible |
| `kp` | 5 landmarks in order: left eye, right eye, nose, left mouth corner, right mouth corner (left *of the image*) |
| `yeux` | probability "open" for each eye (classifier on HD crops) |
| `tmax` | max temperature of the thermal pixels covering the face box, °C; `null` if the thermal sensor is down |
| `emb` | face embedding, float16 little-endian, base64. **Not on every frame**: when the track is created, then at most every 500 ms, and only if the face is ≥ 64 px tall in HD. Absent otherwise |

The module **decides nothing**: no level, no name, no identity threshold.

## 2. `lifeos/vision/<node>/niveau` — judge → consumers

QoS 1, **retained**. Published on every change of level or subject, and every 30 s.

```json
{
  "n": "salon",
  "niveau": 3,
  "sujet": "laurent",
  "depuis": "2026-11-14T08:31:02Z",
  "preuves": { "seul": true, "face": true, "clignement": true,
               "thermique": true, "ble": true, "similarite": 0.71 },
  "ts": "2026-11-14T08:31:05Z"
}
```

`sujet` is `null` at levels 0 and 1, where `preuves` may be empty.

## 3. BLE proximity — presence service → judge

The judge needs one thing only: "device D of subject S was heard by BLE node N at RSSI R
at time T". It **never** resolves IRKs itself. In this repository `ble_irk/bridge.py`
produces exactly that from the BLE node batches; in the home lab the presence service
does it and publishes:

`lifeos/presence/<subject>/ble`

```json
{ "appareil": "iphone", "noeud": "salon", "rssi": -58, "ts": "2026-11-14T08:31:00Z" }
```

The judge pairs each vision node with a BLE node (`config.toml`) and requires: the
closest node is the one next to the screen, RSSI ≥ threshold, freshness ≤ 20 s.

BLE node batches (`lifeos/ble/<node>/adv`, QoS 0):

```json
{ "n": "entree", "adv": [ { "a": "70:81:94:0D:FB:AA", "r": -61 } ] }
```

Only resolvable private addresses are published (two MSBs = `01`), max RSSI per
address over the flush period.

## 4. Liveness

| Topic | Publisher |
|---|---|
| `lifeos/sys/vision-<node>/status` | perception module (`interval` 300 s, LWT) — adds `thermique: ok/ko`, `fps` |
| `lifeos/sys/ble-<node>/status` | BLE node |
| `lifeos/sys/argos/status` | judge |

## 5. ACL (Mosquitto)

```
# perception module
user vision-salon
topic write lifeos/vision/salon/perception
topic write lifeos/sys/vision-salon/status

# judge
user argos
topic read  lifeos/vision/+/perception
topic read  lifeos/presence/+/ble
topic write lifeos/vision/+/niveau
topic write lifeos/sys/argos/status

# consumers: the level topic only
pattern read lifeos/vision/+/niveau
```

`perception` carries biometric embeddings: **nobody but `argos` reads it**, not even for
permanent debugging (use a one-off subscription with a dedicated certificate).
