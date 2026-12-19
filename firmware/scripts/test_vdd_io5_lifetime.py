#!/usr/bin/env python3
"""VDD_IO_5 生命周期合同：SD 热插拔不得切断 AIRBAND 的 GPIO47/48。"""

from pathlib import Path
import re
import subprocess
import unittest


ROOT = Path(__file__).resolve().parents[1]


def code_only(path: Path) -> str:
    text = path.read_text(encoding="utf-8")
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//.*", "", text)


class VddIo5LifetimeContract(unittest.TestCase):
    def test_sd_card_power_is_separate_from_shared_io_rail(self) -> None:
        sd = code_only(ROOT / "main" / "pk_sdcard.c")
        self.assertRegex(sd, r"#define\s+SD_PIN_PWR_EN\s+45\b")
        self.assertIn("gpio_set_level(SD_PIN_PWR_EN, 0)", sd)
        self.assertIn("gpio_set_level(SD_PIN_PWR_EN, 1)", sd)
        self.assertNotIn("sd_pwr_ctrl_del_on_chip_ldo", sd)

    def test_airband_uses_wired_pins_for_each_board(self) -> None:
        airband = code_only(ROOT / "main" / "airband_task.c")
        self.assertRegex(airband, r"#define\s+VHF_SDATA_GPIO\s+PK_BOARD_VHF_SDATA_PIN\b")
        self.assertRegex(airband, r"#define\s+VHF_DOUT_GPIO\s+PK_BOARD_VHF_DOUT_PIN\b")
        self.assertRegex(airband, r"gpio_get_level\(VHF_SDATA_GPIO\)")
        self.assertRegex(airband, r"\.din\s*=\s*VHF_DOUT_GPIO\b")
        for profile, sdata, dout in (("v3", 47, 48), ("v4", 47, 48), ("v5", 49, 51)):
            with self.subTest(profile=profile):
                subprocess.run(
                    ["cc", "-std=c11", "-Werror", "-fsyntax-only", "-x", "c",
                     "-I", str(ROOT / "main"),
                     f"-DCONFIG_PK_BOARD_PROFILE_{profile.upper()}=1", "-"],
                    input=(
                        '#include "pk_board.h"\n'
                        f'_Static_assert(PK_BOARD_VHF_SDATA_PIN == {sdata}, "BK4819 SDATA");\n'
                        f'_Static_assert(PK_BOARD_VHF_DOUT_PIN == {dout}, "PCM1808 DOUT");\n'
                    ),
                    text=True,
                    check=True,
                )

    def test_sdmmc_shares_host_with_the_verified_sdio_transport(self) -> None:
        # Release builds pass the common defaults followed by the board overlay.
        common = (ROOT / "sdkconfig.defaults").read_text(encoding="utf-8")
        for profile in ("v3", "v4", "v5"):
            with self.subTest(profile=profile):
                board = (ROOT / f"sdkconfig.defaults.{profile}").read_text(encoding="utf-8")
                options = {}
                for line in (common + "\n" + board).splitlines():
                    if line.startswith("CONFIG_"):
                        key, value = line.split("=", 1)
                        options[key] = value
                    elif line.startswith("# CONFIG_") and line.endswith(" is not set"):
                        options[line[2:-11]] = "n"
                self.assertEqual(options.get(f"CONFIG_PK_BOARD_PROFILE_{profile.upper()}"), "y")
                for name in ("CP_TARGET_ESP32C6", "SDIO_HOST_INTERFACE", "SDIO_SLOT_1"):
                    self.assertEqual(options.get(f"CONFIG_ESP_HOSTED_{name}"), "y", name)
                self.assertNotEqual(options.get("CONFIG_ESP_HOSTED_SPI_HOST_INTERFACE"), "y")

        sd = code_only(ROOT / "main" / "pk_sdcard.c")
        self.assertIn("SDMMC_HOST_DEFAULT()", sd)
        self.assertIn("CONFIG_ESP_HOSTED_SDIO_HOST_INTERFACE", sd)
        self.assertRegex(sd, r"host\.init\s*=\s*&sdmmc_host_init_dummy\b")
        self.assertRegex(sd, r"host\.deinit\s*=\s*&sdmmc_host_deinit_dummy\b")
        self.assertIn("sdmmc_host_deinit_slot", sd)


if __name__ == "__main__":
    unittest.main()
