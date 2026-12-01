#!/usr/bin/env python3
"""Apply pinned WiDAC HID-IN diagnostics to the locked Espressif TinyUSB source."""

from __future__ import annotations

import argparse
import hashlib
import json
import re
from pathlib import Path


EXPECTED_COMPONENT_VERSION = "0.19.0~3"
EXPECTED_COMPONENT_COMMIT = "ab4a1817907ed865b10a712b5e03e5e0a9902df5"
EXPECTED_BASE_HASHES = {
    "dcd_dwc2.c": "B02378EE5B90F4EB00FEE6289AB7531432E7E41B91E618C0319890B03B9FB25F",
    "usbd.c": "DBAE656D1A0E034C0553490E7C30473BAEA16999F40B7468277B5FC832D50740",
}
EXPECTED_PATCHED_HASHES = {
    "dcd_dwc2.c": "29F669E62171E600261C8425253519FEA42E4BB5897D2E7F8D623E9D4ECE074F",
    "usbd.c": "7D13B9E4C5F03B976D7FC6F8EFB0C4FD5A372CB798CE7F26089AFC7B1DA0CFE2",
}


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest().upper()


def replace_once(source: str, old: str, new: str, *, count: int = 1) -> str:
    actual = source.count(old)
    if actual != count:
        raise ValueError(f"Expected {count} patch anchor(s), found {actual}: {old[:100]!r}")
    return source.replace(old, new, count)


def patch_dcd(source: str) -> str:
    anchor = "#define XFER_CTL_BASE(_ep, _dir) (&xfer_status[_ep][_dir])\n\n"
    diagnostic_block = """/* WiDAC diagnostic counters for the composite HID IN endpoint (0x83). */
static volatile uint32_t s_widac_ep83_dcd_complete_count;

_Static_assert(__atomic_always_lock_free(sizeof(uint32_t), 0),
               "WiDAC DWC2 diagnostics require lock-free 32-bit atomics");

void widac_dcd_dwc2_hid_in_diag_snapshot(uint32_t* dcd_complete_count) {
  if (dcd_complete_count) {
    *dcd_complete_count = __atomic_load_n(&s_widac_ep83_dcd_complete_count, __ATOMIC_RELAXED);
  }
}

"""
    source = replace_once(source, anchor, anchor + diagnostic_block)
    completion = "      dcd_event_xfer_complete(rhport, epnum | TUSB_DIR_IN_MASK, xfer->total_len, XFER_RESULT_SUCCESS, true);"
    counted_completion = """      if (epnum == 3) {
        __atomic_add_fetch(&s_widac_ep83_dcd_complete_count, 1, __ATOMIC_RELAXED);
      }
""" + completion
    return replace_once(source, completion, counted_completion, count=2)


def patch_usbd(source: str) -> str:
    queue_anchor = "static osal_queue_t _usbd_q;\n"
    diagnostics = """\n/* WiDAC diagnostics distinguish DCD delivery, queue acceptance, and task dispatch. */
static volatile uint32_t s_widac_ep83_event_received_count;
static volatile uint32_t s_widac_ep83_event_queued_count;
static volatile uint32_t s_widac_ep83_event_queue_failed_count;
static volatile uint32_t s_widac_ep83_event_dispatched_count;
static volatile uint32_t s_widac_ep83_last_event_length;
static volatile uint32_t s_widac_ep83_last_event_result;

extern void widac_dcd_dwc2_hid_in_diag_snapshot(uint32_t* dcd_complete_count);

void widac_tinyusb_hid_in_diag_snapshot(uint32_t* dcd_complete_count,
                                        uint32_t* event_received_count,
                                        uint32_t* event_queued_count,
                                        uint32_t* event_queue_failed_count,
                                        uint32_t* event_dispatched_count,
                                        uint32_t* last_event_length,
                                        uint32_t* last_event_result) {
  if (dcd_complete_count) {
    widac_dcd_dwc2_hid_in_diag_snapshot(dcd_complete_count);
  }
  if (event_received_count) {
    *event_received_count = __atomic_load_n(&s_widac_ep83_event_received_count, __ATOMIC_RELAXED);
  }
  if (event_queued_count) {
    *event_queued_count = __atomic_load_n(&s_widac_ep83_event_queued_count, __ATOMIC_RELAXED);
  }
  if (event_queue_failed_count) {
    *event_queue_failed_count = __atomic_load_n(&s_widac_ep83_event_queue_failed_count, __ATOMIC_RELAXED);
  }
  if (event_dispatched_count) {
    *event_dispatched_count = __atomic_load_n(&s_widac_ep83_event_dispatched_count, __ATOMIC_RELAXED);
  }
  if (last_event_length) {
    *last_event_length = __atomic_load_n(&s_widac_ep83_last_event_length, __ATOMIC_RELAXED);
  }
  if (last_event_result) {
    *last_event_result = __atomic_load_n(&s_widac_ep83_last_event_result, __ATOMIC_RELAXED);
  }
}
"""
    source = replace_once(source, queue_anchor, queue_anchor + diagnostics)

    dispatch_anchor = """        uint8_t const ep_dir = tu_edpt_dir(ep_addr);

        TU_LOG_USBD("on EP %02X with %u bytes\\r\\n", ep_addr, (unsigned int) event.xfer_complete.len);"""
    dispatch_replacement = """        uint8_t const ep_dir = tu_edpt_dir(ep_addr);

        if (ep_addr == 0x83) {
          __atomic_add_fetch(&s_widac_ep83_event_dispatched_count, 1, __ATOMIC_RELAXED);
        }

        TU_LOG_USBD("on EP %02X with %u bytes\\r\\n", ep_addr, (unsigned int) event.xfer_complete.len);"""
    source = replace_once(source, dispatch_anchor, dispatch_replacement)

    ingress_anchor = """      uint8_t const ep_dir = tu_edpt_dir(ep_addr);

      send = true;"""
    ingress_replacement = """      uint8_t const ep_dir = tu_edpt_dir(ep_addr);

      if (ep_addr == 0x83) {
        __atomic_add_fetch(&s_widac_ep83_event_received_count, 1, __ATOMIC_RELAXED);
        __atomic_store_n(&s_widac_ep83_last_event_length, event->xfer_complete.len, __ATOMIC_RELAXED);
        __atomic_store_n(&s_widac_ep83_last_event_result, event->xfer_complete.result, __ATOMIC_RELAXED);
      }

      send = true;"""
    source = replace_once(source, ingress_anchor, ingress_replacement)

    queue_call = """  if (send) {
    queue_event(event, in_isr);
  }"""
    counted_queue_call = """  if (send) {
    const bool queued = queue_event(event, in_isr);
    if (queued && event->event_id == DCD_EVENT_XFER_COMPLETE &&
        event->xfer_complete.ep_addr == 0x83) {
      __atomic_add_fetch(&s_widac_ep83_event_queued_count, 1, __ATOMIC_RELAXED);
    } else if (!queued && event->event_id == DCD_EVENT_XFER_COMPLETE &&
               event->xfer_complete.ep_addr == 0x83) {
      __atomic_add_fetch(&s_widac_ep83_event_queue_failed_count, 1, __ATOMIC_RELAXED);
    }
  }"""
    return replace_once(source, queue_call, counted_queue_call)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--component-root", required=True, type=Path)
    parser.add_argument("--lock-path", required=True, type=Path)
    args = parser.parse_args()

    manifest = (args.component_root / "idf_component.yml").read_text(encoding="utf-8")
    lock = args.lock_path.read_text(encoding="utf-8")
    repository = re.search(r"^repository:\s*['\"]?([^\s'\"]+)['\"]?\s*$", manifest, flags=re.MULTILINE)
    version = re.search(r"^version:\s*['\"]?([^\s'\"]+)['\"]?\s*$", manifest, flags=re.MULTILINE)
    commit = re.search(r"^\s+commit_sha:\s*['\"]?([0-9a-f]{40})['\"]?\s*$", manifest, flags=re.MULTILINE)
    if repository is None or repository.group(1) not in {
        "git://github.com/espressif/tinyusb.git",
        "https://github.com/espressif/tinyusb.git",
    }:
        raise SystemExit("The resolved TinyUSB component is not the expected Espressif repository.")
    if version is None or version.group(1) != EXPECTED_COMPONENT_VERSION:
        raise SystemExit("The resolved TinyUSB component manifest has an unexpected version.")
    if commit is None or commit.group(1) != EXPECTED_COMPONENT_COMMIT:
        raise SystemExit("The resolved TinyUSB component manifest has an unexpected commit.")
    if not re.search(r"^\s+version:\s*['\"]?0\.19\.0~3['\"]?\s*$", lock, flags=re.MULTILINE):
        raise SystemExit("dependencies.lock does not pin TinyUSB 0.19.0~3.")

    paths = {
        "dcd_dwc2.c": args.component_root / "src/portable/synopsys/dwc2/dcd_dwc2.c",
        "usbd.c": args.component_root / "src/device/usbd.c",
    }
    transforms = {"dcd_dwc2.c": patch_dcd, "usbd.c": patch_usbd}
    dispositions: dict[str, str] = {}
    for name, path in paths.items():
        raw = path.read_bytes()
        current_hash = sha256(raw)
        if current_hash == EXPECTED_PATCHED_HASHES[name]:
            dispositions[name] = "already-patched"
            continue
        if current_hash != EXPECTED_BASE_HASHES[name]:
            raise SystemExit(
                f"Unexpected {name} SHA-256 {current_hash}; expected the locked source or verified patch."
            )

        newline = "\r\n" if b"\r\n" in raw else "\n"
        source = raw.decode("utf-8").replace("\r\n", "\n")
        patched = transforms[name](source).replace("\n", newline).encode("utf-8")
        patched_hash = sha256(patched)
        if patched_hash != EXPECTED_PATCHED_HASHES[name]:
            raise SystemExit(
                f"Generated {name} SHA-256 {patched_hash} differs from the reviewed patch hash."
            )
        path.write_bytes(patched)
        dispositions[name] = "patched"

    print(json.dumps({
        "schema": "widac-tinyusb-hid-instrumentation-v1",
        "componentVersion": EXPECTED_COMPONENT_VERSION,
        "componentCommit": EXPECTED_COMPONENT_COMMIT,
        "files": {
            name: {"disposition": dispositions[name], "sha256": EXPECTED_PATCHED_HASHES[name]}
            for name in sorted(dispositions)
        },
    }, sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
