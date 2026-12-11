#!/usr/bin/env python3
import argparse
import hashlib
import json
import pathlib
import re
import shutil
import subprocess
from elftools.elf.elffile import ELFFile

parser = argparse.ArgumentParser()
parser.add_argument("--build", required=True)
parser.add_argument("--sdk", required=True)
parser.add_argument("--role", choices=("tx", "rx"), required=True)
parser.add_argument("--ap-channel", choices=("1", "6", "11", "13"), default=None)
parser.add_argument(
    "--wifi-country-code",
    choices=("01", "AT", "AU", "BE", "BG", "BR", "CA", "CH", "CN", "CY", "CZ", "DE", "DK",
             "EE", "ES", "FI", "FR", "GB", "GR", "HK", "HR", "HU", "IE", "IN", "IS", "IT",
             "JP", "KR", "LI", "LT", "LU", "LV", "MT", "MX", "NL", "NO", "NZ", "PL", "PT",
             "RO", "SE", "SI", "SK", "TW", "US"),
    default="01",
)
parser.add_argument("--network-tag", default="LINK-24")
args = parser.parse_args()
if not re.fullmatch(r"[A-Z0-9-]{1,26}", args.network_tag):
    parser.error("--network-tag must contain 1 to 26 uppercase letters, digits, or hyphens")
build = pathlib.Path(args.build).resolve()
app = build / "widac_udp_audio.bin"
if not app.is_file():
    raise SystemExit(f"missing firmware image: {app}")
def sha(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()
repo = pathlib.Path(__file__).resolve().parents[4]
specimen = pathlib.Path(__file__).resolve().parents[1]
tree = hashlib.sha256()
generated_parts = {"managed_components", "build", "bin", "obj", "__pycache__"}
for path in sorted(p for p in specimen.rglob("*") if p.is_file()):
    rel = path.relative_to(specimen)
    if generated_parts.intersection(rel.parts) or path.suffix == ".pyc" or path.name in {"sdkconfig", "sdkconfig.old"}:
        continue
    tree.update(rel.as_posix().encode("utf-8") + b"\0")
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1024 * 1024), b""):
            tree.update(block)
specimen_relative = specimen.relative_to(repo).as_posix()
status = subprocess.check_output(
    ["git", "-C", str(repo), "status", "--porcelain", "--untracked-files=all", "--", specimen_relative],
    text=True,
)
toolchain = shutil.which("xtensa-esp-elf-gcc") or shutil.which("xtensa-esp32s3-elf-gcc")
toolchain_version = None
if toolchain:
    toolchain_version = subprocess.check_output([toolchain, "--version"], text=True).splitlines()[0]
def optional_sha(path):
    path = pathlib.Path(path)
    return sha(path) if path.is_file() else None

def sdkconfig_value(path, name):
    path = pathlib.Path(path)
    if not path.is_file():
        return None
    text = path.read_text(encoding="utf-8", errors="replace")
    match = re.search(rf"^CONFIG_{re.escape(name)}=(.*)$", text, flags=re.MULTILINE)
    if match:
        return match.group(1)
    if re.search(rf"^# CONFIG_{re.escape(name)} is not set$", text, flags=re.MULTILINE):
        return "n"
    return None

def source_hid_report_descriptor(path):
    source = path.read_text(encoding="utf-8")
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
        raise SystemExit("HID report descriptor array was not found in source.")
    body = re.sub(r"//[^\r\n]*", "", match.group(1))
    values = []
    for token in (item.strip() for item in body.split(",") if item.strip()):
        if token in defines:
            value = defines[token]
        elif re.fullmatch(r"0x[0-9A-Fa-f]+", token):
            value = int(token, 16)
        else:
            raise SystemExit(f"Unsupported HID descriptor token in source: {token}")
        if not 0 <= value <= 0xFF:
            raise SystemExit(f"HID descriptor value is outside one byte: {token}")
        values.append(value)
    return bytes(values)

def compiled_hid_report_descriptor(elf_path):
    with elf_path.open("rb") as stream:
        elf = ELFFile(stream)
        symtab = elf.get_section_by_name(".symtab")
        symbols = symtab.get_symbol_by_name("hid_report_desc") if symtab else None
        if not symbols or len(symbols) != 1:
            raise SystemExit("Compiled ELF does not contain exactly one hid_report_desc symbol.")
        symbol = symbols[0]
        section_index = symbol["st_shndx"]
        if not isinstance(section_index, int):
            raise SystemExit("Compiled hid_report_desc symbol is not in a file-backed ELF section.")
        section = elf.get_section(section_index)
        offset = int(symbol["st_value"]) - int(section["sh_addr"])
        size = int(symbol["st_size"])
        data = section.data()[offset : offset + size]
        if len(data) != size or size == 0:
            raise SystemExit("Compiled HID report descriptor has an invalid ELF extent.")
        return data, int(symbol["st_value"]), section.name

compiled_descriptor, descriptor_address, descriptor_section = compiled_hid_report_descriptor(
    build / "widac_udp_audio.elf"
)
source_descriptor = source_hid_report_descriptor(specimen / "firmware/main/usb_descriptors.c")
if compiled_descriptor != source_descriptor:
    raise SystemExit("Compiled HID report descriptor differs from the source descriptor bytes.")
# The descriptor source blob is unchanged from authenticated predecessor b25f119:
# 3106fbf07fc1c260ce4bcb41a2c35d09958b8651. Retain its compiled report contract.
expected_hid_sha256 = "6552898b2396a5cad9a6af218c7a7bb9c64d19bd34c7bbc8ec60a605c003531e"
if hashlib.sha256(compiled_descriptor).hexdigest() != expected_hid_sha256:
    raise SystemExit("Compiled HID descriptor changed from the authenticated Report 1-8 baseline")
descriptor_artifact = build / "widac-hid-report-descriptor.bin"
descriptor_artifact.write_bytes(compiled_descriptor)
tinyusb_manifest = specimen / "firmware/managed_components/espressif__tinyusb/idf_component.yml"
tinyusb_root = tinyusb_manifest.parent
tinyusb_manifest_text = tinyusb_manifest.read_text(encoding="utf-8") if tinyusb_manifest.is_file() else ""
tinyusb_commit = re.search(r"commit_sha:\s*([0-9a-f]{40})", tinyusb_manifest_text)
# Record the profile from the actual compiler invocation, not a caller's label.
compile_entries = json.loads((build / "compile_commands.json").read_text(encoding="utf-8"))
main_source = (specimen / "firmware/main/main.c").resolve()
main_entries = [e for e in compile_entries if (pathlib.Path(e["directory"]) / e["file"]).resolve() == main_source]
if len(main_entries) != 1:
    raise SystemExit("Could not uniquely identify the compiled WiDAC main.c")
main_command = main_entries[0].get("command") or " ".join(main_entries[0].get("arguments", []))
clock_v2 = "-DWIDAC_RX_CLOCK_V2=1" in main_command
clock_log = "-DWIDAC_RX_CLOCK_LOG=1" in main_command
cache_text = (build / "CMakeCache.txt").read_text(encoding="utf-8")
profile_path = build / "widac-profile.json"
profile = json.loads(profile_path.read_text(encoding="utf-8"))
if profile["clock_v2"] != int(clock_v2):
    raise SystemExit("Resolved clock profile does not match compiled main.c")
cached_log = re.search(r"^WIDAC_RX_CLOCK_LOG:[^=]+=([^\r\n]+)$", cache_text, flags=re.MULTILINE)
if not cached_log or (cached_log.group(1).upper() in {"ON", "TRUE", "1", "YES"}) != clock_log:
    raise SystemExit("Clock log/compiler mismatch")

def compiled_number(command, macro):
    matches = re.findall(rf"(?:^|\s)-D{re.escape(macro)}=(\d+)(?=\s|$)", command)
    if len(matches) != 1:
        raise SystemExit(f"Could not uniquely identify compiled {macro}")
    return int(matches[0])

macro_fields = {
    "adaptive_asrc": "WIDAC_RX_ADAPTIVE_ASRC",
    "asrc_v2_control": "WIDAC_RX_V2_CONTROL",
    "estimator": "WIDAC_RX_RATE_ESTIMATOR",
    "observer_profile": "WIDAC_RX_OBSERVER_PROFILE",
    "observer_phase": "WIDAC_RX_OBSERVER_PHASE",
    "phase_servo": "WIDAC_RX_PHASE_SERVO",
    "kernel": "WIDAC_RX_KERNEL",
    "recovery": "WIDAC_RX_RECOVERY",
    "adaptive_jitter": "WIDAC_RX_ADAPTIVE_JITTER",
    "jitter_reserve_guard": "WIDAC_RX_JITTER_RESERVE_GUARD",
    "lifecycle": "WIDAC_RX_LIFECYCLE",
    "usb_demand": "WIDAC_RX_USB_DEMAND",
    "usb_centered": "WIDAC_RX_USB_CENTERED",
    "usb_hybrid": "WIDAC_RX_USB_HYBRID",
    "packet_recovery": "WIDAC_RX_PACKET_RECOVERY",
    "packet_recovery_mode": "WIDAC_RX_PACKET_RECOVERY_MODE",
    "compact_rx_ram": "WIDAC_RX_COMPACT_RAM",
    "runtime_metrics": "WIDAC_RX_RUNTIME_METRICS",
    "speaker_handoff": "WIDAC_SPK_HANDOFF",
    "duplex_experiment": "WIDAC_DUPLEX_EXPERIMENT",
    "ring_target_frames": "WIDAC_RX_TARGET_FRAMES",
    "jitter_reserve_ms": "WIDAC_RX_JITTER_RESERVE_MS",
}
for field, macro in macro_fields.items():
    if compiled_number(main_command, macro) != profile[field]:
        raise SystemExit(f"Resolved profile/compiler mismatch: {field}")
if "WIDAC_RX_PROFILE_NAME" not in main_command or profile["profile"] not in main_command:
    raise SystemExit("Resolved profile name absent from compiled main.c")
uac_source = (specimen / "firmware/components/usb_device_uac/usb_device_uac.c").resolve()
uac_entries = [e for e in compile_entries if (pathlib.Path(e["directory"]) / e["file"]).resolve() == uac_source]
if len(uac_entries) != 1:
    raise SystemExit("Could not uniquely identify compiled usb_device_uac.c")
uac_command = uac_entries[0].get("command") or " ".join(uac_entries[0].get("arguments", []))
for macro, field in (("WIDAC_UAC_MIC_EPOCH", "lifecycle"), ("WIDAC_UAC_MIC_DEMAND", "usb_demand"), ("WIDAC_UAC_MIC_CENTERED", "usb_centered"), ("WIDAC_UAC_SPK_HANDOFF", "speaker_handoff"), ("WIDAC_UAC_MIC_HYBRID", "usb_hybrid")):
    if compiled_number(uac_command, macro) != profile[field]:
        raise SystemExit(f"UAC profile/compiler mismatch: {macro}")
reverse_configuration = None
reverse_source = (specimen / "firmware/main/widac_reverse_audio.c").resolve()
reverse_entries = [e for e in compile_entries if (pathlib.Path(e["directory"]) / e["file"]).resolve() == reverse_source]
if profile["duplex_experiment"]:
    if len(reverse_entries) != 1:
        raise SystemExit("Duplex profile did not compile exactly one reverse firmware adapter")
    reverse_command = reverse_entries[0].get("command") or " ".join(reverse_entries[0].get("arguments", []))
    if compiled_number(reverse_command, "WIDAC_DUPLEX_EXPERIMENT") != 1:
        raise SystemExit("Reverse adapter compiler flag mismatch")
    if profile["compact_rx_ram"] or not all(profile[f] for f in
        ("lifecycle", "usb_demand", "usb_centered", "speaker_handoff")):
        raise SystemExit("Duplex requires full ring storage and owned, IRQ-safe centered UAC on both roles")

    def header_number(path, name):
        matches = re.findall(rf"^#define\s+{re.escape(name)}\s+(\d+)u?\s*$",
                             path.read_text(encoding="utf-8"), re.MULTILINE)
        if len(matches) != 1:
            raise SystemExit(f"Missing exact reverse configuration macro: {name}")
        return int(matches[0])

    reverse_root = specimen / "firmware/main"
    reverse_configuration = {
        "version": header_number(reverse_root / "widac_reverse_core.h", "WIDAC_REVERSE_EXPERIMENT_VERSION"),
        "udp_port": header_number(reverse_root / "widac_reverse_audio.h", "WIDAC_REVERSE_PORT"),
        "capture_ring_target_frames": header_number(reverse_root / "widac_reverse_core.h", "WIDAC_REVERSE_RING_TARGET"),
        "source_ring_target_frames": header_number(reverse_root / "widac_reverse_core.h", "WIDAC_REVERSE_SOURCE_TARGET"),
        "source_board": args.role == "tx",
        "reused_ring": "s_rx_ring" if args.role == "tx" else "s_tx_ring",
        "physical_full_duplex_qualified": False,
    }
elif reverse_entries:
    raise SystemExit("Disabled duplex profile unexpectedly compiles the reverse firmware adapter")
elf_sections = []
elf_static_objects = {}
with (build / "widac_udp_audio.elf").open("rb") as stream:
    elf = ELFFile(stream)
    symtab = elf.get_section_by_name(".symtab")
    for name in ("s_tx_ring", "s_rx_ring", "s_jitter", "s_adaptive_playout",
                 "s_rate_observer", "s_rx_adaptive_asrc", "s_packet_recovery"):
        symbols = symtab.get_symbol_by_name(name) if symtab else []
        if symbols:
            if len(symbols) != 1:
                raise SystemExit(f"Ambiguous static object: {name}")
            symbol = symbols[0]
            elf_static_objects[name] = {
                "size_bytes": int(symbol["st_size"]),
                "address": f"0x{int(symbol['st_value']):08x}",
            }
    if profile["compact_rx_ram"] and "s_tx_ring" in elf_static_objects:
        raise SystemExit("Compact RX still allocates the unused TX ring")
    for section in elf.iter_sections():
        if int(section["sh_flags"]) & 2:  # SHF_ALLOC: actual linked target sections
            elf_sections.append({
                "name": section.name,
                "address": f"0x{int(section['sh_addr']):08x}",
                "size_bytes": int(section["sh_size"]),
                "type": section["sh_type"],
                "flags": int(section["sh_flags"]),
            })
record = {
    "schema": "widac-audio-udp-build-receipt-v1",
    "rx_clock_v2": clock_v2,
    "rx_clock_log": clock_log,
    "rx_profile": profile,
    "reverse_configuration": reverse_configuration,
    "profile_manifest_sha256": sha(profile_path),
    "git_tree": subprocess.check_output(["git", "-C", str(repo), "rev-parse", "HEAD^{tree}"], text=True).strip(),
    "elf_sha256": optional_sha(build / "widac_udp_audio.elf"),
    "elf_size_bytes": (build / "widac_udp_audio.elf").stat().st_size,
    "map_sha256": optional_sha(build / "widac_udp_audio.map"),
    "elf_allocated_sections": elf_sections,
    "elf_static_objects": elf_static_objects,
    "runtime_configuration": {
        name: sdkconfig_value(build / "sdkconfig", name)
        for name in ("SPIRAM", "FREERTOS_HZ", "FREERTOS_SUPPORT_STATIC_ALLOCATION",
                     "UAC_TINYUSB_TASK_PRIORITY", "UAC_TINYUSB_TASK_CORE",
                     "UAC_MIC_TASK_PRIORITY", "UAC_MIC_TASK_CORE",
                     "UAC_SPK_TASK_PRIORITY", "UAC_SPK_TASK_CORE",
                     "UAC_MIC_INTERVAL_MS", "UAC_SPK_INTERVAL_MS")
    },
    "role": args.role,
    "ap_channel": int(args.ap_channel) if args.role == "tx" and args.ap_channel else None,
    "wifi_country_code": args.wifi_country_code,
    "network_tag": args.network_tag,
    "source_revision": subprocess.check_output(["git", "-C", str(repo), "rev-parse", "HEAD"], text=True).strip(),
    "source_dirty": bool(status),
    "source_tree_sha256": tree.hexdigest(),
    "idf_revision": subprocess.check_output(["git", "-C", args.sdk, "rev-parse", "HEAD"], text=True).strip(),
    "idf_version": "5.5.6",
    "toolchain": toolchain_version,
    "target": "esp32s3",
    "component_manifest_sha256": optional_sha(specimen / "firmware/main/idf_component.yml"),
    "component_lock_sha256": optional_sha(specimen / "firmware/dependencies.lock"),
    "uac_component_provenance_sha256": optional_sha(specimen / "firmware/components/usb_device_uac/PROVENANCE.md"),
    "tinyusb_component_version": "0.19.0~3",
    "tinyusb_component_commit": tinyusb_commit.group(1) if tinyusb_commit else None,
    "tinyusb_hid_instrumentation_patch_sha256": optional_sha(
        specimen / "firmware/patch_tinyusb_hid_instrumentation.py"
    ),
    "tinyusb_hid_instrumentation_source_sha256": {
        "dcd_dwc2.c": optional_sha(tinyusb_root / "src/portable/synopsys/dwc2/dcd_dwc2.c"),
        "usbd.c": optional_sha(tinyusb_root / "src/device/usbd.c"),
    },
    "compiled_hid_report_descriptor": {
        "symbol": "hid_report_desc",
        "section": descriptor_section,
        "address": f"0x{descriptor_address:08x}",
        "size_bytes": len(compiled_descriptor),
        "sha256": hashlib.sha256(compiled_descriptor).hexdigest(),
        "matches_source_descriptor": True,
        "matches_authenticated_report_baseline": True,
        "artifact": descriptor_artifact.name,
    },
    "image": app.name,
    "image_size_bytes": app.stat().st_size,
    "image_sha256": sha(app),
    "sdkconfig_sha256": optional_sha(build / "sdkconfig"),
    "uac_mic_prefill_on_start": sdkconfig_value(build / "sdkconfig", "UAC_MIC_PREFILL_ON_START"),
}
out = build / f"widac-{args.role}-build-receipt.json"
out.write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
print(json.dumps(record, sort_keys=True))
