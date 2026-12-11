#!/usr/bin/env python3
"""Compile the production UAC C source against deterministic host endpoints."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    parser.add_argument('--disable-leak-check', action='store_true',
                        help='Use only where ptrace prevents LeakSanitizer; recorded in receipt')
    args = parser.parse_args()
    root = Path(__file__).resolve().parent
    component = root.parent / 'firmware/components/usb_device_uac'
    compiler = os.environ.get('CC', 'gcc')
    flags = ['-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
             '-Wno-unused-parameter', '-Wno-unused-variable', '-Wno-sign-compare']
    if args.sanitize:
        flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer',
                  '-fno-sanitize-recover=all']
    cases = []
    run_env = os.environ.copy()
    if args.disable_leak_check:
        run_env['ASAN_OPTIONS'] = 'detect_leaks=0'
    with tempfile.TemporaryDirectory(prefix='widac-mic-') as tmp:
        for name, epoch, demand, prefill, centered, speaker, hybrid in [
                ('original', 0, 0, 1, 0, 0, 0),
                ('r27-no-prefill', 0, 0, 0, 0, 0, 0),
                ('lifecycle', 1, 0, 1, 0, 0, 0),
                ('usb-demand', 1, 1, 1, 0, 0, 0),
                ('usb-demand-r27', 1, 1, 0, 0, 0, 0),
                ('usb-demand-centered', 1, 1, 1, 1, 0, 0),
                ('usb-demand-centered-r27', 1, 1, 0, 1, 0, 0),
                ('speaker-owned', 0, 0, 1, 0, 1, 0),
                ('duplex-owned', 1, 1, 1, 1, 1, 0),
                ('usb-demand-hybrid', 1, 1, 1, 1, 0, 1)]:
            exe = Path(tmp) / (name + ('.exe' if os.name == 'nt' else ''))
            command = [compiler, *flags, f'-DWIDAC_UAC_MIC_EPOCH={epoch}',
                       f'-DWIDAC_UAC_MIC_DEMAND={demand}',
                       f'-DWIDAC_UAC_MIC_CENTERED={centered}',
                       f'-DWIDAC_UAC_SPK_HANDOFF={speaker}',
                       f'-DWIDAC_UAC_MIC_HYBRID={hybrid}',
                       f'-DCONFIG_UAC_MIC_PREFILL_ON_START={prefill}',
                       '-I' + str(root / 'firmware-stubs'),
                       '-I' + str(component / 'include'), str(root / 'firmware_mic_test.c'),
                       '-o', str(exe)]
            subprocess.run(command, check=True, capture_output=True, text=True)
            run = subprocess.run([str(exe)], capture_output=True, text=True, env=run_env)
            if run.returncode:
                raise RuntimeError(f'{name} exited {run.returncode}: {run.stderr} {run.stdout}')
            result = json.loads(run.stdout.strip().splitlines()[-1])
            expected = dict(epoch=epoch, demand=demand, prefill=prefill,
                            centered=centered, speaker_owned=speaker, hybrid=hybrid)
            if any(result.get(key) != value for key, value in expected.items()):
                raise RuntimeError(f'{name}: fixture compiled behavior mismatch: {result}, expected {expected}')
            result.update(profile=name, executable_sha256=digest(exe), flags=flags,
                          verified_compile_definitions=expected)
            cases.append(result)
        for mode, name in [(0, 'packet-recovery'), (1, 'packet-recovery-hold'),
                           (2, 'packet-recovery-guarded')]:
            exe = Path(tmp) / (name + ('.exe' if os.name == 'nt' else ''))
            command = [compiler, *flags, '-I' + str(root.parent / 'protocol'),
                       f'-DWIDAC_PACKET_RECOVERY_TEST_MODE={mode}',
                       str(root / 'firmware_packet_recovery_test.c'),
                       str(root.parent / 'protocol/widac_audio_recovery.c'),
                       '-lm', '-o', str(exe)]
            subprocess.run(command, check=True, capture_output=True, text=True)
            run = subprocess.run([str(exe)], capture_output=True, text=True, env=run_env)
            if run.returncode:
                raise RuntimeError(f'{name} exited {run.returncode}: {run.stderr} {run.stdout}')
            result = json.loads(run.stdout.strip().splitlines()[-1])
            if result.get('recovery_mode') != mode:
                raise RuntimeError(f'{name}: fixture did not exercise requested recovery mode {mode}: {result}')
            result.update(profile=name, executable_sha256=digest(exe), flags=flags,
                          verified_compile_definitions={'WIDAC_PACKET_RECOVERY_TEST_MODE': mode})
            cases.append(result)
    sources = [component / 'usb_device_uac.c', component / 'include/usb_device_uac.h',
               component / 'include/widac_mic_service.h', component / 'include/widac_spk_service.h',
               root / 'firmware_mic_test.c']
    sources += sorted((root / 'firmware-stubs').rglob('*.h'))
    sources += [root / 'firmware_packet_recovery_test.c',
                root.parent / 'firmware/main/widac_packet_recovery.h',
                root.parent / 'protocol/widac_audio_recovery.h',
                root.parent / 'protocol/widac_audio_recovery.c']
    receipt = {'schema': 'widac-production-uac-host-fixture-v1',
               'compiler': subprocess.check_output([compiler, '--version'], text=True).splitlines()[0],
               'source_sha256': {str(p.relative_to(root.parent)): digest(p) for p in sources},
               'cases': cases, 'assertions': sum(c['assertions'] for c in cases),
               'scope': 'Exact production UAC adapter with deterministic FIFO and scheduler test doubles',
               'negative_baseline': 'Original paths overwrite unconsumed microphone blocks, publish stale callbacks and discard partial-write suffixes in injected schedules; those findings remain expected negative behavior.',
               'physical_or_usb_bus_qualification': False,
               'leak_sanitizer': 'disabled by explicit option' if args.disable_leak_check else 'default'}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(receipt, indent=2) + '\n')
    print(json.dumps({'cases': len(cases), 'assertions': receipt['assertions'], 'output': str(args.output)}))


if __name__ == '__main__':
    main()
