#!/usr/bin/env python3
"""Compare trial-scoped source/sink Wi-Fi Feature snapshots."""

from __future__ import annotations

import argparse
import json
import re
from pathlib import Path
from typing import Any


def last_wifi_state(path: Path) -> dict[str, Any] | None:
    if not path.is_file():
        return None
    latest = None
    with path.open("r", encoding="utf-8-sig") as stream:
        for line in stream:
            try:
                value = json.loads(line)
            except json.JSONDecodeError:
                continue
            if isinstance(value, dict) and value.get("eventType") == "wifi_state":
                latest = value
    return latest


def evaluate(source: dict[str, Any] | None, sink: dict[str, Any] | None) -> dict[str, Any]:
    if source is None or sink is None:
        return {
            "outcome": "INCONCLUSIVE",
            "reason": "Source or Sink Wi-Fi state sample unavailable.",
        }

    pseudonym_is_valid = lambda value: isinstance(value, str) and re.fullmatch(r"[0-9A-F]{16}", value) is not None
    required = {
        "source role": isinstance(source.get("role"), str) and bool(source["role"]),
        "sink role": isinstance(sink.get("role"), str) and bool(sink["role"]),
        "source mode field": isinstance(source.get("mode"), str),
        "sink mode field": isinstance(sink.get("mode"), str),
        "source channel field": isinstance(source.get("channel"), int),
        "sink channel field": isinstance(sink.get("channel"), int),
        "source link state": isinstance(source.get("linkUp"), bool),
        "sink link state": isinstance(sink.get("linkUp"), bool),
        "source IP validity flag": isinstance(source.get("localIpValid"), bool),
        "sink IP validity flag": isinstance(sink.get("localIpValid"), bool),
        "source socket state": isinstance(source.get("socketReady"), bool),
        "sink socket state": isinstance(sink.get("socketReady"), bool),
        "source BSSID validity flag": isinstance(source.get("bssidHashValid"), bool),
        "sink BSSID validity flag": isinstance(sink.get("bssidHashValid"), bool),
        "source station validity flag": isinstance(source.get("stationHashValid"), bool),
        "sink station validity flag": isinstance(sink.get("stationHashValid"), bool),
        "source peer validity flag": isinstance(source.get("peerIpv4Valid"), bool),
        "sink peer validity flag": isinstance(sink.get("peerIpv4Valid"), bool),
        "source local port field": isinstance(source.get("localUdpPort"), int),
        "sink local port field": isinstance(sink.get("localUdpPort"), int),
        "source peer port field": isinstance(source.get("peerUdpPort"), int),
        "sink peer port field": isinstance(sink.get("peerUdpPort"), int),
        "source local IP field": "localIpv4" in source,
        "sink local IP field": "localIpv4" in sink,
        "source peer IP field": "peerIpv4" in source,
        "sink peer IP field": "peerIpv4" in sink,
    }
    if source.get("bssidHashValid") is True:
        required["source AP pseudonym"] = pseudonym_is_valid(source.get("apBssidPseudonym"))
    if sink.get("bssidHashValid") is True:
        required["sink AP pseudonym"] = pseudonym_is_valid(sink.get("apBssidPseudonym"))
    if source.get("stationHashValid") is True:
        required["source station pseudonym"] = pseudonym_is_valid(source.get("stationMacPseudonym"))
    if sink.get("stationHashValid") is True:
        required["sink station pseudonym"] = pseudonym_is_valid(sink.get("stationMacPseudonym"))
    if source.get("localIpValid") is True:
        required["source local IP"] = isinstance(source.get("localIpv4"), str) and bool(source["localIpv4"])
    if sink.get("localIpValid") is True:
        required["sink local IP"] = isinstance(sink.get("localIpv4"), str) and bool(sink["localIpv4"])
    if source.get("peerIpv4Valid") is True:
        required["source peer IP"] = isinstance(source.get("peerIpv4"), str) and bool(source["peerIpv4"])
    if sink.get("peerIpv4Valid") is True:
        required["sink peer IP"] = isinstance(sink.get("peerIpv4"), str) and bool(sink["peerIpv4"])
    missing = [name for name, valid in required.items() if not valid]
    if missing:
        return {
            "outcome": "INCONCLUSIVE",
            "reason": "Required source/sink Wi-Fi telemetry is unavailable.",
            "missingFields": missing,
            "pseudonymScope": "One ephemeral trial salt shared by Source and Sink probes; salt omitted from evidence.",
        }

    checks = {
        "rolesCorrect": source["role"] == "source" and sink["role"] == "sink",
        "rolesAndModesCorrect": source.get("mode") == "ap" and sink.get("mode") == "station",
        "channelsConfigured": source["channel"] > 0 and sink["channel"] > 0,
        "sameChannel": source["channel"] == sink["channel"],
        "linksUp": source["linkUp"] and sink["linkUp"],
        "sameApBssid": source["bssidHashValid"] and sink["bssidHashValid"] and
            source.get("apBssidPseudonym") == sink.get("apBssidPseudonym"),
        "txPeerMatchesSinkStation": source["stationHashValid"] and sink["stationHashValid"] and
            source.get("stationMacPseudonym") == sink.get("stationMacPseudonym"),
        "socketsReady": source["socketReady"] and sink["socketReady"],
        "ipTuplesValid": source["localIpValid"] and sink["localIpValid"] and
            source["peerIpv4Valid"] and sink["peerIpv4Valid"],
        "udpPortsConfigured": source["localUdpPort"] > 0 and sink["localUdpPort"] > 0 and
            source["peerUdpPort"] > 0 and sink["peerUdpPort"] > 0,
        "sourceDestinationMatchesSinkBind":
            source["peerIpv4"] == sink["localIpv4"] and source["peerUdpPort"] == sink["localUdpPort"],
        "sinkObservedSourceTuple":
            sink["peerIpv4"] == source["localIpv4"] and sink["peerUdpPort"] == source["localUdpPort"],
    }
    return {
        "outcome": "PASS" if all(checks.values()) else "FAIL",
        **checks,
        "pseudonymScope": "One ephemeral trial salt shared by Source and Sink probes; salt omitted from evidence.",
        "interpretation": "MAC values are 32-bit device-side hashes pseudonymized within this trial. Correlation is not cryptographic peer authentication.",
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--sink", type=Path, required=True)
    args = parser.parse_args()
    result = evaluate(last_wifi_state(args.source), last_wifi_state(args.sink))
    print(json.dumps(result, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
