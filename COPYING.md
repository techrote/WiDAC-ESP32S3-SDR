# Source rights and external dependencies

This is a mixed-license research record. It has no blanket license that replaces
the licenses of its components.

* Original protocol, portable audio core, TX probes and host support copied from
  `techrote/cyd-diviner` retain that repository's MIT terms and copyright notice
  in [LICENSES/Diviner-MIT.txt](LICENSES/Diviner-MIT.txt). That original license
  also mentions application fonts/libraries that are not copied here.
* The S3 receiver includes GPL-3.0 ESPARGOS/esp-sdr source and an adapter marked
  `GPL-3.0-or-later`. Treat the receiver application and derived source as GPL
  code. Its exact upstream license is retained at
  [experiments/sdr-metal/rx/vendor/esp-sdr/LICENSE](experiments/sdr-metal/rx/vendor/esp-sdr/LICENSE),
  with file hashes and the local read-only diagnostic change in
  [PROVENANCE.json](experiments/sdr-metal/rx/vendor/esp-sdr/PROVENANCE.json).
* The original continuous-IQ receiver is prepared from upstream
  [ESPARGOS/esp-sdr at 3ab3b65bb62f2d9427ee33c2c3b627427e729294](https://github.com/ESPARGOS/esp-sdr/tree/3ab3b65bb62f2d9427ee33c2c3b627427e729294).
  `prepare_rx.py` copies its license and records edits; it does not fetch, build
  or flash implicitly. Its `esp-dsp` dependency is pinned to
  `a53a0756833c045311ea1d79a2badf495cdfde4c` and retains upstream Apache-2.0 terms.
* ESP-IDF is an external dependency, pinned to
  `b774170ff46c393eeb5e495ea37936038d3f4f4f` (5.5.5). Its Apache-2.0 source and
  separately licensed vendor binary components remain governed by their own
  upstream notices. No SDK, toolchain, ROM ELF or vendor binary is bundled.
* No implementation from a reviewed ESP32SDR project without a source license
  was copied into the greenfield protocol.

The source manifest identifies every imported original file. New lab notes and
record-maintenance tools do not change the rights of copied code. Keep all
notices and provenance when distributing derivatives; receiver and transmitter
are separate build targets.
