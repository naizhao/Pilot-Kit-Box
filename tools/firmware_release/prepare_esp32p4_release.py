#!/usr/bin/env python3
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import struct
import shlex
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path


PRODUCT_NAME = "Pilot Kit Box"
PRODUCT_SLUG = "pilot-kit-box"
BOARD_ID = "esp32p4"
CHIP_FAMILY = "ESP32-P4"
DEFAULT_VERSION_FILE = Path(__file__).resolve().parents[2] / "firmware" / "version.txt"

# 扩展板**板系**（v3 / v4 / v5），不是修订号——V3.9 / V4.3 只是各自
# 当前的修订。一次发布必须每个板系各产出一套：两个板系把 IMU 贴在相差 90° 的
# 角度上，固件按构建时选定的板型换算姿态，刷错了地平仪会整体横滚偏 90°——
# 照样有姿态、照样跟着动，地面上看不出来。顺序与 firmware/main/Kconfig.projbuild
# 的 choice 一致，`tools/firmware_release/test_prepare_esp32p4_release.py` 会对拍。
BOARD_PROFILES = ("v3", "v4", "v5")
BOARD_PROFILE_LABELS = {
    "v3": "v3 board (expansion-board-v3)",
    "v4": "v4 board (expansion-board-v4)",
    "v5": "v5 board (expansion-board-v5, V5.3)",
}

FLASH_MODE = "dio"
FLASH_FREQ = "80m"
FLASH_SIZE = "32MB"

BUILD_PARTS = {
    "bootloader": Path("bootloader/bootloader.bin"),
    "partition_table": Path("partition_table/partition-table.bin"),
    "app": Path("pilot_kit_box.bin"),
}

MERGE_OFFSETS = {
    "bootloader": "0x2000",
    "partition_table": "0x8000",
    "app": "0x10000",
}


def normalize_version(version: str) -> str:
    value = version.strip()
    if value.startswith("refs/tags/"):
        value = value.removeprefix("refs/tags/")
    board_tag_prefix = f"{BOARD_ID}-"
    if value.startswith(board_tag_prefix):
        value = value.removeprefix(board_tag_prefix)
    if not value:
        raise ValueError("version must not be empty")
    return value


def default_version(version_file: Path = DEFAULT_VERSION_FILE) -> str:
    if not version_file.is_file():
        raise FileNotFoundError(f"default firmware version file not found: {version_file}")
    return normalize_version(version_file.read_text("utf-8"))


def check_profile(profile: str) -> str:
    if profile not in BOARD_PROFILES:
        raise ValueError(
            f"unknown board profile {profile!r}; expected one of {BOARD_PROFILES}"
        )
    return profile


def artifact_names(version: str, profile: str) -> dict[str, str]:
    """两套产物必须**每一个文件名**都带板型。

    只给 factory bin 加后缀是不够的：bootloader / partition table / app /
    manifest / 校验和 / README 都会落在同一个 dist/release 目录里，任何一个
    重名都会被后打包的那一版静默覆盖，而覆盖后的包看起来完全正常。
    """
    version = normalize_version(version)
    profile = check_profile(profile)
    prefix = f"{PRODUCT_SLUG}-{BOARD_ID}-{profile}-{version}"
    return {
        "factory": f"{prefix}-factory.bin",
        "bootloader": f"{prefix}-bootloader.bin",
        "partition_table": f"{prefix}-partition-table.bin",
        "app": f"{prefix}-app.bin",
        "manifest": f"manifest-{BOARD_ID}-{profile}.json",
        "checksums": f"SHA256SUMS-{BOARD_ID}-{profile}.txt",
        "readme": f"README-{BOARD_ID}-{profile}.md",
        "archive": f"{prefix}-initialization.zip" if profile == "v5" else f"{prefix}.zip",
    }


def build_manifest(version: str, factory_path: str, profile: str | None = None) -> dict:
    # 名字里带板型：esp-web-tools 会把 manifest 的 name 显示在刷写对话框上，
    # 这是用户在按下"开始"之前最后一次能发现自己选错板型的机会。
    checked = check_profile(profile) if profile else None
    label = f" {BOARD_PROFILE_LABELS[checked]}" if checked else ""
    return {
        "name": f"{PRODUCT_NAME} {CHIP_FAMILY}{label}",
        "version": normalize_version(version),
        "new_install_prompt_erase": checked != "v5",
        "new_install_improv_wait_time": 0,
        "builds": [
            {
                "chipFamily": CHIP_FAMILY,
                "improv": False,
                "parts": [
                    {
                        "path": factory_path,
                        "offset": 0,
                    }
                ],
            }
        ],
    }


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def require_build_outputs(build_dir: Path) -> dict[str, Path]:
    outputs = {
        key: build_dir / rel_path for key, rel_path in BUILD_PARTS.items()
    }
    missing = [str(path) for path in outputs.values() if not path.is_file()]
    if missing:
        raise FileNotFoundError(
            "missing firmware build output(s): " + ", ".join(missing)
        )
    return outputs



def semver(value: str) -> tuple[int, int, int]:
    match = re.fullmatch(r"v?((?:0|[1-9][0-9]*))\.((?:0|[1-9][0-9]*))\.((?:0|[1-9][0-9]*))", value)
    if not match:
        raise ValueError("version must be three decimal components without leading zeroes")
    values = tuple(int(part) for part in match.groups())
    if any(part > 65535 for part in values):
        raise ValueError("version component exceeds uint16")
    return values


def version_text(value: str) -> str:
    return ".".join(str(part) for part in semver(value))


def build_number(value: str) -> int:
    if not re.fullmatch(r"[1-9][0-9]*", value) or int(value) > 0xFFFFFFFF:
        raise ValueError("candidate firmware build must be explicit nonzero uint32 without leading zeroes")
    return int(value)


def image_identity(data: bytes, component: str) -> dict:
    prefix = b"PK_FW_IDENTITY_V1|"
    records = []
    for match in re.finditer(re.escape(prefix), data):
        end = data.find(b"\0", match.start())
        if end < 0:
            continue
        try:
            fields = data[match.start():end].decode("ascii").split("|")
            if (len(fields) != 6 or fields[0] != "PK_FW_IDENTITY_V1"
                    or fields[1] not in ("p4", "rp2040", "cc1312r")
                    or not re.fullmatch(r"v[0-9]+", fields[2])):
                continue
            version = version_text(fields[3])
            minimum = version_text(fields[5])
            # Build zero is a complete development record, but never a candidate.
            if not re.fullmatch(r"0|[1-9][0-9]*", fields[4]) or int(fields[4]) > 0xFFFFFFFF:
                continue
            records.append((fields, version, minimum))
        except (UnicodeDecodeError, ValueError):
            continue
    # Scanner format strings/prefix constants are not complete identity records.
    if len(records) != 1:
        raise ValueError("image must contain exactly one complete firmware identity record")
    fields, version, minimum = records[0]
    if fields[1] != component or fields[2] != "v5":
        raise ValueError("firmware identity role/profile mismatch")
    if semver(minimum)[0] != 5 or (component == "p4" and semver(version)[0] != 5):
        raise ValueError("V5 images require a V5 P4 compatibility identity")
    return {"component": component, "version": version,
            "build": build_number(fields[4]), "min_p4": minimum}


def validate_v5_build(build_dir: Path, version: str) -> None:
    """Cross-check actual image identity and binary layout, not file names."""
    version=normalize_version(version)
    if not re.fullmatch(r"v?5\.\d+\.\d+",version):
        raise ValueError("V5 requires an explicit 5.x.y firmware version")
    root=Path(__file__).resolve().parents[2]
    if str(root) not in sys.path: sys.path.insert(0,str(root))
    from tools.firmware_release.board_generation import check_pairing
    check_pairing(version,"v5",root)
    config=(build_dir/"config/sdkconfig.h").read_text("utf-8")
    selected=re.findall(r"^#define CONFIG_PK_BOARD_PROFILE_(V\d+) 1$",config,re.M)
    if selected!=["V5"]:
        raise ValueError("build sdkconfig must select V5 exclusively")
    metadata=json.loads((build_dir/"project_description.json").read_text("utf-8"))
    if metadata.get("project_version")!=version or metadata.get("project_name")!="pilot_kit_box":
        raise ValueError("build project/version metadata does not match requested V5 release")
    data=(build_dir/BUILD_PARTS["app"]).read_bytes()
    if len(data)<288 or len(data)>0x5f0000 or data[0]!=0xe9 or not data[1]:
        raise ValueError("invalid or oversized V5 ESP application image")
    if struct.unpack_from("<H",data,12)[0]!=18 or struct.unpack_from("<I",data,32)[0]!=0xabcd5432:
        raise ValueError("expected ESP32-P4 application descriptor in first segment")
    if struct.unpack_from("<I",data,28)[0]<256:
        raise ValueError("first segment cannot contain the application descriptor")
    def text_at(start: int) -> str:
        raw=data[start:start+32]
        if b"\0" not in raw: raise ValueError("unterminated application descriptor field")
        return raw.split(b"\0",1)[0].decode("utf-8")
    if text_at(48)!=version or text_at(80)!="pilot_kit_box":
        raise ValueError("actual application descriptor version/project mismatch")
    markers=re.findall(rb"PK_BOARD_PROFILE=[^\0]*\0",data)
    if markers!=[b"PK_BOARD_PROFILE=v5\0"]:
        raise ValueError("application must contain exactly one V5 board identity")
    identity=image_identity(data,"p4")
    if identity["version"]!=version_text(version):
        raise ValueError("candidate identity and actual P4 descriptor/version disagree")
    if semver(identity["min_p4"])>semver(identity["version"]):
        raise ValueError("candidate minimum P4 exceeds its own application version")
    table=(build_dir/BUILD_PARTS["partition_table"]).read_bytes()
    entries={}
    digest_seen=False
    for offset in range(0,len(table)-31,32):
        record=table[offset:offset+32]
        magic=struct.unpack_from("<H",record)[0]
        if magic==0xebeb:
            if record[16:]!=hashlib.md5(table[:offset]).digest():
                raise ValueError("partition table MD5 mismatch")
            digest_seen=True
            if any(value!=255 for value in table[offset+32:]):
                raise ValueError("unexpected data after partition table digest")
            break
        if magic!=0x50aa: raise ValueError("invalid partition table record")
        _,kind,sub,address,size,label,flags=struct.unpack("<HBBII16sI",record)
        name=label.split(b"\0",1)[0].decode("ascii")
        if name in entries: raise ValueError("duplicate partition label")
        entries[name]=(kind,sub,address,size,flags)
    expected={
        "nvs":(1,2,0x9000,0x6000,0),"phy_init":(1,1,0xf000,0x1000,0),
        "otadata":(1,0,0x10000,0x2000,0),"ota_0":(0,16,0x20000,0x5f0000,0),
        "ota_1":(0,17,0x610000,0x5f0000,0),"storage":(1,130,0xc10000,0xa00000,0),
    }
    if not digest_seen or entries!=expected:
        raise ValueError("V5 partition table does not match approved dual-slot/storage layout")


def prepare_v5_release(build_dir: Path, dist_dir: Path, version: str,
                       esptool_cmd: list[str] | None = None,
                       web_dir: Path | None = None) -> None:
    validate_v5_build(build_dir,version)
    outputs=require_build_outputs(build_dir)
    names=artifact_names(version,"v5")
    directory=dist_dir/"release"
    directory.mkdir(parents=True,exist_ok=True)
    bins=[]
    for key,source in outputs.items():
        target=directory/names[key];shutil.copy2(source,target);bins.append(target)
    factory=directory/names["factory"]
    subprocess.run(build_merge_bin_command(esptool_cmd or default_esptool_command(),
        outputs,factory,profile="v5"),check=True)
    manifest=build_manifest(version,names["factory"],"v5")
    manifest_release=directory/names["manifest"]
    write_json(manifest_release,manifest)
    readme=directory/names["readme"]
    readme.write_text(
        f"# Pilot Kit Box ESP32-P4 V5 ({normalize_version(version)}) 初始化与应用更新包\n\n"
        "适用于 **V5 扩展板（V5.3+）**，请勿跨代刷入 V3/V4 硬件。\n\n"
        "- **首次空板初始化（或重置全盘）**：通过网页烧板助手选 V5 按钮，或用 esptool 将 "
        f"`{names['factory']}` 从 `0x0` 写入（包含 bootloader@0x2000、分区表@0x8000、初始 otadata@0x10000、app@0x20000）。\n"
        f"- **日常保数据升级**：使用原始应用镜像 `{names['app']}`，经盒子「设置 → 固件维护」维护页走 SD 卡双槽 OTA 更新非活动槽。\n"
        "- **存储分区**：`/storage` 固定在 `0xC10000`（10 MiB）。\n"
        "- **注意**：本包只含 ESP32-P4 主固件，不含 ESP32-C6 hosted slave；RP2040 与 CC1312R 请使用同次 Release 附带的独立文件。\n",
        encoding="utf-8")
    checksum=directory/names["checksums"]
    write_checksums(checksum,[factory,*bins,manifest_release,readme])
    create_archive(directory/names["archive"],[factory,*bins,manifest_release,checksum,readme])
    if web_dir is not None and web_dir.is_dir():
        site_dir=dist_dir/"site"
        latest_dir=site_dir/"firmware"/BOARD_ID/"v5"/"latest"
        latest_dir.mkdir(parents=True,exist_ok=True)
        copy_web_assets(web_dir,site_dir)
        shutil.copy2(factory,latest_dir/names["factory"])
        write_json(latest_dir/names["manifest"],manifest)



def validate_rp_uf2_pair(raw: bytes, uf2: bytes) -> None:
    """Verify that the rescue UF2 encodes exactly the intended RP raw image."""
    if not uf2 or len(uf2)%512:
        raise ValueError("invalid UF2 size")
    count=len(uf2)//512
    chunks={}
    for at in range(0,len(uf2),512):
        block=uf2[at:at+512]
        magic0,magic1,flags,address,size,number,total,family=struct.unpack_from("<8I",block)
        if (magic0,magic1,flags,size,total,family)!=(0x0a324655,0x9e5d5157,0x2000,256,count,0xe48bff56) or struct.unpack_from("<I",block,508)[0]!=0x0ab16f30:
            raise ValueError("invalid RP2040 flash UF2 block")
        if number>=count or number in chunks or address!=0x10000000+number*256:
            raise ValueError("invalid/duplicate UF2 block address or number")
        chunks[number]=block[32:288]
    image=b"".join(chunks[number] for number in range(count))
    if len(image)!=((len(raw)+255)//256)*256 or image[:len(raw)]!=raw or any(image[len(raw):]):
        raise ValueError("UF2 payload does not match the supplied raw RP image")

def stage_v5_rp_release(build_dir: Path, dist_dir: Path, version: str) -> None:
    """Stage a checked V5 bin/UF2 pair. Version labels its P4 companion only."""
    version=normalize_version(version)
    if not re.fullmatch(r"v?5\.\d+\.\d+",version):
        raise ValueError("V5 RP staging requires a 5.x.y companion P4 version")
    cache=(build_dir/"CMakeCache.txt").read_text("utf-8")
    if re.findall(r"^PK_RF_FRONTEND:STRING=(.+)$",cache,re.M)!=["v5"]:
        raise ValueError("RP build cache must select v5 exclusively")
    raw=(build_dir/"adsb1090.bin").read_bytes()
    if re.findall(rb"PK_RF_FRONTEND=[^\0]*\0",raw)!=[b"PK_RF_FRONTEND=v5\0"]:
        raise ValueError("actual RP image must contain exactly one V5 frontend identity")
    uf2=(build_dir/"adsb1090.uf2").read_bytes()
    validate_rp_uf2_pair(raw,uf2)
    directory=dist_dir/"release"
    directory.mkdir(parents=True,exist_ok=True)
    prefix=f"{PRODUCT_SLUG}-rp2040-v5-for-esp32p4-{version}"
    outputs=[]
    for suffix in ("bin","uf2"):
        target=directory/f"{prefix}.{suffix}"
        shutil.copy2(build_dir/f"adsb1090.{suffix}",target);outputs.append(target)
    write_checksums(directory/f"{prefix}-SHA256SUMS.txt",outputs)
    site_rp=dist_dir/"site"/"firmware"/"rp2040"/"v5"/"latest"
    site_rp.mkdir(parents=True,exist_ok=True)
    shutil.copy2(build_dir/"adsb1090.uf2",site_rp/"adsb1090.uf2")

def default_esptool_command() -> list[str]:
    env_cmd = os.environ.get("ESPTOOL_CMD")
    if env_cmd:
        return shlex.split(env_cmd)

    path_cmd = shutil.which("esptool.py")
    if path_cmd:
        return [path_cmd]

    idf_tools = Path(os.environ.get("IDF_TOOLS_PATH", Path.home() / ".espressif" / "tools"))
    idf_python = idf_tools / "python" / "v6.0.1" / "venv" / "bin" / "python"
    if idf_python.is_file():
        return [str(idf_python), "-m", "esptool"]

    return [sys.executable, "-m", "esptool"]


def build_merge_bin_command(
    esptool_cmd: list[str],
    build_outputs: dict[str, Path | str],
    factory_path: Path | str,
    profile: str = "v4",
) -> list[str]:
    check_profile(profile)
    cmd = [
        *esptool_cmd,
        "--chip",
        CHIP_FAMILY,
        "merge-bin",
        "-o",
        str(factory_path),
        "--flash-mode",
        FLASH_MODE,
        "--flash-freq",
        FLASH_FREQ,
        "--flash-size",
        FLASH_SIZE,
    ]
    for key in ("bootloader", "partition_table", "app"):
        offset = "0x20000" if profile == "v5" and key == "app" else MERGE_OFFSETS[key]
        cmd.extend([offset, str(build_outputs[key])])
    return cmd


def run_merge_bin(
    build_outputs: dict[str, Path],
    factory_path: Path,
    esptool_cmd: list[str] | None = None,
) -> None:
    cmd = build_merge_bin_command(
        esptool_cmd=esptool_cmd or default_esptool_command(),
        build_outputs=build_outputs,
        factory_path=factory_path,
    )
    subprocess.run(cmd, check=True)


def write_json(path: Path, data: dict) -> None:
    path.write_text(json.dumps(data, indent=2, sort_keys=True) + "\n", "utf-8")


def write_release_readme(
    path: Path, version: str, names: dict[str, str], profile: str
) -> None:
    label = BOARD_PROFILE_LABELS[check_profile(profile)]
    other = [p for p in BOARD_PROFILES if p != profile][0]
    path.write_text(
        "\n".join(
            [
                f"# {PRODUCT_NAME} {CHIP_FAMILY} {normalize_version(version)} — {label}",
                "",
                f"这个压缩包**只适用于 {label} 扩展板**，用于给已经出厂预刷 C6 协处理器的",
                "Pilot Kit Box 更新 P4 主固件。",
                "",
                "## ⚠️ 先确认板型",
                "",
                "v3 与 v4 板系把 IMU 贴在相差 90° 的角度上，固件按板系换算姿态。",
                "**刷错板型不会报错**：地平仪照样有姿态、照样跟着动，只是横滚整体偏 90°，",
                "桌上不容易看出来。",
                "",
                f"另一版在同一个 release 里，文件名带 `{other}`。",
                "刷完开机后，串口日志里 `imu: board profile ...` 那一行会显示实际生效的板型。",
                "",
                "## 推荐给普通用户",
                "",
                f"- 使用网页刷写：打开 GitHub Pages 刷机页，选 **{label}** 那个按钮，",
                f"  页面会读取 `{names['manifest']}`。",
                f"- 网页刷写使用 `{names['factory']}`，刷写地址为 `0x0`。",
                "",
                "## 给维护者排障",
                "",
                f"- bootloader: `{names['bootloader']}` @ `0x2000`",
                f"- partition table: `{names['partition_table']}` @ `0x8000`",
                f"- app: `{names['app']}` @ `0x10000`",
                "",
                "注意：这只更新 ESP32-P4 主固件，不更新 ESP32-C6 hosted slave 固件。",
                "",
            ]
        ),
        "utf-8",
    )


def write_checksums(path: Path, files: list[Path]) -> None:
    lines = [f"{sha256_file(file)}  {file.name}" for file in files]
    path.write_text("\n".join(lines) + "\n", "utf-8")


def create_archive(path: Path, files: list[Path]) -> None:
    with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for file in files:
            archive.write(file, arcname=file.name)


def copy_web_assets(web_dir: Path, site_dir: Path) -> None:
    if not web_dir.is_dir():
        raise FileNotFoundError(f"web asset directory not found: {web_dir}")
    site_dir.mkdir(parents=True, exist_ok=True)
    for item in web_dir.iterdir():
        target = site_dir / item.name
        if item.is_file():
            shutil.copy2(item, target)
        elif item.is_dir():
            # 冻结的 v3 资产藏在 firmware/esp32p4/v3/latest/ 这类多层目录里，
            # 只搬顶层文件会让首个 v4-only 发布后的刷机页 v3 按钮 404。
            # dirs_exist_ok=True 保持 prepare 的增量、不清理契约。
            shutil.copytree(item, target, dirs_exist_ok=True)


def prepare_release(
    build_dir: Path,
    dist_dir: Path,
    web_dir: Path,
    version: str,
    profile: str,
    esptool_cmd: list[str] | None = None,
) -> None:
    version = normalize_version(version)
    profile = check_profile(profile)
    if profile == "v5":
        prepare_v5_release(build_dir,dist_dir,version,esptool_cmd,web_dir=web_dir)
        return
    names = artifact_names(version, profile)
    build_outputs = require_build_outputs(build_dir)

    release_dir = dist_dir / "release"
    site_dir = dist_dir / "site"
    # 每个板型一个 latest 目录。故意**不**再生成不带板型的
    # firmware/esp32p4/latest/：那条路径等于给刷机页留一个"默认刷 V4.3"的
    # 大按钮，V3.9 用户点下去不会有任何提示。
    latest_dir = site_dir / "firmware" / BOARD_ID / profile / "latest"
    release_dir.mkdir(parents=True, exist_ok=True)
    latest_dir.mkdir(parents=True, exist_ok=True)

    copied_bins = {
        "bootloader": release_dir / names["bootloader"],
        "partition_table": release_dir / names["partition_table"],
        "app": release_dir / names["app"],
    }
    for key, target in copied_bins.items():
        shutil.copy2(build_outputs[key], target)

    factory_release = release_dir / names["factory"]
    run_merge_bin(build_outputs, factory_release, esptool_cmd=esptool_cmd)

    manifest = build_manifest(version, names["factory"], profile)
    manifest_release = release_dir / names["manifest"]
    write_json(manifest_release, manifest)

    readme = release_dir / names["readme"]
    write_release_readme(readme, version, names, profile)

    checksum = release_dir / names["checksums"]
    checksum_inputs = [
        factory_release,
        copied_bins["bootloader"],
        copied_bins["partition_table"],
        copied_bins["app"],
        manifest_release,
    ]
    write_checksums(checksum, checksum_inputs)

    archive_path = release_dir / names["archive"]
    create_archive(
        archive_path,
        [factory_release, *copied_bins.values(), manifest_release, checksum, readme],
    )

    copy_web_assets(web_dir, site_dir)
    shutil.copy2(factory_release, latest_dir / names["factory"])
    write_json(latest_dir / names["manifest"], manifest)


def patch_v5_sdkconfig(sdkconfig_path: Path, version: str, build_num: str) -> None:
    """Write explicit V5 version and build number into sdkconfig before idf.py build."""
    if not re.fullmatch(r"[1-9][0-9]*", build_num) or int(build_num) > 0xFFFFFFFF:
        raise ValueError(f"invalid V5 build number: {build_num}")
    if not re.fullmatch(r"v?5\.\d+\.\d+", version):
        raise ValueError(f"invalid V5 version: {version}")
    prefixes = (
        "CONFIG_PK_FW_BUILD_NUMBER=",
        "CONFIG_APP_PROJECT_VER=",
        "CONFIG_APP_PROJECT_VER_FROM_CONFIG=",
        "# CONFIG_APP_PROJECT_VER_FROM_CONFIG ",
    )
    lines = [
        line for line in sdkconfig_path.read_text("utf-8").splitlines()
        if not line.startswith(prefixes)
    ]
    lines.extend([
        "CONFIG_APP_PROJECT_VER_FROM_CONFIG=y",
        f'CONFIG_APP_PROJECT_VER="{version}"',
        f"CONFIG_PK_FW_BUILD_NUMBER={build_num}",
    ])
    sdkconfig_path.write_text("\n".join(lines) + "\n", "utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Package Pilot Kit Box ESP32-P4 firmware release assets."
    )
    parser.add_argument("--build-dir", type=Path)
    parser.add_argument("--rp-build-dir", type=Path)
    parser.add_argument("--stage-rp-only", action="store_true", help="Validate and stage a V5 RP bin/UF2 pair; no publishing")
    parser.add_argument("--patch-v5-sdkconfig", nargs=3, metavar=("SDKCONFIG", "VERSION", "BUILD_NUM"),
                        help="Patch V5 project version and build number in sdkconfig without shell single quotes")
    parser.add_argument("--dist-dir", type=Path)
    parser.add_argument("--web-dir", type=Path, default=Path("web/flasher"))
    parser.add_argument(
        "--board-profile",
        choices=list(BOARD_PROFILES),
        help="扩展板板型。必须显式给出：两版产物同名会互相覆盖，"
             "而且刷错板型只表现为姿态偏 90°，不会报错。",
    )
    parser.add_argument(
        "--version",
        help="Version label used for release assets; defaults to firmware/version.txt.",
    )
    parser.add_argument(
        "--esptool-cmd",
        help="Optional esptool command prefix, for example: 'python -m esptool'.",
    )
    args = parser.parse_args()

    if args.patch_v5_sdkconfig:
        sdk_path, ver, bnum = args.patch_v5_sdkconfig
        patch_v5_sdkconfig(Path(sdk_path), ver, bnum)
        return 0
    if not args.dist_dir or not args.board_profile:
        parser.error("--dist-dir and --board-profile are required")

    if args.stage_rp_only:
        if args.board_profile != "v5" or not args.rp_build_dir or not args.version:
            parser.error("RP staging requires --board-profile v5, --rp-build-dir and --version")
        stage_v5_rp_release(args.rp_build_dir,args.dist_dir,args.version)
        return 0
    if not args.build_dir:
        parser.error("--build-dir is required for P4 packaging")
    prepare_release(
        build_dir=args.build_dir,
        dist_dir=args.dist_dir,
        web_dir=args.web_dir,
        version=args.version or default_version(),
        profile=args.board_profile,
        esptool_cmd=shlex.split(args.esptool_cmd) if args.esptool_cmd else None,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
