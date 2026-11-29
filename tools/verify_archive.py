#!/usr/bin/env python3
"""Verify a manually retrieved original archive against a frozen local receipt.

No network, serial, archive extraction or firmware operations.
"""
import argparse
import hashlib
import json
import pathlib

# Exact historical archive identities from the WiDAC evidence index.
ARCHIVES = {
    "PHYSICAL-CAPTURES-SDR.zip": (4207015, "12a32067cfa50f957e6d691ed7fa62b704c706e8839b19ba205f0ff8e79aeb0c"),
    "PHYSICAL-CAPTURES-METAL-INITIAL.zip": (15629993, "82501b22b566c4e1f2c519bd932c951a093cf24da8856164c242689042917fa6"),
    "PHYSICAL-CAPTURES-METAL-FAST.zip": (13949797, "38ab510e0fd0fe1039f5fca01d9c7e7e9f5cc3ba90579f9161aecf8dc4c4b463"),
    "DERIVED-ANALYSES-METAL-FAST.zip": (26822910, "e65fedfac3532f7935a32daf89ee38118a1afcbbd4bb26833e6b6bf60ed05ef2"),
    "PHYSICAL-CAPTURES-METAL-FAN.zip": (1146393, "4cbc191f89108681fec2678620458e82b494623e457c7cf9dcff2a9e899a582e"),
    "DERIVED-ANALYSES-METAL-FAN.zip": (353840, "f41e5db392d0c47849a9f5327f975a8362683b2baa8d0c9ad102444da029c980"),
    "UNAPPROVED-SDR-METAL-FAST-IMAGES.zip": (7495006, "a09f10bf95990103f7515998197e65800bb2598fa7406c1ec4c0b01758969d36"),
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=pathlib.Path)
    parser.add_argument("--name", choices=ARCHIVES, help="Original basename if downloaded under another name")
    args = parser.parse_args()
    name = args.name or args.archive.name
    if name not in ARCHIVES:
        parser.error("Unknown original archive")
    expected_bytes, expected_hash = ARCHIVES[name]
    with args.archive.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    size = args.archive.stat().st_size
    passed = (size, digest) == (expected_bytes, expected_hash)
    print(json.dumps({"status": "PASS" if passed else "FAIL", "archive": name,
                      "bytes": size, "sha256": digest, "scope": "Archive byte identity only"}))
    raise SystemExit(0 if passed else 1)


if __name__ == "__main__":
    main()
