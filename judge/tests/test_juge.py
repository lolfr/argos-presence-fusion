import sys
from pathlib import Path

import numpy as np
import pytest

RACINE = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(RACINE / "judge"), str(RACINE / "sim")]

from argos_juge import Config, Juge, decoder_empreinte, encoder_empreinte, pose_de_face  # noqa: E402
import scenarios as sim  # noqa: E402

TOUS = {s.nom: s for s in sim.scenarios()}


@pytest.mark.parametrize("nom", list(TOUS))
def test_niveau_final(nom):
    sc = TOUS[nom]
    assert sim.rejouer(sc)[-1][1] == sc.attendu


@pytest.mark.parametrize("nom", ["photo", "ecran", "sans_telephone", "profil", "inconnu", "deux_connus"])
def test_jamais_de_niveau_3_sans_toutes_les_preuves(nom):
    assert all(n < 3 for _, n, _ in sim.rejouer(TOUS[nom]))


def test_intrus_masque_le_prive_dans_l_image_meme():
    tr = sim.rejouer(TOUS["intrus"])
    t3 = next(t for t, n, _ in tr if n == 3)
    t_apres = next(t for t, n, _ in tr if t > t3 and n < 3)
    assert t_apres == 5000          # la 2ᵉ personne arrive à l'image 50 → masquage sur cette image
    t_remonte = next(t for t, n, _ in tr if t > t_apres)
    assert t_remonte - t_apres >= (Config().montee_n - 1) * sim.PAS_MS   # pas de rebond immédiat


def test_regard_bref_ne_fait_pas_clignoter_l_ecran():
    assert [n for _, n, _ in sim.rejouer(TOUS["regard_bref"])] == [0, 2, 3]


def test_depart_attend_la_grace_d_absence():
    tr = sim.rejouer(TOUS["depart"])
    assert tr[-1][1] == 0 and tr[-1][0] >= 5000 + Config().absence_grace_ms - sim.PAS_MS


def test_empreinte_aller_retour():
    v = np.random.default_rng(0).standard_normal(128)
    w = decoder_empreinte(encoder_empreinte(v))
    assert np.dot(w, v / np.linalg.norm(v)) > 0.999


def test_identification_et_rejet():
    j = Juge(sim.references())
    rng = np.random.default_rng(3)
    assert j.identifier(sim.empreinte("laurent", rng))[0] == "laurent"
    assert j.identifier(sim.empreinte("resident_b", rng))[0] == "resident_b"
    assert j.identifier(sim.empreinte("inconnu", rng))[0] is None


def test_pose():
    cfg = Config()
    face = sim._kp(.4, .15, .09, .14, profil=False)
    profil = sim._kp(.4, .15, .09, .14, profil=True)
    assert pose_de_face(face, cfg)[0]
    assert not pose_de_face(profil, cfg)[0]


def test_ble_le_noeud_le_plus_proche_l_emporte():
    j = Juge(sim.references(), Config(noeud_ble="salon"))
    j.vue_ble("laurent", "iphone", "salon", -60, 0)
    assert j.ble_proche("laurent", 1000)
    j.vue_ble("laurent", "watch", "entree", -50, 500)       # entendu plus fort ailleurs
    assert not j.ble_proche("laurent", 1000)
    assert not j.ble_proche("laurent", 60_000)               # vues périmées
