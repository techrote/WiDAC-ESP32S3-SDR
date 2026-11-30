from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from wifi_feature_correlation import evaluate, last_wifi_state  # noqa: E402


def paired_states() -> tuple[dict, dict]:
    source = {
        "role": "source", "mode": "ap", "channel": 13,
        "bssidHashValid": True, "apBssidPseudonym": "A1" * 8,
        "stationHashValid": True, "stationMacPseudonym": "B2" * 8,
        "linkUp": True, "socketReady": True, "localIpValid": True,
        "peerIpv4Valid": True, "localIpv4": "192.168.4.1",
        "localUdpPort": 49152, "peerIpv4Valid": True, "peerIpv4": "192.168.4.2",
        "peerUdpPort": 49000,
    }
    sink = {
        "role": "sink", "mode": "station", "channel": 13,
        "bssidHashValid": True, "apBssidPseudonym": "A1" * 8,
        "stationHashValid": True, "stationMacPseudonym": "B2" * 8,
        "linkUp": True, "socketReady": True, "localIpValid": True,
        "peerIpv4Valid": True, "localIpv4": "192.168.4.2",
        "localUdpPort": 49000, "peerIpv4Valid": True, "peerIpv4": "192.168.4.1",
        "peerUdpPort": 49152,
    }
    return source, sink


class WifiFeatureCorrelationTests(unittest.TestCase):
    def test_matching_pair_and_address_tuples_pass(self) -> None:
        source, sink = paired_states()
        result = evaluate(source, sink)
        self.assertEqual(result["outcome"], "PASS")
        self.assertTrue(result["sameApBssid"])
        self.assertTrue(result["txPeerMatchesSinkStation"])
        self.assertTrue(result["sourceDestinationMatchesSinkBind"])
        self.assertTrue(result["sinkObservedSourceTuple"])

    def test_measured_absent_station_during_startup_is_a_failure(self) -> None:
        source, sink = paired_states()
        source["stationHashValid"] = False
        source["stationMacPseudonym"] = None
        result = evaluate(source, sink)
        self.assertEqual(result["outcome"], "FAIL")
        self.assertFalse(result["txPeerMatchesSinkStation"])

    def test_missing_pseudonym_data_is_inconclusive(self) -> None:
        source, sink = paired_states()
        source["stationMacPseudonym"] = None
        result = evaluate(source, sink)
        self.assertEqual(result["outcome"], "INCONCLUSIVE")
        self.assertIn("source station pseudonym", result["missingFields"])

    def test_reported_socket_not_ready_is_a_failure(self) -> None:
        source, sink = paired_states()
        sink["socketReady"] = False
        result = evaluate(source, sink)
        self.assertEqual(result["outcome"], "FAIL")
        self.assertFalse(result["socketsReady"])

    def test_missing_required_tuple_field_is_inconclusive(self) -> None:
        source, sink = paired_states()
        sink.pop("localIpv4")
        result = evaluate(source, sink)
        self.assertEqual(result["outcome"], "INCONCLUSIVE")
        self.assertIn("sink local IP field", result["missingFields"])

    def test_valid_but_mismatched_peer_fails(self) -> None:
        source, sink = paired_states()
        sink["stationMacPseudonym"] = "C3" * 8
        result = evaluate(source, sink)
        self.assertEqual(result["outcome"], "FAIL")
        self.assertFalse(result["txPeerMatchesSinkStation"])

    def test_valid_but_mismatched_socket_tuple_fails(self) -> None:
        source, sink = paired_states()
        source["peerUdpPort"] = 49001
        result = evaluate(source, sink)
        self.assertEqual(result["outcome"], "FAIL")
        self.assertFalse(result["sourceDestinationMatchesSinkBind"])

    def test_measured_wrong_role_fails_instead_of_becoming_missing_data(self) -> None:
        source, sink = paired_states()
        source["role"] = "sink"
        result = evaluate(source, sink)
        self.assertEqual(result["outcome"], "FAIL")
        self.assertFalse(result["rolesCorrect"])

    def test_last_wifi_state_ignores_malformed_and_non_state_lines(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "feature.jsonl"
            path.write_text(
                '{"eventType":"wifi_state","channel":11}\n'
                'not-json\n'
                '{"eventType":"wifi_feature_read_error"}\n'
                '{"eventType":"wifi_state","channel":13}\n',
                encoding="utf-8",
            )
            self.assertEqual(last_wifi_state(path)["channel"], 13)


if __name__ == "__main__":
    unittest.main()
