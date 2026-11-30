#!/usr/bin/env python3
import argparse
import hashlib
import json
import pathlib
import re
import shutil
import subprocess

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
record = {
    "schema": "widac-audio-udp-build-receipt-v1",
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
    "image": app.name,
    "image_size_bytes": app.stat().st_size,
    "image_sha256": sha(app),
}
out = build / f"widac-{args.role}-build-receipt.json"
out.write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
print(json.dumps(record, sort_keys=True))
