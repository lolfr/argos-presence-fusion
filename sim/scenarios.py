"""Scénarios simulés de perception — alimentent les tests du juge et la démo.

    python3 sim/scenarios.py --rejouer          # déroule tous les scénarios
    python3 sim/scenarios.py --rejouer intrus   # un seul
    python3 sim/scenarios.py --json photo       # perceptions brutes (une par ligne)

Rien ici ne prétend imiter finement le module : les valeurs sont plausibles, le
but est d'exercer chaque branche de décision du juge.
"""
from __future__ import annotations

import argparse
import json
import sys
from dataclasses import dataclass, field
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "judge"))
from argos_juge import Config, Juge, encoder_empreinte  # noqa: E402

DIM = 128
PAS_MS = 100           # 10 Hz
T0 = 1_794_614_400_000   # 14/11/2026 00:00 UTC
AMB = 22.5


def _base(nom: str) -> np.ndarray:
    v = np.random.default_rng(_GRAINES.get(nom, sum(map(ord, nom)))).standard_normal(DIM)
    return v / np.linalg.norm(v)


_GRAINES = {"laurent": 11, "resident_b": 22, "inconnu": 33}


def empreinte(nom: str, rng: np.random.Generator, bruit: float = 0.6) -> np.ndarray:
    v = _base(nom) + bruit * rng.standard_normal(DIM) / np.sqrt(DIM)   # cos ≈ 0,85 avec la base
    return v / np.linalg.norm(v)


def references(sujets=("laurent", "resident_b"), k: int = 5) -> dict[str, np.ndarray]:
    rng = np.random.default_rng(7)
    return {s: np.stack([empreinte(s, rng) for _ in range(k)]) for s in sujets}


@dataclass
class Visage:
    nom: str                    # sujet ou "inconnu"
    pid: int
    x: float = 0.40
    profil: bool = False
    cligne_toutes: int | None = 30   # en images ; None = jamais (photo)
    tmax: float | None = 34.6        # None = thermique muette


def _kp(x, y, w, h, profil):
    dx = 0.20 * w if profil else 0.0
    return [[x + .30 * w, y + .38 * h], [x + .70 * w, y + .38 * h], [x + .50 * w + dx, y + .55 * h],
            [x + .35 * w, y + .75 * h], [x + .65 * w, y + .75 * h]]


def image(i: int, visages: list[Visage], corps_sans_visage: int, rng) -> dict:
    vis, corps = [], []
    for v in visages:
        w, h, y = 0.09, 0.14, 0.15
        ferme = v.cligne_toutes is not None and i % v.cligne_toutes in (v.cligne_toutes - 2, v.cligne_toutes - 1)
        o = 0.05 if ferme else 0.95
        d = {"id": v.pid, "b": [v.x, y, w, h], "s": 0.92, "kp": _kp(v.x, y, w, h, v.profil),
             "yeux": [o, o], "tmax": v.tmax}
        if i % 5 == 0:
            d["emb"] = encoder_empreinte(empreinte(v.nom, rng))
        vis.append(d)
        corps.append({"b": [v.x - .05, .10, .20, .80], "s": .85})
    corps += [{"b": [.75, .10, .20, .80], "s": .80} for _ in range(corps_sans_visage)]
    return {"n": "salon", "t": T0 + i * PAS_MS, "amb": AMB, "corps": corps, "visages": vis}


@dataclass
class Scenario:
    nom: str
    resume: str
    images: list[dict]
    ble: list[tuple] = field(default_factory=list)   # (t_ms, sujet, appareil, noeud, rssi)
    attendu: int = 0                                  # niveau final attendu


def _ble_laurent(n_images, noeud="salon", rssi=-55):
    return [(T0 + i * PAS_MS, "laurent", "iphone", noeud, rssi) for i in range(0, n_images, 50)]


def _suite(n, fabrique, seed=1):
    rng = np.random.default_rng(seed)
    return [image(i, *fabrique(i), rng) for i in range(n)]


def scenarios() -> list[Scenario]:
    L = lambda **kw: Visage("laurent", 1, **kw)
    s = []
    s.append(Scenario("vide", "pièce vide", _suite(30, lambda i: ([], 0)), attendu=0))
    s.append(Scenario("passant", "quelqu'un de dos, pas de visage", _suite(30, lambda i: ([], 1)), attendu=1))
    s.append(Scenario("inconnu", "visage non enrôlé, tout le reste parfait",
                      _suite(60, lambda i: ([Visage("inconnu", 2)], 0)), _ble_laurent(60), attendu=1))
    s.append(Scenario("profil", "Laurent de profil", _suite(60, lambda i: ([L(profil=True)], 0)),
                      _ble_laurent(60), attendu=2))
    s.append(Scenario("photo", "photo papier de Laurent : ne cligne pas, à température ambiante",
                      _suite(60, lambda i: ([L(cligne_toutes=None, tmax=AMB + .3)], 0)), _ble_laurent(60), attendu=2))
    s.append(Scenario("ecran", "vidéo de Laurent sur un téléphone : cligne, mais froide",
                      _suite(60, lambda i: ([L(tmax=26.0)], 0)), _ble_laurent(60), attendu=2))
    s.append(Scenario("sans_telephone", "Laurent vivant, de face, iPhone resté ailleurs",
                      _suite(60, lambda i: ([L()], 0)), _ble_laurent(60, noeud="entree", rssi=-50), attendu=2))
    s.append(Scenario("valide", "Laurent seul, de face, vivant, iPhone en poche",
                      _suite(60, lambda i: ([L()], 0)), _ble_laurent(60), attendu=3))
    s.append(Scenario("intrus", "Laurent validé, un inconnu entre à t=5 s : privé masqué aussitôt, retour au niveau 2",
                      _suite(70, lambda i: ([L()] + ([Visage("inconnu", 2, x=.70)] if i >= 50 else []), 0)),
                      _ble_laurent(70), attendu=2))
    s.append(Scenario("deux_connus", "Laurent et un second résident enrôlé devant l'écran",
                      _suite(60, lambda i: ([L(), Visage("resident_b", 3, x=.70)], 0)), _ble_laurent(60), attendu=2))
    s.append(Scenario("regard_bref", "Laurent validé, tourne la tête 0,8 s",
                      _suite(70, lambda i: ([L(profil=50 <= i < 58)], 0)), _ble_laurent(70), attendu=3))
    s.append(Scenario("regard_long", "Laurent validé, tourne la tête 3 s",
                      _suite(90, lambda i: ([L(profil=i >= 50)], 0)), _ble_laurent(90), attendu=2))
    s.append(Scenario("depart", "Laurent validé puis quitte la pièce",
                      _suite(100, lambda i: (([L()] if i < 50 else []), 0)), _ble_laurent(100), attendu=0))
    return s


def rejouer(sc: Scenario, cfg: Config | None = None) -> list[tuple[int, int, str | None]]:
    """Déroule un scénario ; renvoie les transitions (t_relatif_ms, niveau, sujet)."""
    juge = Juge(references(), cfg)
    ble = sorted(sc.ble)
    transitions = [(0, 0, None)]
    for img in sc.images:
        while ble and ble[0][0] <= img["t"]:
            t, sujet, app, noeud, rssi = ble.pop(0)
            juge.vue_ble(sujet, app, noeud, rssi, t)
        e = juge.perception(img)
        if e.change:
            transitions.append((img["t"] - T0, e.niveau, e.sujet))
    return transitions


def _main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--rejouer", nargs="?", const="*")
    ap.add_argument("--json")
    a = ap.parse_args()
    tous = {s.nom: s for s in scenarios()}
    if a.json:
        for img in tous[a.json].images:
            print(json.dumps(img))
        return
    for nom, sc in tous.items():
        if a.rejouer not in (None, "*", nom):
            continue
        tr = rejouer(sc)
        fin = tr[-1][1]
        marque = "ok " if fin == sc.attendu else "ÉCART"
        chemin = " → ".join(f"{t/1000:.1f}s N{n}{'('+s+')' if s else ''}" for t, n, s in tr)
        print(f"[{marque}] {nom:<15} {sc.resume}\n        {chemin}")


if __name__ == "__main__":
    _main()
