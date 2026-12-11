"""argos_mqtt — branche le juge sur le bus (mTLS), plus l'enrôlement.

    python3 argos_mqtt.py juger                      # service
    python3 argos_mqtt.py enrole laurent --duree 30  # capture d'empreintes de référence

ÉCRIT, NON ÉPROUVÉ contre le broker réel. Dépendance : paho-mqtt ≥ 2.0.
Le topic BLE suit l'HYPOTHÈSE de docs/contrat-mqtt.md §3 (à aligner sur cœos).
"""
from __future__ import annotations

import argparse
import json
import ssl
import time
from datetime import datetime
from pathlib import Path

import numpy as np
import paho.mqtt.client as mqtt

try:
    import tomllib
except ModuleNotFoundError:  # Python 3.10
    import tomli as tomllib

from argos_juge import Config, Juge, decoder_empreinte

ICI = Path(__file__).resolve().parent


def charger_conf(chemin: Path) -> dict:
    return tomllib.loads(chemin.read_text())


def charger_refs(dossier: Path) -> dict[str, np.ndarray]:
    """refs/<sujet>.npy : matrice (k, d). Le dossier doit vivre sur un volume chiffré."""
    return {p.stem: np.load(p) for p in sorted(dossier.glob("*.npy"))}


def client(conf: dict, cn: str) -> mqtt.Client:
    c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=cn)
    t = conf["tls"]
    c.tls_set(ca_certs=t["ca"], certfile=t["crt"], keyfile=t["key"], tls_version=ssl.PROTOCOL_TLS_CLIENT)
    return c


def iso_ms(ts: str) -> int:
    return int(datetime.fromisoformat(ts.replace("Z", "+00:00")).timestamp() * 1000)


def juger(conf: dict) -> None:
    noeud = conf["vision"]["noeud"]
    cfg = Config(**conf.get("juge", {}))
    juge = Juge(charger_refs(Path(conf["references"])), cfg)
    t_perception = f"lifeos/vision/{noeud}/perception"
    t_niveau = f"lifeos/vision/{noeud}/niveau"
    t_statut = "lifeos/sys/argos/status"
    dernier = {"pub": 0}

    c = client(conf, "argos")
    c.will_set(t_statut, json.dumps({"status": "offline"}), qos=1, retain=True)

    def connecte(cli, *_):
        cli.subscribe([(t_perception, 0), ("lifeos/presence/+/ble", 0)])
        cli.publish(t_statut, json.dumps({"status": "online", "interval": 30}), qos=1, retain=True)

    def message(cli, _, m):
        d = json.loads(m.payload)
        if m.topic.endswith("/ble"):
            sujet = m.topic.split("/")[2]
            juge.vue_ble(sujet, d["appareil"], d["noeud"], int(d["rssi"]), iso_ms(d["ts"]))
            return
        e = juge.perception(d)
        if e.change or d["t"] - dernier["pub"] >= 30_000:
            cli.publish(t_niveau, json.dumps(e.vers_message(noeud, d["t"])), qos=1, retain=True)
            dernier["pub"] = d["t"]

    c.on_connect, c.on_message = connecte, message
    c.connect(conf["broker"]["hote"], conf["broker"]["port"])
    c.loop_forever()


def enroler(conf: dict, sujet: str, duree: int) -> None:
    """Collecte les empreintes quand UN SEUL visage est vu. Garder la tête mobile : face, ¾, lunettes."""
    noeud = conf["vision"]["noeud"]
    vecteurs: list[np.ndarray] = []
    c = client(conf, "argos")
    c.on_connect = lambda cli, *_: cli.subscribe(f"lifeos/vision/{noeud}/perception")

    def message(_, __, m):
        d = json.loads(m.payload)
        v = d.get("visages", [])
        if len(v) == 1 and v[0].get("emb"):
            vecteurs.append(decoder_empreinte(v[0]["emb"]))
            print(f"\r{len(vecteurs)} empreintes", end="", flush=True)

    c.on_message = message
    c.connect(conf["broker"]["hote"], conf["broker"]["port"])
    c.loop_start()
    time.sleep(duree)
    c.loop_stop()
    if len(vecteurs) < 10:
        raise SystemExit(f"\nseulement {len(vecteurs)} empreintes : rien n'est enregistré")
    m = np.stack(vecteurs)
    # garde 20 empreintes réparties (k-moyennes du pauvre : échantillonnage régulier)
    m = m[np.linspace(0, len(m) - 1, min(20, len(m))).astype(int)]
    dest = Path(conf["references"]) / f"{sujet}.npy"
    dest.parent.mkdir(parents=True, exist_ok=True)
    np.save(dest, m.astype(np.float16))
    print(f"\n{len(m)} références → {dest}")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--conf", type=Path, default=ICI / "config.toml")
    sp = ap.add_subparsers(dest="cmd", required=True)
    sp.add_parser("juger")
    e = sp.add_parser("enrole")
    e.add_argument("sujet")
    e.add_argument("--duree", type=int, default=30)
    a = ap.parse_args()
    conf = charger_conf(a.conf)
    juger(conf) if a.cmd == "juger" else enroler(conf, a.sujet, a.duree)
