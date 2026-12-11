"""irk.py — recognise a phone or watch despite BLE address rotation (Identity Resolving Key).

A resolvable private address (RPA) is 48 bits: `prand` (24 bits, two most significant
bits = 0b01) followed by `hash` (24 bits), with

    hash = ah(IRK, prand) = AES-128(IRK, 0^104 || prand) mod 2^24

(Bluetooth Core Spec, Vol 3 Part H §2.2.2; test vector D.7 pinned in the tests).
iOS and watchOS rotate their RPA roughly every 15 minutes. With the device's IRK every
one of its addresses can be recognised; without it an RPA is noise.

The IRK is a TRACKING key: whoever holds it can recognise the phone anywhere, for years.
Hence the split used by this project:

  * the BLE node (firmware/ble_node) never sees an IRK — it publishes raw RPAs + RSSI;
  * resolution happens here, on a trusted host; IRKs are read from FILES (a secrets
    mount), never from configuration, logs, tests or the API — outside this module a
    device only exists by its name ("laurent_iphone").

Ported from the presence service of the home lab, trimmed to what the judge needs.
Pure: the clock is injected.
"""
from __future__ import annotations

import base64
import binascii
import logging
import os
import re
import time

from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

log = logging.getLogger("argos.irk")

RPA_CACHE_TTL_S = 900.0        # lifetime of an iOS RPA (~15 min): recompute after that
RPA_CACHE_MAX = 4096           # a dense building = many addresses; bound the memory
_HEX32 = re.compile(r"^[0-9a-fA-F]{32}$")


def ah(irk: bytes, prand: bytes) -> bytes:
    """Random address hash function from the spec: 3 bytes."""
    if len(irk) != 16 or len(prand) != 3:
        raise ValueError("ah: 16-byte IRK and 3-byte prand expected")
    enc = Cipher(algorithms.AES(irk), modes.ECB()).encryptor()
    out = enc.update(bytes(13) + prand) + enc.finalize()
    return out[13:]


def parse_addr(text) -> bytes | None:
    """`70:81:94:0D:FB:AA` or `7081940dfbaa` -> 6 bytes, most significant first. None if unreadable."""
    if not isinstance(text, str):
        return None
    s = text.strip().replace(":", "").replace("-", "")
    if len(s) != 12:
        return None
    try:
        return bytes.fromhex(s)
    except ValueError:
        return None


def is_rpa(addr: bytes) -> bool:
    """RESOLVABLE random address: the two most significant bits are 0b01."""
    return len(addr) == 6 and (addr[0] & 0xC0) == 0x40


def resolves(irk: bytes, addr: bytes) -> bool:
    return is_rpa(addr) and ah(irk, addr[:3]) == addr[3:]


def make_rpa(irk: bytes, prand_low22: int) -> str:
    """Build an RPA for an IRK (simulation and tests only — a phone does this itself)."""
    prand = bytes([0x40 | ((prand_low22 >> 16) & 0x3F), (prand_low22 >> 8) & 0xFF, prand_low22 & 0xFF])
    return ":".join(f"{b:02X}" for b in prand + ah(irk, prand))


def parse_irk(text) -> bytes | None:
    """32 hex digits (spaces/`:` tolerated) or base64 of 16 bytes (macOS keychain export).
    The macOS keychain yields the bytes in REVERSE order; `reversed: true` in the device
    configuration flips them."""
    if not isinstance(text, str):
        return None
    s = text.strip()
    compact = re.sub(r"[\s:.-]", "", s)
    if _HEX32.match(compact):
        return bytes.fromhex(compact)
    try:
        raw = base64.b64decode(s, validate=True)
    except (binascii.Error, ValueError):
        return None
    return raw if len(raw) == 16 else None


class IrkRegistry:
    """device name -> (subject, IRK). IRKs come from FILES, never from the configuration.

    A device whose secret is missing is simply DISABLED (one warning): one can deploy before
    enrolling, and the service never stops for a missing key. `load()` can be replayed
    (e.g. on SIGHUP) and clears the cache."""

    def __init__(self, clock=time.time):
        self.clock = clock
        self.devices: dict[str, dict] = {}
        self._keys: list[tuple[str, bytes]] = []
        self._cache: dict[bytes, tuple[str | None, float]] = {}
        self.counters: dict[str, int] = {}

    def _bump(self, key: str) -> None:
        self.counters[key] = self.counters.get(key, 0) + 1

    def load(self, devices_cfg: dict, secrets_dir: str) -> None:
        """devices_cfg: {name: {subject, secret (file name in secrets_dir), reversed?}}"""
        self.devices, self._keys, self._cache = {}, [], {}
        for name, spec in (devices_cfg or {}).items():
            spec = spec or {}
            entry = {"subject": str(spec.get("subject") or ""), "enabled": False, "reason": None}
            secret = str(spec.get("secret") or "")
            raw = None
            if secret:
                try:
                    with open(os.path.join(secrets_dir, secret), encoding="utf-8") as fh:
                        raw = fh.read()
                except OSError:
                    raw = None
            if not raw or not raw.strip():
                entry["reason"] = "secret_missing"
                log.warning("irk: device %s disabled — secret absent (not enrolled yet?)", name)
            else:
                irk = parse_irk(raw)
                if irk is None:
                    entry["reason"] = "secret_unreadable"
                    log.error("irk: device %s disabled — secret unreadable (32 hex or base64 expected)", name)
                else:
                    if spec.get("reversed"):
                        irk = irk[::-1]
                    entry["enabled"] = True
                    self._keys.append((name, irk))
            self.devices[name] = entry

    def add(self, name: str, irk: bytes, subject: str = "") -> None:
        """Direct registration (simulation, tests). Production goes through `load()` and files."""
        if len(irk) != 16:
            raise ValueError("16-byte IRK expected")
        self.devices[name] = {"subject": subject, "enabled": True, "reason": None}
        self._keys = [(n, k) for n, k in self._keys if n != name] + [(name, irk)]
        self._cache = {}

    @property
    def enabled(self) -> list[str]:
        return [n for n, _ in self._keys]

    def subject_of(self, name: str) -> str | None:
        return (self.devices.get(name) or {}).get("subject") or None

    def resolve(self, addr: bytes, now: float | None = None) -> str | None:
        """Device name, or None. Positive AND negative cache for the lifetime of an RPA."""
        now = self.clock() if now is None else now
        if not is_rpa(addr):
            self._bump("non_rpa")
            return None
        hit = self._cache.get(addr)
        if hit and now - hit[1] < RPA_CACHE_TTL_S:
            self._bump("cache_hit")
            return hit[0]
        found = next((name for name, irk in self._keys if ah(irk, addr[:3]) == addr[3:]), None)
        if len(self._cache) >= RPA_CACHE_MAX:
            self._cache = {k: v for k, v in self._cache.items() if now - v[1] < RPA_CACHE_TTL_S}
            if len(self._cache) >= RPA_CACHE_MAX:
                self._cache.clear()
        self._cache[addr] = (found, now)
        self._bump("resolved" if found else "unresolved")
        return found

    def view(self) -> dict:
        """For a status endpoint: never an IRK, never an address."""
        return {n: dict(d) for n, d in self.devices.items()}
