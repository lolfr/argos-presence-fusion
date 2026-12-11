"""bridge.py — BLE node batches -> proximity evidence for the judge.

The BLE node publishes, every few seconds, the resolvable addresses it heard with
their max RSSI (`lifeos/ble/<node>/adv`, see firmware/ble_node):

    {"n": "living", "adv": [{"a": "70:81:94:0D:FB:AA", "r": -61}, ...]}

This module resolves each address with the IrkRegistry and hands the judge only what
it needs — "device D of subject S was heard by node N at RSSI R at time T". The judge
never sees an address or a key; addresses that resolve to nobody are dropped here.
"""
from __future__ import annotations

from irk import IrkRegistry, parse_addr


def adv_batch_to_views(msg: dict, registry: IrkRegistry, t_ms: int) -> list[tuple[str, str, str, int, int]]:
    """-> [(subject, device, node, rssi, t_ms)] for every address that resolves."""
    node = str(msg.get("n") or "")
    best: dict[str, int] = {}
    for item in msg.get("adv") or []:
        addr = parse_addr(item.get("a"))
        if addr is None:
            continue
        device = registry.resolve(addr, t_ms / 1000)
        if device is None:
            continue
        rssi = int(item.get("r", -127))
        best[device] = max(rssi, best.get(device, -127))
    out = []
    for device, rssi in best.items():
        subject = registry.subject_of(device)
        if subject:
            out.append((subject, device, node, rssi, t_ms))
    return out


def feed_judge(judge, msg: dict, registry: IrkRegistry, t_ms: int) -> int:
    """Push one batch into a Juge. Returns the number of evidence items delivered."""
    views = adv_batch_to_views(msg, registry, t_ms)
    for subject, device, node, rssi, t in views:
        judge.vue_ble(subject, device, node, rssi, t)
    return len(views)
