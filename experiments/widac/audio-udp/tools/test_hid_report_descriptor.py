from __future__ import annotations

import re
import unittest
from pathlib import Path


def parse_hid_reports(source: str) -> list[tuple[int, str, int, int]]:
    defines = {
        name: int(value)
        for name, value in re.findall(
            r"^\s*#define\s+(HID_REPORT_[A-Z_]+)\s+(\d+)\s*$",
            source,
            flags=re.MULTILINE,
        )
    }
    match = re.search(
        r"static\s+uint8_t\s+const\s+hid_report_desc\[\]\s*=\s*\{(.*?)\};",
        source,
        flags=re.DOTALL,
    )
    if match is None:
        raise ValueError("HID report descriptor array not found")

    body = re.sub(r"//[^\r\n]*", "", match.group(1))
    tokens = [token.strip() for token in body.split(",") if token.strip()]
    data = bytearray()
    for token in tokens:
        if token in defines:
            value = defines[token]
        elif re.fullmatch(r"0x[0-9A-Fa-f]+", token):
            value = int(token, 16)
        else:
            raise ValueError(f"Unsupported HID descriptor token: {token}")
        if not 0 <= value <= 0xFF:
            raise ValueError(f"HID descriptor item value is outside one byte: {token}")
        data.append(value)

    report_id = 0
    report_size = 0
    report_count = 0
    reports: list[tuple[int, str, int, int]] = []
    index = 0
    while index < len(data):
        prefix = data[index]
        index += 1
        if prefix == 0xFE:
            raise ValueError("Long HID items are not supported by this validator")
        size_code = prefix & 0x03
        item_size = 4 if size_code == 3 else size_code
        if index + item_size > len(data):
            raise ValueError("Truncated HID descriptor item")
        value = int.from_bytes(data[index : index + item_size], "little")
        index += item_size
        item_type = (prefix >> 2) & 0x03
        item_tag = (prefix >> 4) & 0x0F

        if item_type == 1:  # Global items
            if item_tag == 7:  # Report Size
                report_size = value
            elif item_tag == 8:  # Report ID
                report_id = value
            elif item_tag == 9:  # Report Count
                report_count = value
        elif item_type == 0:  # Main items
            report_kind = {8: "input", 9: "output", 11: "feature"}.get(item_tag)
            if report_kind is not None:
                reports.append((report_id, report_kind, report_size, report_count))

    return reports


class HidReportDescriptorTests(unittest.TestCase):
    def test_reports_keep_existing_status_and_add_usb_wifi_audio_transport_and_underflow_diagnostics(self) -> None:
        descriptor_path = Path(__file__).parents[1] / "firmware/main/usb_descriptors.c"
        descriptor_source = descriptor_path.read_text(encoding="utf-8")
        reports = parse_hid_reports(descriptor_source)
        self.assertRegex(descriptor_source, r"#define\s+EPNUM_HID_IN\s+0x83\b")
        instrumentation = (
            Path(__file__).parents[1] / "firmware/patch_tinyusb_hid_instrumentation.py"
        ).read_text(encoding="utf-8")
        self.assertIn("event->xfer_complete.ep_addr == 0x83", instrumentation)
        self.assertIn("if (epnum == 3)", instrumentation)
        self.assertEqual(
            reports,
            [
                (1, "output", 8, 8),
                (2, "input", 8, 56),
                (3, "feature", 8, 56),
                (4, "feature", 8, 56),
                (5, "feature", 8, 56),
                (6, "feature", 8, 56),
                (7, "feature", 8, 56),
                (8, "feature", 8, 56),
            ],
        )


if __name__ == "__main__":
    unittest.main()
