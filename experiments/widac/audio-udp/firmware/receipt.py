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
for name, enabled in (("WIDAC_RX_CLOCK_V2", clock_v2), ("WIDAC_RX_CLOCK_LOG", clock_log)):
    cached = re.search(rf"^{name}:[^=]+=([^\r\n]+)$", cache_text, flags=re.MULTILINE)
    if not cached or (cached.group(1).upper() in {"ON", "TRUE", "1", "YES"}) != enabled:
        raise SystemExit(f"Clock profile/compiler mismatch: {name}")
record = {
    "schema": "widac-audio-udp-build-receipt-v1",
    "rx_clock_v2": clock_v2,
    "rx_clock_log": clock_log,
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
