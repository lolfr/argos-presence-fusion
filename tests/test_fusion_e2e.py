"""End to end on simulation: vision + thermal perceptions from the scenario generator,
BLE proximity coming from REAL IRK resolution of node batches (random keys)."""
import os

import pytest

import scenarios as sim
from argos_juge import Config, Juge
from bridge import adv_batch_to_views, feed_judge
from irk import IrkRegistry, make_rpa

NODE = "salon"


@pytest.fixture
def phone():
    """(registry, irk) — a random key enrolled for subject 'laurent'."""
    k = os.urandom(16)
    reg = IrkRegistry()
    reg.add("laurent_phone", k, "laurent")
    return reg, k


def batches(key, node, rssi, every=20, n=60, base=0x1000):
    """One BLE node batch every `every` frames; the phone's RPA rotates on each batch."""
    return [(i, {"n": node, "adv": [{"a": make_rpa(key, base + i), "r": rssi}]}) for i in range(0, n, every)]


def run(reg, scenario_name, ble_batches):
    sc = {s.nom: s for s in sim.scenarios()}[scenario_name]
    judge = Juge(sim.references(), Config(noeud_ble=NODE))
    pending = sorted(ble_batches, key=lambda b: b[0])
    levels = []
    for i, img in enumerate(sc.images):
        while pending and pending[0][0] <= i:
            feed_judge(judge, pending.pop(0)[1], reg, img["t"])
        levels.append(judge.perception(img).niveau)
    return levels


def test_validated_with_resolved_phone_reaches_level_3(phone):
    reg, k = phone
    assert run(reg, "valide", batches(k, NODE, -55))[-1] == 3


def test_unknown_phone_does_not_count_as_possession(phone):
    reg, _ = phone
    assert max(run(reg, "valide", batches(os.urandom(16), NODE, -55))) == 2


def test_phone_heard_better_by_another_node_blocks_level_3(phone):
    reg, k = phone
    b = batches(k, NODE, -70) + batches(k, "entree", -50, base=0x2000)
    assert max(run(reg, "valide", b)) == 2


def test_weak_signal_blocks_level_3(phone):
    reg, k = phone
    assert max(run(reg, "valide", batches(k, NODE, -85))) == 2


def test_photo_with_phone_present_still_capped_at_2(phone):
    reg, k = phone
    assert max(run(reg, "photo", batches(k, NODE, -55))) == 2


def test_bridge_drops_unresolved_and_non_rpa_and_keeps_max_rssi(phone):
    reg, k = phone
    msg = {"n": NODE, "adv": [
        {"a": make_rpa(k, 1), "r": -70},
        {"a": make_rpa(k, 2), "r": -60},              # same phone, new RPA, stronger
        {"a": make_rpa(os.urandom(16), 3), "r": -40},  # a stranger's phone
        {"a": "C0:11:22:33:44:55", "r": -30},          # static random address
        {"a": "garbage", "r": -30},
    ]}
    assert adv_batch_to_views(msg, reg, 1_000) == [("laurent", "laurent_phone", NODE, -60, 1_000)]
