"""IRK resolution. The only fixed key in this file is the PUBLIC test vector of the
Bluetooth spec (Core Spec Vol 3 Part H, Appendix D.7); every other key is random."""
import base64
import os

import pytest

from irk import IrkRegistry, ah, is_rpa, make_rpa, parse_addr, parse_irk, resolves

SPEC_IRK = bytes.fromhex("ec0234a357c8ad05341010a60a397d9b")
SPEC_PRAND = bytes.fromhex("708194")
SPEC_HASH = bytes.fromhex("0dfbaa")
SPEC_RPA = "70:81:94:0D:FB:AA"
NOW = 1_800_000_000.0


def test_ah_matches_the_spec_vector():
    assert ah(SPEC_IRK, SPEC_PRAND) == SPEC_HASH


def test_addresses_and_rpa_bits():
    a = parse_addr(SPEC_RPA)
    assert a == bytes.fromhex("7081940dfbaa") and is_rpa(a)
    assert not is_rpa(parse_addr("C0:11:22:33:44:55"))      # static random (0b11)
    assert not is_rpa(parse_addr("00:11:22:33:44:55"))      # looks public (0b00)
    assert parse_addr("70:81:94") is None and parse_addr(None) is None


def test_resolves_true_and_false():
    assert resolves(SPEC_IRK, parse_addr(SPEC_RPA))
    assert not resolves(SPEC_IRK, parse_addr("70:81:94:0D:FB:AB"))
    assert not resolves(bytes(16), parse_addr(SPEC_RPA))


def test_make_rpa_round_trip_with_random_keys():
    for _ in range(20):
        k = os.urandom(16)
        rpa = parse_addr(make_rpa(k, int.from_bytes(os.urandom(3), "big") & 0x3FFFFF))
        assert is_rpa(rpa) and resolves(k, rpa) and not resolves(os.urandom(16), rpa)


def test_parse_irk_formats():
    assert parse_irk(SPEC_IRK.hex()) == SPEC_IRK
    assert parse_irk("EC02 34A3 57C8 AD05 3410 10A6 0A39 7D9B") == SPEC_IRK
    assert parse_irk(base64.b64encode(SPEC_IRK).decode()) == SPEC_IRK
    assert parse_irk("not a key") is None and parse_irk(SPEC_IRK.hex()[:-2]) is None


def test_registry_loads_from_files_and_disables_missing_secrets(tmp_path):
    k = os.urandom(16)
    (tmp_path / "IRK_PHONE").write_text(k.hex())
    (tmp_path / "IRK_BAD").write_text("garbage")
    (tmp_path / "IRK_REV").write_text(k[::-1].hex())
    reg = IrkRegistry(clock=lambda: NOW)
    reg.load({"a_phone": {"subject": "laurent", "secret": "IRK_PHONE"},
              "a_watch": {"subject": "laurent", "secret": "IRK_MISSING"},
              "broken": {"subject": "x", "secret": "IRK_BAD"},
              "keychain": {"subject": "laurent", "secret": "IRK_REV", "reversed": True}},
             str(tmp_path))
    assert reg.enabled == ["a_phone", "keychain"]
    assert reg.view()["a_watch"]["reason"] == "secret_missing"
    assert reg.view()["broken"]["reason"] == "secret_unreadable"
    assert "irk" not in str(reg.view()).lower().replace("irk_", "")   # never exposes a key


def test_registry_cache_positive_and_negative():
    k = os.urandom(16)
    reg = IrkRegistry(clock=lambda: NOW)
    reg.add("a_phone", k, "laurent")
    a = parse_addr(make_rpa(k, 0x123456))
    assert reg.resolve(a, NOW) == "a_phone"
    assert reg.resolve(a, NOW + 1) == "a_phone" and reg.counters["cache_hit"] == 1
    other = parse_addr(make_rpa(os.urandom(16), 0x0ABCDE))
    assert reg.resolve(other, NOW) is None and reg.counters["unresolved"] == 1
    assert reg.resolve(a, NOW + 2000) == "a_phone" and reg.counters["resolved"] == 2   # TTL expired
    assert reg.resolve(parse_addr("C0:11:22:33:44:55"), NOW) is None and reg.counters["non_rpa"] == 1


def test_add_rejects_bad_key_length():
    with pytest.raises(ValueError):
        IrkRegistry().add("x", b"short")
