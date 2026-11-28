# WiDAC ESP32-S3 SDR

**Experimental research · Draft / HOLD.** This records work on a greenfield
multichannel audio transport using ESP32 radio hardware, alongside a tiny
packetized PCM comparison. The current demonstrations are finite transmit
stimuli, native IQ snapshots and host reconstruction. Continuous live audio and
sample-to-analog latency have not been demonstrated.

The work began in the [Diviner performance characterisation](https://github.com/techrote/cyd-diviner/pull/7).
This repository gives the SDR prototypes their own source and lab record;
Diviner's existing application stays in its original repository.

| Start here | Purpose |
| --- | --- |
| [Prototype inventory](docs/PROTOTYPES.md) | What is implemented, where it runs, and its limitations |
| [Physical measurements](docs/MEASUREMENTS.md) | Actual RF observations, acquisition failures and position comparison |
| [Fan-assisted repeat](docs/FAN-REPEAT.md) | Separate six-window outcome and temperature/placement limits |
| [Lab notebook](docs/LAB-NOTEBOOK.md) | Source/image cohorts, decisions and active follow-up work |
| [Build and host checks](docs/BUILD.md) | Reproduce source/model checks without opening devices |
| [Research directions](docs/RESEARCH-DIRECTIONS.md) | DSP roundtrips, audio/control, video and deliberately imperfect one-bit audio |
| [Evidence index](evidence/README.md) | Structured results and original raw archive checksums |
| [Source provenance](provenance/source-snapshot.json) | Original commit, Git blob and SHA256 for every imported file |
| [Licensing](COPYING.md) | MIT source, GPL receiver code and pinned external dependencies |

The original protocol uses OOK training/sync/header followed by deliberately
unchecked sigma-delta payload bits. The isolated S3 probes remove Diviner's UI,
DSP and application workload from the RF experiment. They still use explicitly
pinned SDK PHY initialization and calibration support; they do not establish
arbitrary-IQ transmit capability or the radio's ultimate bandwidth.

Physical results retain their **original Diviner source commits and exact image
hashes**. A new WiDAC source commit does not identify firmware used for an old
measurement. The current 122-file source snapshot comes from Diviner commit
`e8b4c8a9f5073db86706f9cebbaefb0476549ef6`, including the fast rational-clock TX,
source-buffer integrity checks and native-IQ host demodulator. Its separately
approved physical follow-up is closed: 78 finite TX windows and 18 receiver-only
windows on two independent receivers. The newer measured outcomes and original
cohorts have separate image, analysis and archive identities. See the cohort
table before comparing code with measurements.

The later fan-assisted high-rate repeat is also closed and separately pinned to
publication `771064d419c4391f8252a31107606f4a801e8186`. It changes the observed
8.832 Mbaud header outcome on one receiver, with substantial conditional payload
errors. The earlier results stay intact; airflow, geometry and thermal history
were not independently controlled.

## Development and qualification

The frozen research origin is preserved in Git commit
`d14b172dc0c1e7890b92fce5e4be012612f34ed5`. Active WiDAC source may evolve
without rewriting that origin. The [build and record-maintenance guide](docs/BUILD.md)
describes independent CI, append-only evidence and offline archive verification.
All build artifacts are experimental, build-only and not authorized for
hardware use by CI. Physical execution requires separate owner authorization.
