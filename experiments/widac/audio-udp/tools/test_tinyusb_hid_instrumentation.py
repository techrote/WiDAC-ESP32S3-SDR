from __future__ import annotations

import importlib.util
import unittest
from pathlib import Path


PATCH_PATH = Path(__file__).parents[1] / "firmware/patch_tinyusb_hid_instrumentation.py"
SPEC = importlib.util.spec_from_file_location("tinyusb_hid_patch", PATCH_PATH)
assert SPEC is not None and SPEC.loader is not None
PATCH = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(PATCH)


class TinyUsbHidInstrumentationTests(unittest.TestCase):
    def test_dcd_counts_only_ep3_in_hardware_completion_sites(self) -> None:
        source = """#define XFER_CTL_BASE(_ep, _dir) (&xfer_status[_ep][_dir])

      dcd_event_xfer_complete(rhport, epnum | TUSB_DIR_IN_MASK, xfer->total_len, XFER_RESULT_SUCCESS, true);
      dcd_event_xfer_complete(rhport, epnum | TUSB_DIR_IN_MASK, xfer->total_len, XFER_RESULT_SUCCESS, true);
"""
        patched = PATCH.patch_dcd(source)
        self.assertEqual(patched.count("__atomic_add_fetch(&s_widac_ep83_dcd_complete_count"), 2)
        self.assertIn("if (epnum == 3)", patched)
        self.assertIn("__atomic_always_lock_free(sizeof(uint32_t), 0)", patched)

    def test_usbd_distinguishes_ingress_queue_failure_and_task_dispatch(self) -> None:
        source = """static osal_queue_t _usbd_q;
        uint8_t const ep_dir = tu_edpt_dir(ep_addr);

        TU_LOG_USBD("on EP %02X with %u bytes\\r\\n", ep_addr, (unsigned int) event.xfer_complete.len);
      uint8_t const ep_dir = tu_edpt_dir(ep_addr);

      send = true;
  if (send) {
    queue_event(event, in_isr);
  }
"""
        patched = PATCH.patch_usbd(source)
        self.assertEqual(patched.count("s_widac_ep83_event_received_count, 1"), 1)
        self.assertEqual(patched.count("s_widac_ep83_event_dispatched_count, 1"), 1)
        self.assertIn("s_widac_ep83_event_queued_count, 1", patched)
        self.assertIn("s_widac_ep83_event_queue_failed_count, 1", patched)
        self.assertIn("event->xfer_complete.len", patched)
        self.assertIn("event->xfer_complete.result", patched)


if __name__ == "__main__":
    unittest.main()
