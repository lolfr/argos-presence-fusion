"""Rejoue chaque scénario dans le VRAI juge et écrit homeview/demo.js.

La démo de la homeview n'invente donc rien : elle rejoue les décisions du juge.
    python3 sim/exporter_demo.py
"""
import json
import sys
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI), str(ICI.parent / "judge")]
import scenarios as sim  # noqa: E402
from argos_juge import Juge  # noqa: E402


def exporter() -> dict:
    out = {}
    for sc in sim.scenarios():
        juge = Juge(sim.references())
        ble = sorted(sc.ble)
        etapes, precedent = [], None
        for img in sc.images:
            while ble and ble[0][0] <= img["t"]:
                t, s, app, n, r = ble.pop(0)
                juge.vue_ble(s, app, n, r, t)
            e = juge.perception(img)
            cle = json.dumps([e.niveau, e.sujet, e.sujets, e.preuves], sort_keys=True)
            if cle != precedent:
                etapes.append({"t": img["t"] - sim.T0, **e.vers_message("salon", img["t"]),
                               "visages": len(img["visages"]), "corps": len(img["corps"])})
                precedent = cle
        out[sc.nom] = {"resume": sc.resume, "duree": len(sc.images) * sim.PAS_MS, "etapes": etapes}
    return out


if __name__ == "__main__":
    dest = ICI.parent / "homeview" / "demo.js"
    dest.write_text("// Généré par sim/exporter_demo.py — décisions réelles du juge sur scénarios simulés.\n"
                    f"window.ARGOS_DEMO = {json.dumps(exporter(), ensure_ascii=False, indent=1)};\n")
    print(f"→ {dest}")
