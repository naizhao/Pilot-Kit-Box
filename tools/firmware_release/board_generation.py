#!/usr/bin/env python3
"""固件版本 ↔ 板型/板代 配对规则（唯一定点）。

- major == 0       → v3（legacy 冻结流，不做板代校验）
- major >= 4       → major 必须等于目标板的板代，profile = v<major>
- major in (1,2,3) → 非法
板代来源：优先读目标板 PCB 的丝印。PCB 不在仓库里时（设计文件不公开的板子），
读板子目录下的 BOARD_GENERATION 标记文件。
发布 workflow 的守卫 step 调用本模块，禁止在 YAML 里复写规则。
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

from . import prepare_esp32p4_release as release

# 容忍全角括号：实际丝印形如 gr_text "V4.12（2026-10-17）"。
# 捕获完整修订串（V4.12 而非仅板代 4）：同板出现两个不同修订号即歧义。
SILK_RE = re.compile(r'gr_text "(V\d+\.\d+)')

# 板代标记文件：内容是一行板修订（如 "V5.3"），# 开头的行是说明。
MARKER_NAME = "BOARD_GENERATION"
MARKER_RE = re.compile(r"(?<![A-Za-z0-9])(V\d+\.\d+)(?!\d)")


def parse_version_major(version: str) -> int:
    value = release.normalize_version(version)
    body = value[1:] if value.startswith("v") else value
    head = body.split(".", 1)[0]
    if not head.isdigit():
        raise ValueError(f"无法从版本号解析 major：{version!r} → {value!r}")
    return int(head)


def pcb_path_for_major(repo_root: Path, major: int) -> Path:
    return (
        repo_root
        / "hardware"
        / f"expansion-board-v{major}"
        / "kicad"
        / f"expansion-board-v{major}.kicad_pcb"
    )


def silk_generation(pcb_path: Path) -> int:
    if not pcb_path.is_file():
        raise FileNotFoundError(f"目标板 PCB 不存在：{pcb_path}")
    found = set(SILK_RE.findall(pcb_path.read_text("utf-8")))
    if not found:
        raise ValueError(f"PCB 中未找到板修订丝印：{pcb_path}")
    if len(found) > 1:
        raise ValueError(f"PCB 丝印出现多个不同修订：{sorted(found)} @ {pcb_path}")
    return int(found.pop()[1:].split(".", 1)[0])


def marker_path_for_major(repo_root: Path, major: int) -> Path:
    return (
        repo_root
        / "hardware"
        / f"expansion-board-v{major}"
        / MARKER_NAME
    )


def marker_generation(marker_path: Path) -> int:
    if not marker_path.is_file():
        raise FileNotFoundError(f"板代标记文件不存在：{marker_path}")
    lines = [
        line.strip()
        for line in marker_path.read_text("utf-8").splitlines()
        if line.strip() and not line.lstrip().startswith("#")
    ]
    found = {rev for line in lines for rev in MARKER_RE.findall(line)}
    if not found:
        raise ValueError(f"板代标记文件未写板修订：{marker_path}")
    if len(found) > 1:
        raise ValueError(f"板代标记文件出现多个不同修订：{sorted(found)} @ {marker_path}")
    return int(found.pop()[1:].split(".", 1)[0])


def board_generation(repo_root: Path, major: int) -> int:
    """目标板的板代：PCB 在仓库里就读丝印，否则读标记文件。"""
    pcb = pcb_path_for_major(repo_root, major)
    if pcb.is_file():
        return silk_generation(pcb)
    marker = marker_path_for_major(repo_root, major)
    if marker.is_file():
        return marker_generation(marker)
    raise FileNotFoundError(
        f"目标板 PCB 和板代标记文件都不存在：{pcb}、{marker}"
    )


def profile_for_major(major: int) -> str:
    if major == 0:
        return "v3"
    if major in (4, 5):
        return f"v{major}"
    raise ValueError(f"非法版本 major：{major}（合法：0 = v3 legacy；4/5 = 板代 v4/v5）")


def check_pairing(
    version: str,
    profile: str,
    repo_root: Path,
    *,
    silk_gen: int | None = None,
) -> int:
    major = parse_version_major(version)
    expected = profile_for_major(major)
    if profile != expected:
        raise ValueError(
            f"板型与版本不配对：版本 {version}（major={major}）要求 "
            f"profile={expected}，传入 {profile}"
        )
    if major >= 4:
        gen = silk_gen if silk_gen is not None else board_generation(repo_root, major)
        if gen != major:
            raise ValueError(
                f"版本板代与硬件不符：版本 major={major}，但 "
                f"{major} 代板的板代为 {gen}"
            )
    return major


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="cmd", required=True)
    p_profile = sub.add_parser("profile-for-version", help="由版本 major 推导板型")
    p_profile.add_argument("version")
    p_check = sub.add_parser("check", help="校验版本与板型配对（含丝印板代）")
    p_check.add_argument("version")
    p_check.add_argument("profile")
    p_check.add_argument("--repo-root", default=".")
    args = parser.parse_args()
    try:
        if args.cmd == "profile-for-version":
            print(profile_for_major(parse_version_major(args.version)))
        else:
            root = Path(args.repo_root).resolve()
            check_pairing(args.version, args.profile, root)
    except (ValueError, FileNotFoundError) as exc:
        print(f"::error::{exc}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
