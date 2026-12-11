# USB microphone service audit — experimental

## Pinned call chain

The checked WiDAC component lock selects Espressif TinyUSB 0.19.0~3.
The R27 build receipt identifies its commit as
`ab4a1817907ed865b10a712b5e03e5e0a9902df5`.
At that exact source, [dcd_event_handler in usbd.c](https://github.com/espressif/tinyusb/blob/ab4a1817907ed865b10a712b5e03e5e0a9902df5/src/device/usbd.c)
calls the class transfer ISR directly.
The [audio class](https://github.com/espressif/tinyusb/blob/ab4a1817907ed865b10a712b5e03e5e0a9902df5/src/class/audio/audio_device.c)
handles the isochronous IN path in audiod_xfer_isr, which reaches
tud_audio_tx_done_isr through audiod_tx_xfer_isr. This callback can execute in
DWC2 interrupt context. Its name is significant.

An earlier local reconstruction incorrectly described that callback as a USB
task callback. That claim was corrected before physical qualification. The
initial host fixture did not model interrupt context; its scoped passes could
not detect the mistake. The strengthened fixture enters explicit interrupt
context and rejects task-only notification use there.

## Experimental implementation

Epoch-enabled component paths choose task or ISR critical-section forms using
xPortInIsrContext. notify_audio_task chooses vTaskNotifyGiveFromISR with the
higher-priority wake convention inside an interrupt, and xTaskNotifyGive in a
task. The original reference path keeps its historical behavior.

Microphone endpoint callbacks only move a bounded pending block, update bounded
handoff state and request work. They execute no DSP, heap allocation, application
input callback or blocking task mutex. The application capture callback is called
from usb_mic_task. The advanced DSP ring mutex therefore remains task-only.

Demand mode creates PCM only when the IN FIFO has capacity for the next fixed
480-frame block and the previous block is fully accepted. Partial accepts retain
their byte suffix. Epoch mode rejects callbacks whose USB or source generation
changed during production, and discards old pending PCM before FIFO enqueue.
Already enqueued endpoint/host data is outside that handoff fence.

## Evidence and limits

The production fixture compiles the same usb_device_uac.c against deterministic
IDF/TinyUSB test doubles. It checks original prefill, independent no-prefill,
generation rejection, overwrite protection, partial-write retention, and
interrupt-safe notifications. It does not reproduce USB scheduling, hardware
interrupt preemption, endpoint ACKs or host buffering.

Hosted target compilation proves use of the actual pinned SDK APIs. Physical
tests must still measure callback and critical-section duration, HID coexistence,
suspend/resume, attach/detach and unchanged full-window startup acceptance.
No board, radio or serial port was accessed by this audit.

## Concurrent source-epoch boundary

The source generation belongs to another core. Epoch-enabled enqueue checks it
both before and after the bounded FIFO write. A change during that write is
recorded in cross_epoch_queued_bytes, a subset of queued_bytes. These accepted
bytes are not relabeled as retracted or successfully delivered current-session
PCM. Pending suffixes are discarded under the new epoch. The strengthened
fixture injects precisely this crossing and requires both the adverse accepted
byte count and the new epoch. This is an observed limitation of snapshot fences;
physical lifecycle acceptance must include it in addition to pre-publication
rejections and existing endpoint/host queues.

## Separately selectable centered demand

The pinned audio class adjusts 48 kHz IN packets between 47, 48 and 49 stereo
frames. Its FIFO setpoint is half of 4,312 bytes; correction events have a
10-packet blackout. Capacity-only refill can hold occupancy above this setpoint,
inducing a persistent excess demand even when device clocks otherwise match.
That mechanism must be compared with the ASRC correction range.

The independent usb-demand-centered profile retains all usb-demand features
and adds only a refill low-water policy. For the unchanged 1,920-byte callback
and 192 bytes per millisecond, production requires FIFO occupancy at or below
1,292 bytes, in addition to enough free space. The shared production helper
computes depth/2 - block/2 + bytes_per_ms/2 with bounds checks. It adds no buffer
and preserves default microphone prefill. Capacity-only behavior remains an
explicit comparison. Integrated profiles are unchanged pending comparative
qualification. Packet-count control, scheduler delay and callback processing
must be measured together; a low-water policy alone is not physical continuity.

## Packetizer underfilled-transfer boundary

At the same pinned source, audiod_tx_packet_size can select the nominal
192 bytes with only 188 bytes in the FIFO while its correction blackout is
nonzero. The linear-buffer path calls tu_fifo_read_n without using its returned
count, then schedules the selected transfer length. This is a source-confirmed
possible suffix-underfill path, not a measured host event. A coupled model must
record the unavailable/stale-unknown suffix separately from a zero-size USB
transfer, deliberate PCM zero, packet concealment and WASAPI discontinuity.

The blackout is a static local variable. Empty FIFO returns do not decrement
or clear it; a source epoch or USB stream toggle does not directly reset it.
The new adapter does not patch this pinned class behavior. Any eventual driver
correction needs a separate fixture, target build and physical comparison.

## Optional speaker ownership

The original component uses one speaker buffer: the audio OUT ISR fills it and
sets spk_data_size, while usb_spk_task calls output_cb on the same memory and
then unconditionally clears spk_data_size. An IRQ during that callback can both
change PCM being read and have its new size cleared by the previous consumer.
The production fixture now injects that schedule and retains it as an expected
negative for original builds.

WIDAC_SPK_HANDOFF is a separate off-by-default build option. It partitions the
existing 4,312-byte speaker buffer into two 2,156-byte slots; no additional PCM
buffer is allocated. Each slot is free, ready or held by a task callback. The
ISR only fills a free slot, never one being read. A full pair leaves the data
in the existing TinyUSB FIFO and increments backpressure_events. That is
pressure observation, not a fabricated loss count. The speaker task consumes
at most two slots per wake; callbacks run outside the critical section.

USB lifecycle changes discard ready slots, while an in-flight slot remains
immutable until its callback returns. cross_epoch_callback_bytes records that
adverse offered-byte boundary; it does not pretend the application callback
was retracted. callback_offered_bytes is not physical delivery. A bounded
snapshot API exposes drained/offered/discarded bytes, pressure/oversize/error
counts and cross-epoch callback bytes without changing HID layouts.

This option also enables task/ISR-correct lock and notification forms even
without microphone epoch mode. The fixture tests IRQ during output_cb,
third-block backpressure and later drain, source-buffer bounds, pending discard,
and suspend/resume during output_cb. It does not execute DWC2 or validate FIFO
overflow under sustained target scheduling pressure. Original allocation and
behavior remain independently selectable.

## Bounded hybrid recovery experiment

usb-demand-hybrid adds only an optional recovery window to centered demand.
At each actual endpoint callback after enqueue, it observes whether the stream
is active, no PCM is pending, and the centered policy requests a block. A
continuous unmet request lasting at least 3 ms permits capacity refill for
250 ms. Each need episode can trigger once. Clearing the need allows a later
episode; USB or source-epoch reset cancels the window. The FIFO size and original
prefill are unchanged. This does not preemptively solve an unforeseen stall.

The shared widac_mic_recovery_window helper uses bounded state and uint64
modular timing, with backward-clock reset. The exact production component and
native fixture test threshold/expiry, non-retriggering, wrap, generation reset
and a capacity-eligible block that centered-only service would hold. An optional
snapshot getter exposes activations and resets without new HID reports.

The trigger measures producer starvation while endpoint callbacks continue.
It is deliberately different from an abstract model that skips the component
handoff while independently consuming endpoint PCM. A real DWC2 interruption
also changes packet scheduling; such a model is not hardware execution.
The experiment may add transient FIFO latency and ASRC disturbance. Matched
isolated and clustered microphone-task stalls must establish its trade-off
before selection. Existing centered profiles keep the option off.

## First-activation format publication

The original set-interface callback marks a stream active and calls the
application's stream-state hook before assigning bytes_per_ms. Because the
device structure begins zeroed, the first active notification exposes a zero
format length. The native production fixture observes this ordering directly;
it does not claim a particular DWC2 interleaving occurred on hardware.

Epoch-enabled microphone and owned-speaker paths now publish resolution and
bytes_per_ms under their handoff lock before marking the stream active.
Legacy paths retain their original order as a negative control. The fixture
requires each corrected first notification to observe 192 bytes/ms, while
original paths still expose zero at that point. This is coherent configuration
publication; the original FIFO prefill and strict startup acceptance are
unchanged. Actual first endpoint/sample timing remains physical qualification.


## Source-epoch FIFO discard investigation: deferred

The pending-block generation fence deliberately does not clear PCM already in
the TinyUSB IN software FIFO. The coupled source-restart experiment recorded
preceding-epoch FIFO frames after the pending fence; that is a modeled queue
observation, not a measured recording. Do not label a fenced callback as proof
that the entire USB/host path contains only current-session PCM.

At the pinned audio_device.c, tud_audio_n_clear_ep_in_ff calls tu_fifo_clear.
The [pinned FIFO implementation](https://github.com/espressif/tinyusb/blob/ab4a1817907ed865b10a712b5e03e5e0a9902df5/src/common/tusb_fifo.c)
resets both rd_idx and wr_idx, locking optional read/write mutexes first. The
pinned audio class installs neither mutex, so this particular API is nonblocking
for its statically initialized audio FIFOs. That alone does not establish safe
concurrent ownership: the documented single-reader/single-writer independence
of normal FIFO operations does not make a two-index clear independent.

DWC2 defaults to the linear-buffer audio path. audiod_tx_xfer_isr first reads
software PCM, submits a new transfer, and only then calls the component's
completion callback. Clearing from that callback cannot retract the just-loaded
0-to-49-frame full-speed packet or any earlier host buffer. Its n_bytes_sent
argument describes the preceding completed transfer, so it is not an exact
count of the newly queued crossing. An implementation would have to retain an
explicit unknown/already-scheduled category rather than invent a delivered or
retracted frame count.

The component lock protects pending publication and ordinary FIFO enqueue, but
not the class's preceding linear read, alternate-setting/reset FIFO clears, or
the existing task-side initial prefill loop. The class schedules its first
zero-length transfer before invoking the component's set-interface callback.
A direct new clear in mic_refresh_epoch, including the producer-task invocation,
would therefore add an unproven second FIFO-index owner. A post-submit-only
clear is more narrowly scoped but still requires a verified class/lifecycle
ownership contract and serialized startup prefill. The present native UAC
fixture substitutes the FIFO/class boundary and cannot prove that contract.

No source-epoch FIFO clear has been enabled. A bounded follow-up should add an
opt-in pinned class-consumer hook before its next FIFO read, test the actual
class with task/IRQ/reset interleavings, preserve the original 539-frame initial
prefill, and account separately for software-discarded bytes and already-queued
hardware/host audio. It must then receive a target build and physical source
restart comparison. Existing references, pending-fence counters, HID layouts
and startup criteria remain unchanged.
