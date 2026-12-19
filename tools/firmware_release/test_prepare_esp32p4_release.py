import json
import os
import hashlib
import struct
import re
import shlex
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from . import prepare_esp32p4_release as release


REPO_ROOT = Path(__file__).resolve().parents[2]


class Esp32p4ReleasePlanTest(unittest.TestCase):
    def test_default_version_reads_firmware_version_file(self):
        self.assertEqual(release.default_version(), "v4.12.0")

    def test_default_version_generation_tracks_v4_board_silk(self):
        # v4 公开线的版本 major 必须等于 v4 板丝印板代（现值 V4.12 → 4）。
        from . import board_generation as bg

        self.assertEqual(
            bg.parse_version_major(release.default_version()),
            bg.silk_generation(bg.pcb_path_for_major(REPO_ROOT, 4)),
        )

    def test_normalize_version_strips_board_tag_prefix(self):
        self.assertEqual(release.normalize_version("refs/tags/esp32p4-v0.8.0"), "v0.8.0")

    def test_artifact_names_include_board_id(self):
        # 产物按扩展板板型拆成两套，profile 成为必填参数。
        names = release.artifact_names("v1.2.3", profile="v4")

        self.assertEqual(
            names["factory"],
            "pilot-kit-box-esp32p4-v4-v1.2.3-factory.bin",
        )
        self.assertEqual(
            names["archive"],
            "pilot-kit-box-esp32p4-v4-v1.2.3.zip",
        )
        self.assertTrue(all("esp32p4" in value for value in names.values()))

    def test_artifact_names_reject_an_unknown_profile(self):
        with self.assertRaises(ValueError):
            release.artifact_names("v1.2.3", profile="v9_9")

    def test_manifest_targets_esp32p4_merged_binary_at_offset_zero(self):
        manifest = release.build_manifest(
            version="v1.2.3",
            factory_path="pilot-kit-box-esp32p4-v1.2.3-factory.bin",
        )

        build = manifest["builds"][0]
        self.assertEqual(build["chipFamily"], "ESP32-P4")
        self.assertFalse(build["improv"])
        self.assertEqual(
            build["parts"],
            [
                {
                    "path": "pilot-kit-box-esp32p4-v1.2.3-factory.bin",
                    "offset": 0,
                }
            ],
        )

    def test_manifest_is_serializable_json(self):
        manifest = release.build_manifest(
            version="v1.2.3",
            factory_path="pilot-kit-box-esp32p4-v1.2.3-factory.bin",
        )

        encoded = json.dumps(manifest, sort_keys=True)

        self.assertIn('"ESP32-P4"', encoded)
        self.assertIn("pilot-kit-box-esp32p4-v1.2.3-factory.bin", encoded)

    def test_merge_command_accepts_explicit_esptool_prefix(self):
        command = release.build_merge_bin_command(
            esptool_cmd=["/idf/python", "-m", "esptool"],
            build_outputs={
                "bootloader": "/build/bootloader.bin",
                "partition_table": "/build/partition-table.bin",
                "app": "/build/app.bin",
            },
            factory_path="/dist/pilot-kit-box-esp32p4-v1.2.3-factory.bin",
        )

        self.assertEqual(command[:5], ["/idf/python", "-m", "esptool", "--chip", "ESP32-P4"])
        self.assertIn("merge-bin", command)
        self.assertIn("0x2000", command)
        self.assertIn("0x8000", command)
        self.assertIn("0x10000", command)

    def test_release_workflow_injects_version_into_firmware_build(self):
        workflow = REPO_ROOT / ".github" / "workflows" / "release-esp32p4-firmware.yml"

        text = workflow.read_text("utf-8")

        self.assertIn('RELEASE_VERSION="${{ env.RELEASE_VERSION }}"', text)
        self.assertIn('RELEASE_VERSION="${RELEASE_VERSION#esp32p4-}"', text)
        self.assertLess(
            text.index('RELEASE_VERSION="${{ env.RELEASE_VERSION }}"'),
            text.index('RELEASE_VERSION="${RELEASE_VERSION#esp32p4-}"'),
        )
        # 判语义不判措辞：构建命令现在在两个板型的循环里，前缀是
        # `idf.py -B "build_${profile}" ... \` 续行，绑死整行会误杀正确实现。
        self.assertIn('-DPROJECT_VER="$RELEASE_VERSION" build', text)
        self.assertNotIn("bash -lc", text)

    def test_cmake_preserves_explicit_release_version(self):
        cmake = REPO_ROOT / "firmware" / "CMakeLists.txt"
        text = cmake.read_text("utf-8")

        self.assertIn(
            'if(NOT DEFINED PROJECT_VER OR PROJECT_VER STREQUAL "")',
            text,
        )

    def test_release_workflow_exports_pages_site_without_deploying_pages(self):
        workflow = REPO_ROOT / ".github" / "workflows" / "release-esp32p4-firmware.yml"

        text = workflow.read_text("utf-8")

        self.assertIn("name: pilot-kit-box-esp32p4-pages-site", text)
        self.assertIn("path: dist/site", text)
        self.assertNotIn("actions/configure-pages", text)
        self.assertNotIn("actions/upload-pages-artifact", text)
        self.assertNotIn("actions/deploy-pages", text)
        self.assertNotIn("environment:\n      name: github-pages", text)

    def test_pages_workflow_deploys_site_artifact_from_release_run(self):
        workflow = REPO_ROOT / ".github" / "workflows" / "deploy-esp32p4-pages.yml"

        text = workflow.read_text("utf-8")

        self.assertIn("workflow_run:", text)
        self.assertIn("Release ESP32-P4 firmware", text)
        self.assertIn("actions: read", text)
        self.assertIn("actions/download-artifact@v4", text)
        self.assertIn("name: pilot-kit-box-esp32p4-pages-site", text)
        self.assertIn(
            "run-id: ${{ github.event_name == 'workflow_run' && github.event.workflow_run.id || github.event.inputs.run_id }}",
            text,
        )
        self.assertIn("actions/upload-pages-artifact@v4", text)
        self.assertIn("actions/deploy-pages@v4", text)
        self.assertIn("environment:\n      name: github-pages", text)

    def test_release_workflow_writes_notes_outside_docker_owned_dist(self):
        workflow = REPO_ROOT / ".github" / "workflows" / "release-esp32p4-firmware.yml"

        text = workflow.read_text("utf-8")

        self.assertIn('notes="${RUNNER_TEMP}/RELEASE_NOTES-esp32p4.md"', text)
        self.assertNotIn('notes="dist/release/RELEASE_NOTES-esp32p4.md"', text)

    def test_firmware_update_docs_explain_version_source(self):
        docs = REPO_ROOT / "docs" / "firmware_update.md"

        text = docs.read_text("utf-8")

        self.assertIn("firmware/version.txt", text)
        self.assertIn("PROJECT_VER", text)

    def test_readme_points_to_public_firmware_updater(self):
        readme = REPO_ROOT / "README.md"

        text = readme.read_text("utf-8")

        self.assertIn("https://updater.pilotkit.app", text)

    # --- 板型与版本配对：一个版本号只属于一个板代 -----------------------
    #
    # major=板代（v4.x.y 只编 v4；v0.9.z 只编 v3 维护），由
    # tools/firmware_release/board_generation.py 单点裁决。发布侧仍保留
    # 双板型打包能力（prepare 工具），供 v3 应急维护手动触发。

    def test_artifact_names_are_namespaced_per_board_profile(self):
        v39 = release.artifact_names("v1.2.3", profile="v3")
        v43 = release.artifact_names("v1.2.3", profile="v4")

        # 每个产物名都必须带板型，否则两套会互相覆盖。
        for key in v39:
            with self.subTest(key=key):
                self.assertIn("v3", v39[key], f"{key} 没带板型")
                self.assertIn("v4", v43[key], f"{key} 没带板型")
                self.assertNotEqual(v39[key], v43[key])

        self.assertEqual(
            v43["factory"], "pilot-kit-box-esp32p4-v4-v1.2.3-factory.bin"
        )
        self.assertEqual(v39["manifest"], "manifest-esp32p4-v3.json")

    def test_board_profiles_match_the_firmware_kconfig_choice(self):
        # 发布侧的板型清单必须和固件 Kconfig 的 choice 一一对应，不能各写各的。
        kconfig = (
            REPO_ROOT / "firmware" / "main" / "Kconfig.projbuild"
        ).read_text("utf-8")
        for profile in release.BOARD_PROFILES:
            with self.subTest(profile=profile):
                self.assertIn(
                    f"config PK_BOARD_PROFILE_{profile.upper()}", kconfig
                )
                fragment = REPO_ROOT / "firmware" / f"sdkconfig.defaults.{profile}"
                self.assertTrue(fragment.is_file(), f"缺少 {fragment.name}")
        self.assertEqual(list(release.BOARD_PROFILES), ["v3", "v4", "v5"])

    def test_release_workflow_builds_profile_matching_version_major(self):
        workflow = REPO_ROOT / ".github" / "workflows" / "release-esp32p4-firmware.yml"
        text = workflow.read_text("utf-8")

        # 板型来自守卫 step 的输出（规则单点在 board_generation 模块），
        # 不再是写死的 'v3 v4' 双编。
        self.assertIn("for profile in ${BOARD_PROFILES}", text)
        self.assertIn('BOARD_PROFILES="${{ steps.profile.outputs.profile }}"', text)
        self.assertIn("board_generation profile-for-version", text)
        self.assertIn("board_generation check", text)
        self.assertNotIn("'v3 v4'", text)

        # 独立 build 目录：共用一个会留下上一版的 .o，症状是"改了没生效"。
        self.assertIn('-B "build_${profile}"', text)
        self.assertIn('-DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.${profile}"', text)
        self.assertIn('-DSDKCONFIG="build_${profile}/sdkconfig"', text)
        self.assertIn('--build-dir "build_${profile}"', text)
        self.assertIn('--board-profile "${profile}"', text)

        # 构建产物必须被验证真的带上了选定板型，而不是悄悄回落到 Kconfig 默认。
        self.assertIn("CONFIG_PK_BOARD_PROFILE_${upper}", text)
        self.assertIn("config/sdkconfig.h", text)

        # 数量兜底保留：单板型时正好 1。
        self.assertIn("-factory.bin | wc -l", text)

        # 旧的单板型构建路径不能留着，否则会悄悄多产出一份没板型标识的固件。
        self.assertNotIn("idf.py set-target esp32p4\n", text)
        self.assertNotIn("--build-dir build \\", text)

    def test_release_workflow_can_build_one_profile_on_demand(self):
        workflow = REPO_ROOT / ".github" / "workflows" / "release-esp32p4-firmware.yml"
        text = workflow.read_text("utf-8")

        # 手动触发仍可选板型，但 both 已废除：一个版本号只属于一个板代。
        self.assertIn("board_profile:", text)
        self.assertIn("type: choice", text)
        self.assertIn("- v4", text)
        self.assertIn("- v3", text)
        self.assertNotIn("- both", text)
        self.assertIn("default: v4", text)
        # 构建循环仍消费 BOARD_PROFILES 变量。
        self.assertIn("BOARD_PROFILES", text)

    def test_pages_only_uploaded_for_v4_profile_builds(self):
        """Pages 只随 v4 构建上传。

        v3 应急维护构建只出 Release 资产：若它覆盖 Pages 站点，v4 用户的
        刷机页就没了（站点上的 v3 按钮指向仓库内冻结的 v0.9.0 资产）。
        """
        workflow = REPO_ROOT / ".github" / "workflows" / "release-esp32p4-firmware.yml"
        text = workflow.read_text("utf-8")

        # 条件必须锚定在 Upload Pages 那一步上：全局 assertIn 会被别的
        # 无关位置出现同款字符串骗过，切片区间锁死它属于这一步。
        gate = text.index("name: Upload Pages site artifact")
        gate_end = text.index("name: Verify release tag matches built commit")
        # Pages 同时支持 v5 与 v4（各自保留另一代最新已发布资产，v3 应急维护不覆盖站点）。
        self.assertIn(
            "if: steps.profile.outputs.profile == 'v5' || steps.profile.outputs.profile == 'v4'",
            text[gate:gate_end],
        )
        # 一个版本号只属于一个板代后不再有"半套构建"概念。
        self.assertNotIn("BUILD_IS_COMPLETE", text)
        # Release 发布门禁保留：tag 推送或显式 commit_id 重编（v5/v4/v3 均可发 Release，但 Pages 仅限 v4）。
        self.assertIn(
            "if: startsWith(github.ref, 'refs/tags/') || inputs.commit_id != ''",
            text,
        )

    def test_pages_workflow_skips_runs_without_a_site_artifact(self):
        """单板型验证构建不产出站点产物，Pages 部署要安静跳过而不是报红。

        每次单板型构建都让 Pages 工作流失败一次，会把人训练成无视红叉。
        """
        workflow = REPO_ROOT / ".github" / "workflows" / "deploy-esp32p4-pages.yml"
        text = workflow.read_text("utf-8")

        self.assertIn("actions/runs/", text)
        self.assertIn("GITHUB_OUTPUT", text)
        self.assertIn("steps.site_artifact.outputs.found == 'true'", text)

    def test_v3_flasher_assets_are_frozen_in_repo(self):
        """刷机页 v3 按钮指向仓库内冻结的 v0.9.0 资产（v4-only 发布不冲掉它）。"""
        latest = REPO_ROOT / "web" / "flasher" / "firmware" / "esp32p4" / "v3" / "latest"
        manifest = latest / "manifest-esp32p4-v3.json"
        factory = latest / "pilot-kit-box-esp32p4-v3-v0.9.0-factory.bin"

        self.assertTrue(manifest.is_file(), manifest)
        self.assertTrue(factory.is_file(), factory)
        self.assertIn("pilot-kit-box-esp32p4-v3-v0.9.0-factory.bin", manifest.read_text("utf-8"))

    def test_flasher_page_makes_the_user_pick_a_board_profile(self):
        page = (REPO_ROOT / "web" / "flasher" / "index.html").read_text("utf-8")

        for profile in ("v3", "v4"):
            with self.subTest(profile=profile):
                self.assertIn(
                    f"firmware/esp32p4/{profile}/latest/manifest-esp32p4-{profile}.json",
                    page,
                )
        # 不能再有一个不带板型的 manifest —— 那就是"点大按钮默认刷 V4.3"，
        # V3.9 用户会静默刷错。
        self.assertNotIn('manifest="firmware/esp32p4/latest/', page)
        self.assertNotIn("manifest-esp32p4.json", page)
        # 页面必须写清楚选错的后果，不能只摆两个按钮。
        self.assertIn("90", page)

    def test_flasher_page_uses_shared_svg_icon(self):
        page = REPO_ROOT / "web" / "flasher" / "index.html"
        icon = REPO_ROOT / "web" / "flasher" / "favicon.svg"

        text = page.read_text("utf-8")

        self.assertTrue(icon.is_file())
        self.assertIn('<link rel="icon" type="image/svg+xml" href="favicon.svg" />', text)
        self.assertIn('<img src="favicon.svg" alt="" />', text)

    def test_prepare_release_leaves_rp2040_site_assets_alone(self):
        """prepare 不得清理或覆盖 dist/site/firmware/rp2040。

        RP2040 UF2 由 release workflow 在 P4 构建之后拷入
        dist/site/firmware/rp2040/latest/（prepare 本身不产 rp2040 文件）。
        prepare 是增量式的：mkdir(exist_ok=True) + 逐文件 copy，从不删
        dist。这里用一个真实的 prepare_release 运行把这个契约锁死——
        哪天有人给它加了清理逻辑，先红的是这条。
        """
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            build_dir = root / "build_v3"
            build_dir.mkdir()
            for name in (
                "bootloader/bootloader.bin",
                "partition_table/partition-table.bin",
                "pilot_kit_box.bin",
            ):
                part = build_dir / name
                part.parent.mkdir(parents=True, exist_ok=True)
                part.write_bytes(b"bin")
            web_dir = root / "web"
            web_dir.mkdir()
            (web_dir / "index.html").write_text("<html></html>", "utf-8")

            dist = root / "dist"
            sentry = dist / "site" / "firmware" / "rp2040" / "latest" / "adsb1090.uf2"
            sentry.parent.mkdir(parents=True)
            sentry.write_bytes(b"RP2040")

            # 假 esptool：拿到 -o 参数后生成空 factory bin，免去真跑 esptool。
            fake_esptool = [
                sys.executable,
                "-c",
                "import sys; open(sys.argv[sys.argv.index('-o') + 1], 'wb').close()",
            ]
            release.prepare_release(
                build_dir=build_dir,
                dist_dir=dist,
                web_dir=web_dir,
                version="v1.2.3",
                profile="v3",
                esptool_cmd=fake_esptool,
            )

            # rp2040 文件原样幸存（内容逐字节一致，不是被同名新文件覆盖）。
            self.assertEqual(sentry.read_bytes(), b"RP2040")
            # 同一次运行里 P4 产物也在：上传时两者必须共存于同一个 site。
            self.assertTrue(
                (dist / "site" / "firmware" / "esp32p4" / "v3" / "latest"
                 / "manifest-esp32p4-v3.json").is_file()
            )

    def test_prepare_release_copies_nested_web_dirs_into_site(self):
        """prepare 必须递归复制 web_dir 的子目录，冻结 v3 资产才能进站点。

        仓库里冻结的 v0.9.0 v3 资产放在 web/flasher/firmware/esp32p4/v3/latest/
        这个多层目录里。如果 copy 只搬 web_dir 顶层文件，首个 v4-only 发布
        之后的刷机页 v3 按钮就会 404——站点上没有那份 manifest 和 factory bin。
        """
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            build_dir = root / "build_v4"
            build_dir.mkdir()
            for name in (
                "bootloader/bootloader.bin",
                "partition_table/partition-table.bin",
                "pilot_kit_box.bin",
            ):
                part = build_dir / name
                part.parent.mkdir(parents=True, exist_ok=True)
                part.write_bytes(b"bin")
            web_dir = root / "web"
            frozen = web_dir / "firmware" / "esp32p4" / "v3" / "latest"
            frozen.mkdir(parents=True)
            (web_dir / "index.html").write_text("<html></html>", "utf-8")
            frozen_manifest = frozen / "manifest-esp32p4-v3.json"
            frozen_manifest.write_text(
                json.dumps(
                    {
                        "name": "Pilot Kit Box ESP32-P4 v3 board",
                        "builds": [
                            {
                                "parts": [
                                    {
                                        "path": "pilot-kit-box-esp32p4-v3-v0.9.0-factory.bin",
                                        "offset": 0,
                                    }
                                ]
                            }
                        ],
                    }
                ),
                "utf-8",
            )

            dist = root / "dist"
            fake_esptool = [
                sys.executable,
                "-c",
                "import sys; open(sys.argv[sys.argv.index('-o') + 1], 'wb').close()",
            ]
            release.prepare_release(
                build_dir=build_dir,
                dist_dir=dist,
                web_dir=web_dir,
                version="v1.2.3",
                profile="v4",
                esptool_cmd=fake_esptool,
            )

            copied = dist / "site" / "firmware" / "esp32p4" / "v3" / "latest" / "manifest-esp32p4-v3.json"
            self.assertTrue(copied.is_file(), copied)
            self.assertIn(
                "pilot-kit-box-esp32p4-v3-v0.9.0-factory.bin",
                copied.read_text("utf-8"),
            )


class V5ReleaseFoundationTest(unittest.TestCase):
    def v5_build(self, root):
        build=root/"build_v5"
        (build/"config").mkdir(parents=True)
        (build/"config/sdkconfig.h").write_text("#define CONFIG_PK_BOARD_PROFILE_V5 1\n")
        (build/"project_description.json").write_text(json.dumps({"project_name":"pilot_kit_box","project_version":"v5.0.0"}))
        (build/"bootloader").mkdir()
        (build/"bootloader/bootloader.bin").write_bytes(b"boot")
        (build/"partition_table").mkdir()
        entries=[]
        for label,kind,sub,offset,size in [
            ("nvs",1,2,0x9000,0x6000),("phy_init",1,1,0xf000,0x1000),
            ("otadata",1,0,0x10000,0x2000),("ota_0",0,16,0x20000,0x5f0000),
            ("ota_1",0,17,0x610000,0x5f0000),("storage",1,130,0xc10000,0xa00000)]:
            entries.append(struct.pack("<HBBII16sI",0x50aa,kind,sub,offset,size,label.encode(),0))
        table=b"".join(entries)
        table+=b"\xeb\xeb"+b"\xff"*14+hashlib.md5(table).digest()
        (build/"partition_table/partition-table.bin").write_bytes(table+b"\xff"*(0xc00-len(table)))
        app=bytearray(400)
        app[0]=0xe9;app[1]=1;struct.pack_into("<H",app,12,18)
        struct.pack_into("<II",app,24,0x3f400020,len(app)-32)
        struct.pack_into("<I",app,32,0xabcd5432)
        app[48:56]=b"v5.0.0\0\0";app[80:94]=b"pilot_kit_box\0"
        app[300:320]=b"PK_BOARD_PROFILE=v5\0"
        (build/"pilot_kit_box.bin").write_bytes(app+b"PK_FW_IDENTITY_V1|p4|v5|5.0.0|1|5.0.0\0")
        return build

    def test_v5_binary_identity_version_and_partition_validation(self):
        with tempfile.TemporaryDirectory() as tmp:
            build=self.v5_build(Path(tmp))
            release.validate_v5_build(build,"v5.0.0")
            with self.assertRaises(ValueError):release.validate_v5_build(build,"v4.12.0")
            app_path=build/"pilot_kit_box.bin";original=app_path.read_bytes()
            for start,replacement in [(48,b"v4.0.0"),(300,b"PK_BOARD_PROFILE=v4\0"),(12,b"\x09\x00")]:
                mutated=bytearray(original);mutated[start:start+len(replacement)]=replacement;app_path.write_bytes(mutated)
                with self.assertRaises(ValueError):release.validate_v5_build(build,"v5.0.0")
            app_path.write_bytes(original)
            (build/"config/sdkconfig.h").write_text("#define CONFIG_PK_BOARD_PROFILE_V4 1\n")
            with self.assertRaises(ValueError):release.validate_v5_build(build,"v5.0.0")
            (build/"config/sdkconfig.h").write_text("#define CONFIG_PK_BOARD_PROFILE_V5 1\n")
            table=build/"partition_table/partition-table.bin";raw=bytearray(table.read_bytes())
            struct.pack_into("<I",raw,3*32+4,0x10000)
            raw[6*32+16:7*32]=hashlib.md5(raw[:6*32]).digest()
            table.write_bytes(raw)
            with self.assertRaises(ValueError):release.validate_v5_build(build,"v5.0.0")

    def test_v5_initialization_rejects_missing_or_invalid_candidate_identity(self):
        marker=b"PK_FW_IDENTITY_V1|p4|v5|5.0.0|1|5.0.0\0"
        with tempfile.TemporaryDirectory() as tmp:
            build=self.v5_build(Path(tmp));app=build/"pilot_kit_box.bin";original=app.read_bytes()
            bad=[b"",marker.replace(b"|1|",b"|0|"),marker+marker.replace(b"|1|",b"|0|"),
                 marker.replace(b"|p4|",b"|rp2040|"),marker.replace(b"|v5|",b"|v4|"),
                 marker.replace(b"|5.0.0|1|",b"|5.0.1|1|"),
                 marker.replace(b"|1|5.0.0",b"|1|6.0.0"),
                 marker.replace(b"|1|5.0.0",b"|1|5.0.1"),marker[:-1]]
            for identity in bad:
                with self.subTest(identity=identity):
                    app.write_bytes(original.replace(marker,identity))
                    with self.assertRaises(ValueError):release.validate_v5_build(build,"v5.0.0")
                    with self.assertRaises(ValueError):release.prepare_v5_release(build,Path(tmp)/"dist","v5.0.0")
            app.write_bytes(original)
            release.validate_v5_build(build,"v5.0.0")

    def test_v5_package_generates_web_manifest_and_preserves_legacy_paths(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);build=self.v5_build(root);dist=root/"dist"
            fake=[sys.executable,"-c","import sys;open(sys.argv[sys.argv.index('-o')+1],'wb').write(b'factory')"]
            release.prepare_release(build,dist,REPO_ROOT/"web"/"flasher","v5.0.0","v5",fake)
            names=release.artifact_names("v5.0.0","v5")
            self.assertTrue((dist/"release"/names["archive"]).is_file())
            self.assertEqual((dist/"release"/names["app"]).read_bytes(),(build/"pilot_kit_box.bin").read_bytes())
            self.assertTrue((dist/"release"/names["manifest"]).is_file())
            self.assertTrue((dist/"site"/"firmware"/"esp32p4"/"v5"/"latest"/names["manifest"]).is_file())
            self.assertTrue((dist/"site"/"firmware"/"esp32p4"/"v5"/"latest"/names["factory"]).is_file())
            self.assertFalse((dist/"site"/"firmware"/"esp32p4"/"v4"/"latest").exists())
            readme=(dist/"release"/names["readme"]).read_text()
            self.assertIn("0x20000",readme)
            self.assertIn("维护页",readme)
            self.assertIn("非活动槽",readme)

    def test_v5_names_and_legacy_web_contract_are_separate(self):
        names=release.artifact_names("v5.0.0","v5")
        self.assertIn("-v5-v5.0.0-",names["factory"])
        manifest=release.build_manifest("v5.0.0",names["factory"],"v5")
        self.assertEqual(manifest["version"],"v5.0.0")
        self.assertFalse(manifest["new_install_prompt_erase"])
        self.assertEqual(manifest["builds"][0]["parts"][0]["path"],names["factory"])

    def test_v5_merge_app_offset_is_not_factory_legacy_offset(self):
        command=release.build_merge_bin_command(["esptool"],
            {"bootloader":"boot.bin","partition_table":"part.bin","app":"app.bin"},
            "factory.bin",profile="v5")
        self.assertEqual(command[command.index("app.bin")-1],"0x20000")
        self.assertNotIn("0x10000",command)

    def test_rp_v5_requires_actual_profile_and_matching_uf2(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);build=root/"rp";build.mkdir()
            (build/"CMakeCache.txt").write_text("PK_RF_FRONTEND:STRING=v5\n")
            raw=b"boot"+b"PK_RF_FRONTEND=v5\0"+bytes(700)
            def write_uf2(data):
                payload=data+b"\0"*((-len(data))%256)
                blocks=[];count=len(payload)//256
                for number in range(count):
                    header=struct.pack("<8I",0x0a324655,0x9e5d5157,0x2000,
                        0x10000000+number*256,256,number,count,0xe48bff56)
                    blocks.append(header+payload[number*256:(number+1)*256]+bytes(220)+struct.pack("<I",0x0ab16f30))
                (build/"adsb1090.uf2").write_bytes(b"".join(blocks))
            (build/"adsb1090.bin").write_bytes(raw);write_uf2(raw)
            release.stage_v5_rp_release(build,root/"dist","v5.0.0")
            files=list((root/"dist/release").glob("*rp2040*v5*"))
            self.assertTrue(any(p.suffix==".uf2" for p in files))
            write_uf2(b"bad"+raw[3:])
            with self.assertRaises(ValueError):release.stage_v5_rp_release(build,root/"bad-dist","v5.0.0")
            self.assertFalse((root/"bad-dist").exists())
            (build/"adsb1090.bin").write_bytes(raw.replace(b"FRONTEND=v5",b"FRONTEND=v4"));write_uf2((build/"adsb1090.bin").read_bytes())
            with self.assertRaises(ValueError):release.stage_v5_rp_release(build,root/"bad-dist","v5.0.0")

    def test_workflow_native_version_injection_changes_sdkconfig(self):
        text=(REPO_ROOT/".github/workflows/release-esp32p4-firmware.yml").read_text()
        line=next(x.strip() for x in text.splitlines() if x.strip().startswith("python -c 'import pathlib,re,sys;"))
        script=shlex.split(line)[2]
        with tempfile.TemporaryDirectory() as tmp:
            config=Path(tmp)/"sdkconfig"
            config.write_text('CONFIG_PK_BOARD_PROFILE_V5=y\nCONFIG_PK_FW_BUILD_NUMBER=0\nCONFIG_APP_PROJECT_VER="old"\n# CONFIG_APP_PROJECT_VER_FROM_CONFIG is not set\n')
            subprocess.run([sys.executable,"-c",script,str(config),"v5.1.2","17"],check=True,capture_output=True)
            values=dict(x.split("=",1) for x in config.read_text().splitlines())
            self.assertEqual(values["CONFIG_APP_PROJECT_VER"],'"v5.1.2"')
            self.assertEqual(values["CONFIG_APP_PROJECT_VER_FROM_CONFIG"],"y")
            self.assertEqual(values["CONFIG_PK_BOARD_PROFILE_V5"],"y")
            self.assertEqual(values["CONFIG_PK_FW_BUILD_NUMBER"],"17")
            for bad in ["0","01","4294967296","-1","no-build"]:
                before=config.read_bytes()
                result=subprocess.run([sys.executable,"-c",script,str(config),"v5.1.2",bad],capture_output=True)
                self.assertNotEqual(result.returncode,0)
                self.assertEqual(config.read_bytes(),before)
            result=subprocess.run([sys.executable,"-c",script,str(config),"v4.0.0"],capture_output=True)
            self.assertNotEqual(result.returncode,0)

    def test_v5_rp_workflow_validates_explicit_same_ci_build(self):
        text=(REPO_ROOT/".github/workflows/release-esp32p4-firmware.yml").read_text()
        self.assertIn('export PK_FW_BUILD_NUMBER="${{ github.run_number }}"',text)
        line=next((x.strip() for x in text.splitlines() if x.strip().startswith("python3 -c 'from tools.firmware_release.prepare_esp32p4_release import build_number;")),"")
        self.assertTrue(line)
        script=shlex.split(line)[2]
        for build,ok in [("17",True),("4294967295",True),("0",False),("01",False),("4294967296",False)]:
            result=subprocess.run([sys.executable,"-c",script],env={**os.environ,"PK_FW_BUILD_NUMBER":build},capture_output=True)
            self.assertEqual(result.returncode==0,ok)

    def test_v5_workflow_publishes_release_and_pages_with_opposite_gen_preserved(self):
        text=(REPO_ROOT/".github/workflows/release-esp32p4-firmware.yml").read_text()
        self.assertIn("- v5",text)
        self.assertIn("PK_RF_FRONTEND=v5",text)
        start=text.index("name: Publish GitHub Release assets")
        self.assertIn("startsWith(github.ref, 'refs/tags/') || inputs.commit_id != ''",text[start:start+340])
        self.assertNotIn("steps.profile.outputs.profile != 'v5'",text[start:start+340])
        artifact=text.index("name: Upload firmware package artifact")
        self.assertNotIn("steps.profile.outputs.profile != 'v5'",text[artifact:artifact+240])
        pages=text.index("name: Upload Pages site artifact")
        self.assertIn("if: steps.profile.outputs.profile == 'v5' || steps.profile.outputs.profile == 'v4'",text[pages:pages+260])
        self.assertIn("name: Preserve opposite generation assets on Pages site",text)



if __name__ == "__main__":
    unittest.main()
