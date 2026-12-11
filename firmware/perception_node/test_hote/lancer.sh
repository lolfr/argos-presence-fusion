#!/bin/sh
# Compile les parties portables du firmware sur l'hôte et vérifie le contrat avec le juge.
set -e
ICI=$(cd "$(dirname "$0")" && pwd); M="$ICI/../main"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
cc -std=c11 -Wall -Wextra -Werror -DARGOS_HOTE_TEST -I"$M" -I"$ICI" \
   "$ICI/test_hote.c" "$M/publication.c" "$M/suivi.c" "$M/thermique_visage.c" -lm -o "$T/argos_test_hote"
"$T/argos_test_hote" > "$T/argos_perception.json"
python3 - "$ICI/../../../judge" "$T/argos_perception.json" <<'PY'
import json, math, sys
sys.path.insert(0, sys.argv[1])
import numpy as np
from argos_juge import Config, Juge, decoder_empreinte, pose_de_face
d = json.load(open(sys.argv[2]))
v = d["visages"][0]
e = decoder_empreinte(v["emb"])
ref = np.sin(np.arange(128) * 0.37); ref /= np.linalg.norm(ref)
assert e.shape == (128,) and float(e @ ref) > 0.9999, "empreinte altérée"
assert pose_de_face(v["kp"], Config())[0], "pose"
assert d["amb"] == 22.4 and v["tmax"] == 34.8 and v["yeux"] == [0.97, 0.95]
etat = Juge({"x": np.random.default_rng(0).standard_normal((3, 128))}).perception(d)
assert etat.niveau == 0      # 1re image : montée pas encore acquise, et sujet inconnu de toute façon
print("contrat C → juge Python ok")
PY
