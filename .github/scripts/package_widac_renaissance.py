#!/usr/bin/env python3
"""Verify exact CI archives and assemble an offline WiDAC evaluation package."""
import argparse, hashlib, json, os, pathlib, re, shutil, stat, subprocess, zipfile
HID = "6552898b2396a5cad9a6af218c7a7bb9c64d19bd34c7bbc8ec60a605c003531e"
IDF = "880a203ae603d08a94d06aa01e0d6761958e5e9e"
def need(ok, why):
    if not ok:
        raise RuntimeError(why)
def sha(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1048576), b""):
            h.update(block)
    return h.hexdigest()
def write(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2, sort_keys=True) + "\n", encoding="utf-8")
def api(route):
    return json.loads(subprocess.check_output(["gh", "api", route], text=True))
def pages(route, field):
    rows = []
    for page in range(1, 30):
        part = api(f"{route}?per_page=100&page={page}")[field]
        rows += part
        if len(part) < 100:
            return rows
    raise RuntimeError("Unexpected pagination")
def safe(root, name):
    need(isinstance(name, str) and name and "\\" not in name and ":" not in name, "Invalid artifact path")
    p = pathlib.PurePosixPath(name)
    need(not p.is_absolute() and ".." not in p.parts, "Unsafe artifact path")
    result = root.joinpath(*p.parts)
    need(result.resolve().is_relative_to(root.resolve()), "Path escaped artifact root")
    return result
def unpack(archive, dest):
    dest.mkdir(parents=True, exist_ok=False)
    with zipfile.ZipFile(archive) as z:
        seen, total = set(), 0
        for entry in z.infolist():
            path = safe(dest, entry.filename)
            key = entry.filename.casefold().rstrip("/")
            need(key not in seen, "Duplicate or Windows case-colliding ZIP member")
            seen.add(key)
            need(not stat.S_ISLNK(entry.external_attr >> 16), "Symlink in artifact")
            total += entry.file_size
            need(total <= 2000000000 and entry.file_size <= 512000000, "Extraction bound exceeded")
            if entry.is_dir():
                path.mkdir(parents=True, exist_ok=True)
            else:
                path.parent.mkdir(parents=True, exist_ok=True)
                with z.open(entry) as source, path.open("wb") as target:
                    shutil.copyfileobj(source, target, 1048576)
        need(z.testzip() is None, "Input ZIP CRC failure")
def verify(root, name, digest, size=None):
    path = safe(root, name)
    need(path.is_file(), f"Missing {name}")
    need(re.fullmatch(r"[a-f0-9]{64}", digest or "") is not None, f"Invalid hash for {name}")
    need(sha(path) == digest, f"Hash mismatch for {name}")
    need(size is None or path.stat().st_size == size, f"Length mismatch for {name}")
def firmware(folder, commit, tree):
    receipts = list(folder.glob("widac-*-build-receipt.json"))
    need(len(receipts) == 1, "Ambiguous firmware receipt")
    r = json.loads(receipts[0].read_text())
    need(r["source_revision"] == commit and r["git_tree"] == tree and r["source_dirty"] is False, "Firmware source mismatch")
    need(r["idf_revision"] == IDF and r["target"] == "esp32s3", "SDK/target mismatch")
    prefill = "n" if folder.name == "original-rx-no-prefill-control" else "y"
    need(r["uac_mic_prefill_on_start"] == prefill and r["runtime_configuration"]["SPIRAM"] != "y", "Prefill/PSRAM mismatch")
    need(prefill != "n" or (r["role"] == "rx" and r["rx_profile"]["profile"] == "original"), "Wrong isolated no-prefill control")
    need(r["network_tag"] == "R18-CH13" and r["wifi_country_code"] == "GB", "Pairing mismatch")
    need(r["role"] in ("rx", "tx"), "Unknown role")
    need(r["role"] != "tx" or r["ap_channel"] == 13, "Source channel mismatch")
    verify(folder, r["image"], r["image_sha256"], r["image_size_bytes"])
    app_bytes = (folder / r["image"]).read_bytes()
    product = "Source" if r["role"] == "tx" else "Sink"
    opposite = "Sink" if r["role"] == "tx" else "Source"
    for suffix in ("", " status"):
        need(("WiDAC UDP " + product + suffix + "\0").encode("ascii") in app_bytes, "Compiled role product string absent")
        need(("WiDAC UDP " + opposite + suffix + "\0").encode("ascii") not in app_bytes, "Opposite role product string in app")
    verify(folder, "widac_udp_audio.elf", r["elf_sha256"], r["elf_size_bytes"])
    for filename, key in (("widac_udp_audio.map", "map_sha256"), ("sdkconfig", "sdkconfig_sha256"), ("widac-profile.json", "profile_manifest_sha256")):
        verify(folder, filename, r[key])
    profile = json.loads((folder / "widac-profile.json").read_text())
    need(profile == r["rx_profile"], "Compiled profile mismatch")
    special = {
        "original-rx-no-prefill-control": ("original", "rx"),
        "reference-source-tx": ("original", "tx"), "owned-source-tx": ("original", "tx"),
        "duplex-source-tx": ("original", "tx"), "duplex-sink-rx": ("usb-demand-centered", "rx"),
        "balanced-hybrid-centered-rx": ("balanced-centered", "rx"),
    }
    expected_profile, expected_role = special.get(folder.name, (folder.name.removesuffix("-rx"), "rx"))
    need(profile["profile"] == expected_profile and r["role"] == expected_role, "Artifact label/profile/role mismatch")
    desc = r["compiled_hid_report_descriptor"]
    need(desc["sha256"] == HID and desc["size_bytes"] == 79, "HID contract changed")
    verify(folder, desc["artifact"], HID, 79)
    need((folder / "SOURCE.txt").read_text().splitlines() == [commit, tree], "SOURCE.txt mismatch")
    need(bool(profile["duplex_experiment"]) == (folder.name in {"duplex-source-tx", "duplex-sink-rx"}), "Artifact label/duplex flag mismatch")
    if profile["duplex_experiment"]:
        rev = r["reverse_configuration"]
        need(rev["udp_port"] == 49001 and rev["version"] == 1, "Reverse protocol mismatch")
        need(rev["capture_ring_target_frames"] == 1200 and rev["source_ring_target_frames"] == 720, "Reverse target mismatch")
        need(rev["physical_full_duplex_qualified"] is False and not profile["compact_rx_ram"], "Duplex qualification/storage mismatch")
    dram = sum(x["size_bytes"] for x in r["elf_allocated_sections"] if x["name"] in (".dram0.data", ".dram0.bss"))
    return {"directory": folder.name, "receipt": receipts[0].name, "role": r["role"], "profile": profile,
            "source_commit": commit, "source_tree": tree, "application_sha256": r["image_sha256"],
            "application_bytes": r["image_size_bytes"], "compiled_role_product_strings_verified": True, "microphone_prefill": r["uac_mic_prefill_on_start"], "elf_sha256": r["elf_sha256"],
            "sdkconfig_sha256": r["sdkconfig_sha256"], "profile_manifest_sha256": r["profile_manifest_sha256"],
            "linked_dram_data_bss_bytes": dram, "static_object_sizes": {k: v["size_bytes"] for k, v in r["elf_static_objects"].items()}, "memory_scope": "Static linked DRAM; excludes runtime heaps and stacks",
            "reverse_configuration": r["reverse_configuration"]}
def evaluator(folder, commit, tree):
    r = json.loads((folder / "delivery-receipt.json").read_text())
    need(r["source_commit"] == commit and r["source_tree"] == tree and r["physical_execution"] is False, "Evaluator identity mismatch")
    for key in ("desktop_widgets", "frozen_numpy_pcm_analysis", "frozen_lapack_off_grid_sine_fit", "historical_negative_preserved"):
        need(r["checks"].get(key) is True, f"Missing evaluator check: {key}")
    names = set()
    for entry in r["files"]:
        need(entry["path"] not in names, "Duplicate evaluator path")
        names.add(entry["path"])
        verify(folder, entry["path"], entry["sha256"], entry["bytes"])
    actual = {p.relative_to(folder).as_posix() for p in folder.rglob("*") if p.is_file()}
    need(actual == names | {"delivery-receipt.json"}, "Unreceipted evaluator content")
    need("WiDAC-Evaluate.exe" in names and any(p.startswith("_internal/") for p in names), "Incomplete application")

def main():
    p = argparse.ArgumentParser()
    for name in ("request", "source", "delivery", "output"):
        p.add_argument("--" + name, type=pathlib.Path, required=True)
    a = p.parse_args()
    request = json.loads(a.request.read_text())
    repo, commit = os.environ["GITHUB_REPOSITORY"], request["source_commit"]
    need(request["repository"] == repo == "techrote/WiDAC-ESP32S3-SDR", "Wrong repository")
    need(re.fullmatch(r"[a-f0-9]{40}", commit) is not None and isinstance(request["run_id"], int), "Invalid source/run")
    need(not a.output.exists(), "Output must be new")
    a.output.mkdir(parents=True)
    bundle, cache = a.output / "WiDAC-Renaissance-002", a.output / "_downloaded"
    bundle.mkdir()
    cache.mkdir()
    git = lambda *args: subprocess.check_output(["git", "-C", str(a.source), *args], text=True).strip()
    tree = git("rev-parse", "HEAD^{tree}")
    need(git("rev-parse", "HEAD") == commit and not git("status", "--porcelain"), "Dirty or wrong source checkout")
    run_id = request["run_id"]
    run = api(f"repos/{repo}/actions/runs/{run_id}")
    need(run["head_sha"] == commit and run["status"] == "completed" and run["conclusion"] == "success", "Unqualified source/run")
    need(run["name"] == "WiDAC Renaissance 002", "Wrong qualification workflow")
    jobs = pages(f"repos/{repo}/actions/runs/{run_id}/jobs", "jobs")
    need(jobs and all(j["conclusion"] == "success" for j in jobs), "Failed/incomplete qualification job")
    additional_runs = []
    for identifier in request.get("additional_qualification_runs", []):
        need(isinstance(identifier, int), "Invalid additional run")
        other_run = api(f"repos/{repo}/actions/runs/{identifier}")
        need(other_run["head_sha"] == commit and other_run["status"] == "completed" and other_run["conclusion"] == "success", "Additional regression run is not qualified")
        other_jobs = pages(f"repos/{repo}/actions/runs/{identifier}/jobs", "jobs")
        additional_runs.append({"id": identifier, "name": other_run["name"], "url": other_run["html_url"],
                                "head_sha": other_run["head_sha"], "conclusion": other_run["conclusion"],
                                "jobs": [{k: j[k] for k in ("name", "id", "conclusion", "html_url")} for j in other_jobs]})
    targets = [j for j in jobs if j["name"].startswith("ESP32-S3 ")]
    need(len(targets) == request["expected_target_count"], "Target matrix population changed")
    artifacts = [x for x in pages(f"repos/{repo}/actions/runs/{run_id}/artifacts", "artifacts") if x["name"].startswith("widac-r002-")]
    names = [x["name"] for x in artifacts]
    need(len(names) == len(set(names)), "Duplicate artifact name")
    firmwares = [x for x in artifacts if x["name"].endswith("-firmware")]
    expected_firmware = {"widac-r002-" + j["name"][len("ESP32-S3 "):] + "-firmware" for j in targets}
    need({x["name"] for x in firmwares} == expected_firmware, "Firmware artifacts do not match exact successful target labels")
    other = {"widac-r002-offline-ubuntu-latest", "widac-r002-offline-windows-latest", "widac-r002-long-clocks", "widac-r002-historical-recovery", "widac-r002-windows-evaluator"}
    need(set(names) == {x["name"] for x in firmwares} | other, "Evidence artifact population mismatch")
    images, archives = [], []
    for artifact in sorted(artifacts, key=lambda x: x["name"]):
        need(not artifact["expired"], "Required artifact expired")
        digest, name = artifact.get("digest", ""), artifact["name"]
        need(re.fullmatch(r"sha256:[a-f0-9]{64}", digest) is not None, "Missing archive digest")
        archive = cache / f"{artifact['id']}.zip"
        with archive.open("wb") as stream:
            subprocess.run(["gh", "api", f"repos/{repo}/actions/artifacts/{artifact['id']}/zip"], stdout=stream, check=True)
        need(sha(archive) == digest.split(":", 1)[1] and archive.stat().st_size == artifact["size_in_bytes"], "Archive digest/length mismatch")
        if name.endswith("-firmware"):
            destination = bundle / "firmware" / name[len("widac-r002-"):-len("-firmware")]
        elif name == "widac-r002-windows-evaluator":
            destination = bundle / "Windows-Evaluator"
        else:
            destination = bundle / "evidence" / name[len("widac-r002-"):]
        unpack(archive, destination)
        if name.endswith("-firmware"):
            images.append(firmware(destination, commit, tree))
            print("WIDAC_VERIFIED_IMAGE " + json.dumps(images[-1], sort_keys=True), flush=True)
        elif name == "widac-r002-windows-evaluator":
            evaluator(destination, commit, tree)
        archives.append({k: artifact[k] for k in ("id", "name", "size_in_bytes", "digest", "created_at", "expires_at")})
        print("VERIFIED_ARTIFACT " + json.dumps({"name": name, "sha256": digest, "bytes": archive.stat().st_size()}), flush=True)
    def sdk_values(path):
        values = {}
        for line in path.read_text().splitlines():
            m = re.fullmatch(r"(CONFIG_[A-Z0-9_]+)=(.*)", line)
            n = re.fullmatch(r"# (CONFIG_[A-Z0-9_]+) is not set", line)
            if m:
                values[m[1]] = m[2]
            elif n:
                values[n[1]] = "n"
        return values
    by_name = {r["directory"]: r for r in images}
    normal = bundle / "firmware/original-rx"
    control = bundle / "firmware/original-rx-no-prefill-control"
    normal_values, control_values = sdk_values(normal / "sdkconfig"), sdk_values(control / "sdkconfig")
    changed = {k: [normal_values.get(k), control_values.get(k)] for k in normal_values.keys() | control_values.keys()
               if normal_values.get(k) != control_values.get(k)}
    need(changed == {"CONFIG_UAC_MIC_PREFILL_ON_START": ["y", "n"]}, "No-prefill control changed additional Kconfig variables")
    need(by_name["original-rx"]["profile"] == by_name["original-rx-no-prefill-control"]["profile"], "No-prefill profile changed another factor")
    write(bundle / "R27-FACTOR-RECEIPT.json", {
        "source_commit": commit, "normal": "firmware/original-rx", "control": "firmware/original-rx-no-prefill-control",
        "changed_sdkconfig_values": changed, "profile_manifest_identical": True,
        "historical_binary_reproduction": False, "physical_acceptance": "HOLD",
    })
    print("WIDAC_R27_FACTOR " + (bundle / "R27-FACTOR-RECEIPT.json").read_text().replace("\n", ""), flush=True)
    factor_checks = []
    for reference, candidate, expected in (
        ("resilient-centered-rx", "resilient-1200-centered-rx", {"profile": ["resilient-centered", "resilient-1200-centered"], "ring_target_frames": [1440, 1200]}),
        ("balanced-centered-rx", "balanced-hybrid-centered-rx", {"usb_hybrid": [0, 1]}),
        ("reference-source-tx", "owned-source-tx", {"speaker_handoff": [0, 1]}),
    ):
        left, right = by_name[reference]["profile"], by_name[candidate]["profile"]
        changes = {k: [left.get(k), right.get(k)] for k in left.keys() | right.keys() if left.get(k) != right.get(k)}
        need(changes == expected, f"Unintended configuration factor changed: {candidate}")
        factor_checks.append({"reference": reference, "candidate": candidate, "profile_changes": changes})
    write(bundle / "FACTOR-CHECKS.json", {"source_commit": commit, "checks": factor_checks})
    print("WIDAC_FACTOR_CHECKS " + json.dumps(factor_checks, sort_keys=True), flush=True)
    docs = bundle / "docs"
    docs.mkdir()
    for name in ("CODEX-HANDOVER.md", "ENGINEERING-REPORT.md"):
        need((a.delivery / name).is_file(), f"Missing final document {name}")
        document = (a.delivery / name).read_text(encoding="utf-8")
        need("_PLACEHOLDER" not in document and "report assembly checkpoint" not in document.lower(), "Unfinished delivery document")
        shutil.copy2(a.delivery / name, bundle / name)
    document_sources = [
        "docs/widac-renaissance-002/EVALUATOR.md",
        "evidence/widac-audio-udp/adaptive-wireless-audio-002/historical-assets.json",
        "docs/widac-renaissance-002/historical-byte-recovery-004.json",
        "experiments/widac/audio-udp/firmware/ADAPTIVE-PROFILES.md",
        "experiments/widac/audio-udp/firmware/USB-SERVICE-AUDIT.md",
        "experiments/widac/audio-udp/renaissance-lab/dsp-README.md",
        "experiments/widac/audio-udp/renaissance-lab/transport.md",
    ]
    for name in document_sources:
        shutil.copy2(a.source / name, docs / pathlib.Path(name).name)
    final_docs = docs / "final-selection"
    final_docs.mkdir()
    final_doc_entries = []
    for name in ("transport-selection-007.json", "transport-selection-007.md", "transport-selection-009.json", "transport-selection-009.md"):
        relative = "experiments/widac/audio-udp/renaissance-lab/" + name
        source_document = a.delivery / relative
        need(source_document.is_file(), "Missing final selection document")
        shutil.copy2(source_document, final_docs / name)
        final_doc_entries.append({"path": "docs/final-selection/" + name, "sha256": sha(final_docs / name),
                                  "documentation_commit": os.environ["GITHUB_SHA"],
                                  "compiled_source_commit": commit})
    write(docs / "FINAL-DOCUMENT-IDENTITIES.json", {"files": final_doc_entries})
    source_zip = cache / "WiDAC-exact-source.zip"
    subprocess.run(["git", "-C", str(a.source), "archive", "--format=zip", "-o", str(source_zip.resolve()), commit], check=True)
    unpack(source_zip, bundle / "source")
    write(bundle / "FIRMWARE-INDEX.json", {"source_commit": commit, "source_tree": tree, "images": images})
    write(bundle / "QUALIFICATION.json", {
        "schema": "widac-r002-qualified-delivery-v1", "disposition": "EXPERIMENTAL_DRAFT_HOLD",
        "source_commit": commit, "source_tree": tree, "delivery_commit": os.environ["GITHUB_SHA"],
        "qualification_run": run_id, "qualification_url": run["html_url"],
        "jobs": [{k: j[k] for k in ("name", "id", "conclusion", "html_url")} for j in jobs],
        "artifacts": archives, "additional_qualification_runs": additional_runs, "compiled_targets": len(images), "physical_execution": False,
        "physical_acceptance": "HOLD", "full_duplex_qualified": False,
        "scope": "Engineering success retains rejected accuracy, recovery, continuity and latency candidates; read the report and original JSON values.",
        "request": request,
    })
    shutil.copy2(a.request, bundle / "DELIVERY-REQUEST.json")
    verifier = r"""$ErrorActionPreference = 'Stop'
$manifest = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'MANIFEST.json') | ConvertFrom-Json
foreach ($entry in $manifest.files) {
    $path = Join-Path $PSScriptRoot $entry.path
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Missing file: $($entry.path)" }
    if ((Get-Item -LiteralPath $path).Length -ne $entry.bytes) { throw "Length mismatch: $($entry.path)" }
    if ((Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLowerInvariant() -ne $entry.sha256) {
        throw "SHA-256 mismatch: $($entry.path)"
    }
}
Write-Host ("Verified {0} files. Physical acceptance remains HOLD." -f $manifest.files.Count)
"""
    (bundle / "VERIFY-PACKAGE.ps1").write_text(verifier, encoding="utf-8")
    readme = (
        "# WiDAC Renaissance 002 evaluation package\n\n"
        "**Experimental / Draft / HOLD. No physical board execution or acceptance occurred in this cloud mission.**\n\n"
        "Start with CODEX-HANDOVER.md for board identities, exclusions, existing local authorization and the R27/R28-first campaign. ENGINEERING-REPORT.md explains measured trade-offs and retained failures.\n\n"
        "QUALIFICATION.json binds the CI run and source. FIRMWARE-INDEX.json binds every compiled image and its settings. Each firmware directory contains its ELF, app, map, sdkconfig, profile manifest and build receipt.\n\n"
        "Extract to a short path such as C:/WiDAC002. Double-click OPEN-EVALUATOR.cmd or launch Windows-Evaluator/WiDAC-Evaluate.exe. Keep its complete _internal directory intact. This offline tool is optional for ordinary audio use.\n\n"
        "Generated auditions are under evidence/offline-ubuntu-latest/dsp/audio. The DSP quality.json describes their comparisons; these are not board recordings. Available historical originals and unchanged outcomes are under evidence/historical-recovery.\n\n"
        "The source directory is the exact compiled repository. Change into source before executing repository-relative handover commands. Root delivery documents may be newer; both identities are recorded. Root handover links point into source.\n\n"
        "Run VERIFY-PACKAGE.ps1 to check every manifest entry. Verification never flashes, opens audio endpoints or changes boards.\n\n"
        f"Compiled source: {commit}\n\nSource tree: {tree}\n\n"
        "No automatic merge or release promotion is authorized.\n"
    )
    (bundle / "START-HERE.md").write_text(readme, encoding="utf-8")
    (bundle / "OPEN-EVALUATOR.cmd").write_bytes(b'@echo off\r\nstart "" "%~dp0Windows-Evaluator\\WiDAC-Evaluate.exe"\r\n')
    handover = bundle / "CODEX-HANDOVER.md"
    text = handover.read_text(encoding="utf-8")
    for prefix in ("docs/", "evidence/", "experiments/"):
        text = text.replace("](" + prefix, "](source/" + prefix)
    handover.write_text(text, encoding="utf-8")
    files = [{"path": p.relative_to(bundle).as_posix(), "bytes": p.stat().st_size, "sha256": sha(p)}
             for p in sorted(bundle.rglob("*")) if p.is_file()]
    write(bundle / "MANIFEST.json", {"schema": "widac-offline-package-manifest-v1",
          "source_commit": commit, "source_tree": tree, "files": files})
    output_zip = a.output / "WiDAC-Renaissance-002-Evaluation.zip"
    with zipfile.ZipFile(output_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6, allowZip64=True) as z:
        for path in sorted(bundle.rglob("*")):
            if path.is_file():
                z.write(path, pathlib.PurePosixPath(bundle.name) / path.relative_to(bundle).as_posix())
    with zipfile.ZipFile(output_zip) as z:
        need(z.testzip() is None, "Final ZIP CRC failure")
    receipt = {
        "schema": "widac-r002-delivery-receipt-v1", "source_commit": commit, "source_tree": tree,
        "delivery_commit": os.environ["GITHUB_SHA"], "qualification_run": run_id,
        "file": output_zip.name, "bytes": output_zip.stat().st_size, "sha256": sha(output_zip),
        "embedded_manifest_sha256": sha(bundle / "MANIFEST.json"), "embedded_files": len(files) + 1,
        "firmware_images": len(images), "all_input_archive_digests_verified": True,
        "all_firmware_receipt_hashes_verified": True, "complete_windows_evaluator_verified": True,
        "physical_acceptance": "HOLD", "merge_authorized": False,
    }
    write(a.output / "DELIVERY-RECEIPT.json", receipt)
    print("WIDAC_DELIVERY " + json.dumps(receipt, sort_keys=True), flush=True)
if __name__ == "__main__":
    main()
