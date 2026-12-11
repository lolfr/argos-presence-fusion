"""argos_juge — fusion des preuves → niveau 0..3 (logique pure, sans réseau).

Entrées :  perceptions du module (dict conforme à docs/contrat-mqtt.md §1)
           vues BLE fournies par cœos (§3)
Sortie :   Etat(niveau, sujet, preuves) avec hystérésis.

Tout le temps est piloté par les horodatages des messages (`t`, ms) : le juge est
déterministe et rejouable, ce qui permet de tester les scénarios sans horloge.

Règles :
- montée : `montee_n` perceptions consécutives au moins au niveau visé, même sujet ;
- descente immédiate si « lui seul » tombe (2ᵉ visage ou corps) ou si le sujet change ;
- autres pertes (tête tournée, trou thermique, visage manqué) : délai de grâce ;
- niveau 0 seulement après `absence_grace_ms` sans personne.
"""
from __future__ import annotations

import base64
from dataclasses import dataclass, field

import numpy as np

# ─────────────────────────────── configuration ───────────────────────────────


@dataclass
class Config:
    noeud_ble: str = "salon"          # nœud BLE (cœos) jumeau de ce nœud vision
    seuil_similarite: float = 0.55    # cosinus min empreinte ↔ référence (à recalibrer en P3)
    lacet_max: float = 0.25           # |décalage du nez| / écart des yeux
    tangage_min: float = 0.30         # position verticale du nez entre yeux et bouche
    tangage_max: float = 0.80
    oeil_ouvert: float = 0.60         # proba « ouvert » au-dessus = ouvert
    oeil_ferme: float = 0.30          # en dessous = fermé (entre les deux : indécis)
    t_visage_min: float = 30.0        # °C, peau du visage vue par une thermopile basse résolution
    t_visage_max: float = 38.5
    ecart_ambiante_min: float = 5.0   # le visage doit être nettement plus chaud que la pièce
    ble_rssi_min: int = -72
    ble_fraicheur_ms: int = 20_000
    montee_n: int = 5                 # ~0,5 s à 10 Hz
    grace_descente_ms: int = 1_500
    absence_grace_ms: int = 2_000
    piste_expiration_ms: int = 1_000


# ──────────────────────────────── utilitaires ────────────────────────────────


def decoder_empreinte(b64: str) -> np.ndarray:
    """float16 little-endian en base64 → vecteur float32 normé."""
    v = np.frombuffer(base64.b64decode(b64), dtype="<f2").astype(np.float32)
    n = float(np.linalg.norm(v))
    return v / n if n > 0 else v


def encoder_empreinte(v: np.ndarray) -> str:
    return base64.b64encode(np.asarray(v, dtype="<f2").tobytes()).decode()


def pose_de_face(kp: list, cfg: Config) -> tuple[bool, float, float]:
    """5 points (œil g, œil d, nez, bouche g, bouche d) → (de face ?, lacet, tangage).

    Lacet : décalage horizontal du nez par rapport au milieu des yeux, rapporté à
    l'écart des yeux (0 = de face). Tangage : position verticale du nez entre la ligne
    des yeux (0) et celle de la bouche (1) ; ~0,5 de face. Chaque ratio reste dans un
    seul axe, donc insensible au format de l'image.
    """
    (oex, oey), (odx, ody), (nx, ny), (bgx, bgy), (bdx, bdy) = kp
    ecart = abs(odx - oex)
    if ecart <= 1e-6:
        return False, 9.9, 9.9
    yeux_x, yeux_y = (oex + odx) / 2, (oey + ody) / 2
    bouche_y = (bgy + bdy) / 2
    lacet = (nx - yeux_x) / ecart
    haut = bouche_y - yeux_y
    tangage = (ny - yeux_y) / haut if haut > 1e-6 else 9.9
    ok = abs(lacet) <= cfg.lacet_max and cfg.tangage_min <= tangage <= cfg.tangage_max
    return ok, lacet, tangage


# ───────────────────────────────── modèles ──────────────────────────────────


@dataclass
class Piste:
    """Ce que le juge sait d'un visage suivi (id de piste du module)."""
    id: int
    vu_ms: int
    sujet: str | None = None
    similarite: float = 0.0
    etat_yeux: str = "?"          # "ouvert" | "ferme" | "?"
    vu_ferme: bool = False        # fermeture observée depuis la dernière ouverture
    a_cligne: bool = False        # verrouillé pour la vie de la piste


@dataclass
class VueBle:
    appareil: str
    noeud: str
    rssi: int
    t_ms: int


@dataclass
class Etat:
    niveau: int = 0
    sujet: str | None = None
    sujets: list[str] = field(default_factory=list)   # niveau 2 à plusieurs connus
    preuves: dict = field(default_factory=dict)
    depuis_ms: int = 0
    change: bool = False

    def vers_message(self, noeud: str, t_ms: int) -> dict:
        from datetime import datetime, timezone

        iso = lambda ms: datetime.fromtimestamp(ms / 1000, timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
        m = {"n": noeud, "niveau": self.niveau, "sujet": self.sujet,
             "depuis": iso(self.depuis_ms), "preuves": self.preuves, "ts": iso(t_ms)}
        if self.sujets:
            m["sujets"] = self.sujets
        return m


# ────────────────────────────────── juge ────────────────────────────────────


class Juge:
    def __init__(self, references: dict[str, np.ndarray], cfg: Config | None = None):
        """references : sujet → matrice (k, d) d'empreintes d'enrôlement."""
        self.cfg = cfg or Config()
        self.refs = {s: self._normer(m) for s, m in references.items()}
        self.pistes: dict[int, Piste] = {}
        self.ble: dict[tuple[str, str, str], VueBle] = {}   # (sujet, noeud, appareil)
        self.etat = Etat()
        self._candidats: list[tuple[int, str | None]] = []  # derniers (niveau, sujet)
        self._perte_depuis: int | None = None               # début d'une baisse non immédiate
        self._dernier_humain_ms: int | None = None

    @staticmethod
    def _normer(m: np.ndarray) -> np.ndarray:
        m = np.atleast_2d(np.asarray(m, dtype=np.float32))
        return m / np.linalg.norm(m, axis=1, keepdims=True)

    # ── identité ──
    def identifier(self, emb: np.ndarray) -> tuple[str | None, float]:
        meilleur, sim = None, -1.0
        for sujet, refs in self.refs.items():
            s = float(np.max(refs @ emb))
            if s > sim:
                meilleur, sim = sujet, s
        if sim < self.cfg.seuil_similarite:
            return None, sim
        return meilleur, sim

    # ── BLE (cœos) ──
    def vue_ble(self, sujet: str, appareil: str, noeud: str, rssi: int, t_ms: int) -> None:
        self.ble[(sujet, noeud, appareil)] = VueBle(appareil, noeud, rssi, t_ms)

    def ble_proche(self, sujet: str, t_ms: int) -> bool:
        """Un appareil du sujet est frais, assez fort, et c'est notre nœud qui l'entend le mieux."""
        fraiches = [v for (s, _, _), v in self.ble.items()
                    if s == sujet and t_ms - v.t_ms <= self.cfg.ble_fraicheur_ms]
        if not fraiches:
            return False
        meilleure = max(fraiches, key=lambda v: v.rssi)
        return meilleure.noeud == self.cfg.noeud_ble and meilleure.rssi >= self.cfg.ble_rssi_min

    # ── yeux ──
    def _suivre_yeux(self, p: Piste, yeux: list | None) -> None:
        if not yeux:
            return
        o = min(yeux)  # un clignement ferme les deux yeux ; le min est robuste à un œil mal vu
        nouveau = "ouvert" if o >= self.cfg.oeil_ouvert else "ferme" if o <= self.cfg.oeil_ferme else p.etat_yeux
        if nouveau == "ferme" and p.etat_yeux == "ouvert":
            p.vu_ferme = True
        if nouveau == "ouvert" and p.vu_ferme:
            p.a_cligne = True          # ouvert → fermé → ouvert
            p.vu_ferme = False
        p.etat_yeux = nouveau

    def _thermique_ok(self, tmax, amb) -> bool:
        if tmax is None or amb is None:
            return False
        c = self.cfg
        return c.t_visage_min <= tmax <= c.t_visage_max and tmax - amb >= c.ecart_ambiante_min

    # ── perception ──
    def perception(self, msg: dict) -> Etat:
        t = int(msg["t"])
        corps = msg.get("corps", [])
        visages = msg.get("visages", [])
        if not self.etat.depuis_ms:
            self.etat.depuis_ms = t

        # pistes : mise à jour et expiration
        for v in visages:
            p = self.pistes.get(v["id"]) or Piste(id=v["id"], vu_ms=t)
            p.vu_ms = t
            if v.get("emb"):
                p.sujet, p.similarite = self.identifier(decoder_empreinte(v["emb"]))
            self._suivre_yeux(p, v.get("yeux"))
            self.pistes[v["id"]] = p
        for pid in [k for k, p in self.pistes.items() if t - p.vu_ms > self.cfg.piste_expiration_ms]:
            del self.pistes[pid]

        visibles = [self.pistes[v["id"]] for v in visages]
        candidat, sujet, sujets, preuves = self._candidat(t, msg, visages, visibles, corps)
        return self._hysteresis(t, candidat, sujet, sujets, preuves, len(visages), len(corps))

    def _candidat(self, t, msg, visages, visibles, corps):
        if not visages and not corps:
            return 0, None, [], {}
        connus = sorted({p.sujet for p in visibles if p.sujet})
        if not connus:
            return 1, None, [], {}
        if len(connus) > 1:
            return 2, None, connus, {"seul": False}

        sujet = connus[0]
        seul = len(visages) == 1 and len(corps) <= 1
        v, p = visages[0], visibles[0]
        face = pose_de_face(v["kp"], self.cfg)[0] if seul and v.get("kp") else False
        preuves = {
            "seul": seul,
            "face": face,
            "clignement": bool(seul and p.a_cligne),
            "thermique": bool(seul and self._thermique_ok(v.get("tmax"), msg.get("amb"))),
            "ble": self.ble_proche(sujet, t),
            "similarite": round(max(q.similarite for q in visibles if q.sujet == sujet), 3),
        }
        niveau = 3 if all(preuves[k] for k in ("seul", "face", "clignement", "thermique", "ble")) else 2
        return niveau, sujet, [], preuves

    def _hysteresis(self, t, cand, sujet, sujets, preuves, n_vis, n_corps) -> Etat:
        e = self.etat
        avant = (e.niveau, e.sujet)
        if cand > 0:
            self._dernier_humain_ms = t
        self._candidats = (self._candidats + [(cand, sujet)])[-self.cfg.montee_n:]

        def passer(niveau, s, ss, pr):
            if niveau < e.niveau:
                self._candidats = []          # une descente remet la preuve de constance à zéro
            e.niveau, e.sujet, e.sujets, e.preuves = niveau, s, ss, pr
            e.depuis_ms = t
            self._perte_depuis = None

        if cand > e.niveau or (cand == e.niveau and sujet != e.sujet and cand >= 2):
            # montée (ou changement de sujet au même niveau) : exiger la constance
            # plus haut niveau tenu sur toute la fenêtre (à partir de 2 : par le même sujet)
            stable = 0
            if len(self._candidats) == self.cfg.montee_n:
                for niveau in range(cand, e.niveau, -1):
                    if all(c >= niveau and (niveau < 2 or s == sujet) for c, s in self._candidats):
                        stable = niveau
                        break
            if stable:
                garde = stable == cand
                passer(stable, sujet if stable >= 2 else None,
                       sujets if garde else [], preuves if garde else {k: v for k, v in preuves.items() if k == "similarite"})
            elif e.niveau >= 2 and e.sujet is not None and sujet != e.sujet:
                # un autre sujet apparaît : on ne garde pas l'ancien affiché
                passer(min(cand, 1), None, [], {})
        elif cand < e.niveau:
            intrus = e.niveau == 3 and (n_vis > 1 or n_corps > 1)
            autre_sujet = e.sujet is not None and sujet is not None and sujet != e.sujet
            if intrus:
                passer(1, None, [], {"seul": False})        # privé masqué dans l'image même
            elif autre_sujet:
                passer(min(cand, 1), None, [], {})
            elif cand == 0:
                if t - (self._dernier_humain_ms or t) >= self.cfg.absence_grace_ms:
                    passer(0, None, [], {})
            else:
                self._perte_depuis = self._perte_depuis or t
                if t - self._perte_depuis >= self.cfg.grace_descente_ms:
                    passer(cand, sujet if cand >= 2 else None, sujets, preuves)
        else:
            self._perte_depuis = None
            if cand == e.niveau:
                e.preuves = preuves or e.preuves
                e.sujets = sujets

        e.change = (e.niveau, e.sujet) != avant
        return e
