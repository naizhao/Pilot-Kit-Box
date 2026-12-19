#!/usr/bin/env python3
"""Prepare a local V5 SD candidate from checked, self-identifying images.

No publishing or flashing occurs. The manifest is the approved five-column
format; UF2 and the aircraft database are hashed without firmware versions.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from tools import cc13_ccfg
from tools.firmware_release import prepare_esp32p4_release as release

AUTOMATIC_FILES = {
    "firmware.bin": ("p4", Path("update/firmware.bin")),
    "adsb1090.bin": ("rp2040", Path("firmware/adsb1090.bin")),
    "adsb978_cc13.bin": ("cc1312r", Path("firmware/adsb978_cc13.bin")),
}
MANIFEST_PATH = Path("firmware/manifest.txt")
UF2_PATH = Path("firmware/adsb1090.uf2")
DB_PATH = Path("aero/pk_actdb.bin")
HASHED_FILES = [item[1] for item in AUTOMATIC_FILES.values()] + [UF2_PATH, DB_PATH, MANIFEST_PATH]


# Shared candidate identity contract also guards standalone initialization.
semver = release.semver
version_text = release.version_text
build_number = release.build_number
image_identity = release.image_identity


def parse_manifest(text: str) -> dict[str, dict]:
    try:
        text.encode("ascii")
    except UnicodeEncodeError as exc:
        raise ValueError("manifest must be ASCII") from exc
    result = {}
    for line in text.split("\n"):
        if line.endswith("\r"):
            line = line[:-1]
        if any((ord(ch) < 32 and ch != "\t") or ord(ch) > 126 for ch in line):
            raise ValueError("manifest contains unsupported ASCII control characters")
        line = line.strip(" \t")
        if not line or line.startswith("#"):
            continue
        fields = line.split()
        if len(fields) != 5:
            raise ValueError("manifest requires exactly five columns")
        name, version, build, minimum, digest = fields
        if name not in AUTOMATIC_FILES or name in result:
            raise ValueError("unknown/duplicate manifest firmware name")
        if not re.fullmatch(r"[0-9a-fA-F]{64}", digest):
            raise ValueError("manifest SHA256 must contain 64 hexadecimal characters")
        result[name] = {"component": AUTOMATIC_FILES[name][0],
                        "version": version_text(version), "build": build_number(build),
                        "min_p4": version_text(minimum), "sha256": digest.lower()}
    return result


def verify_bundle(root: Path) -> dict[str, dict]:
    entries = parse_manifest((root / MANIFEST_PATH).read_bytes().decode("ascii"))
    if set(entries) != set(AUTOMATIC_FILES):
        raise ValueError("complete bundle requires all three firmware entries")
    identities = {}
    for name, (role, relative) in AUTOMATIC_FILES.items():
        data = (root / relative).read_bytes()
        identity = image_identity(data, role)
        marker = {"p4": b"PK_BOARD_PROFILE=", "rp2040": b"PK_RF_FRONTEND="}.get(role)
        if marker and re.findall(re.escape(marker) + rb"[^\0]*\0", data) != [marker + b"v5\0"]:
            raise ValueError("actual firmware profile marker does not match V5 identity")
        if any(identity[key] != entries[name][key] for key in identity):
            raise ValueError("manifest metadata does not match actual image identity")
        if release.sha256_file(root / relative) != entries[name]["sha256"]:
            raise ValueError("firmware SHA256 mismatch")
        identities[name] = identity
    p4_version = semver(identities["firmware.bin"]["version"])
    if any(semver(identity["min_p4"]) > p4_version for identity in identities.values()):
        raise ValueError("bundle P4 does not meet a component's minimum compatible version")
    p4 = (root / AUTOMATIC_FILES["firmware.bin"][1]).read_bytes()
    if (len(p4) < 288 or len(p4) > 0x5F0000 or p4[0] != 0xE9 or not p4[1]
            or int.from_bytes(p4[12:14], "little") != 18
            or int.from_bytes(p4[28:32], "little") < 256
            or int.from_bytes(p4[32:36], "little") != 0xABCD5432):
        raise ValueError("bundle contains an invalid P4 app descriptor")
    descriptor_version = p4[48:80].split(b"\0", 1)[0].decode("ascii")
    if (version_text(descriptor_version) != identities["firmware.bin"]["version"]
            or p4[80:112].split(b"\0", 1)[0] != b"pilot_kit_box"):
        raise ValueError("P4 app descriptor and firmware identity disagree")
    if cc13_ccfg.v5_problems((root / AUTOMATIC_FILES["adsb978_cc13.bin"][1]).read_bytes()):
        raise ValueError("CC13 image violates the V5 complete CCFG contract")
    release.validate_rp_uf2_pair((root / AUTOMATIC_FILES["adsb1090.bin"][1]).read_bytes(),
                               (root / UF2_PATH).read_bytes())
    if not (root / DB_PATH).stat().st_size:
        raise ValueError("aircraft database must not be empty")
    checksums = {}
    for line in (root / "SHA256SUMS").read_text("ascii").splitlines():
        fields = line.split()
        if len(fields) != 2 or fields[1] in checksums or fields[1] not in {p.as_posix() for p in HASHED_FILES}:
            raise ValueError("unexpected or duplicate checksum entry")
        if not re.fullmatch(r"[0-9a-f]{64}", fields[0]):
            raise ValueError("invalid checksum SHA256")
        checksums[fields[1]] = fields[0]
    if set(checksums) != {p.as_posix() for p in HASHED_FILES}:
        raise ValueError("checksum list does not cover the entire bundle")
    for relative, expected in checksums.items():
        if release.sha256_file(root / relative) != expected:
            raise ValueError("bundle checksum mismatch")
    return identities


def prepare_bundle(p4_build: Path, rp_build: Path, cc13_image: Path,
                   aircraft_db: Path, output: Path) -> dict[str, dict]:
    if output.exists():
        raise FileExistsError("bundle destination already exists; existing files are not overwritten")
    p4_source = p4_build / release.BUILD_PARTS["app"]
    identities = {
        "firmware.bin": image_identity(p4_source.read_bytes(), "p4"),
        "adsb1090.bin": image_identity((rp_build / "adsb1090.bin").read_bytes(), "rp2040"),
        "adsb978_cc13.bin": image_identity(cc13_image.read_bytes(), "cc1312r"),
    }
    # P4 config/build descriptor is compared with the version embedded in its bin.
    descriptor = json.loads((p4_build / "project_description.json").read_text())
    actual_version = descriptor["project_version"]
    if version_text(actual_version) != identities["firmware.bin"]["version"]:
        raise ValueError("P4 build metadata and embedded identity disagree")
    release.validate_v5_build(p4_build, actual_version)
    if cc13_ccfg.v5_problems(cc13_image.read_bytes()):
        raise ValueError("CC13 image violates the V5 complete CCFG contract")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".pk-v5-bundle-", dir=output.parent) as temporary:
        scratch = Path(temporary)
        release.stage_v5_rp_release(rp_build, scratch / "rp-validation", actual_version)
        root = scratch / "sdcard"
        sources = {Path("update/firmware.bin"): p4_source,
                   Path("firmware/adsb1090.bin"): rp_build / "adsb1090.bin",
                   UF2_PATH: rp_build / "adsb1090.uf2",
                   Path("firmware/adsb978_cc13.bin"): cc13_image, DB_PATH: aircraft_db}
        for relative, source in sources.items():
            target = root / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, target)
        lines = []
        for name, (_, relative) in AUTOMATIC_FILES.items():
            identity = identities[name]
            lines.append(f"{name} {identity['version']} {identity['build']} {identity['min_p4']} {release.sha256_file(root / relative)}")
        (root / MANIFEST_PATH).write_text("\n".join(lines) + "\n", "ascii")
        (root / "SHA256SUMS").write_text("".join(
            f"{release.sha256_file(root / path)}  {path.as_posix()}\n" for path in HASHED_FILES), "ascii")
        verify_bundle(root)
        os.rename(root, output)
    return identities


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--p4-build", type=Path, required=True)
    parser.add_argument("--rp-build", type=Path, required=True)
    parser.add_argument("--cc13-image", type=Path, required=True)
    parser.add_argument("--aircraft-db", type=Path, required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    args = parser.parse_args()
    identities = prepare_bundle(args.p4_build, args.rp_build, args.cc13_image,
                                args.aircraft_db, args.output_dir)
    for name, identity in identities.items():
        print(f"{name}: {identity['version']} build {identity['build']}, minimum P4 {identity['min_p4']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
