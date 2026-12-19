#!/usr/bin/env python3
"""Contract test for ESP32-P4 ESP-IDF #19020 SPM stack & map internal-RAM fixes.

Verifies:
1. pfd_task stack >= 8 KiB and explicitly requests MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA
   so it can never land in the 7 KiB 0x3010xxxx SPM heap (which triggers cache_utils.c:126
   assert on first NVS/flash access).
2. Vector map decode/inflate/label scratch buffers route through SPIRAM on ESP_PLATFORM
   instead of bare malloc/calloc (which steals internal HP DRAM under ALWAYSINTERNAL=16384).
3. Background SD/CPU map workers (tile_ld0/tile_ld1) use PSRAM task stacks so HP DRAM
   retains healthy headroom for DMA/NVS tasks.
"""
from __future__ import annotations

import re
import unittest
from pathlib import Path

FIRMWARE = Path(__file__).resolve().parents[1]
MAIN = FIRMWARE / "main"


def check_pfd_stack_guard(src: str) -> None:
    m = re.search(
        r"xTaskCreatePinnedToCoreWithCaps\s*\(\s*pfd_task\s*,\s*\"pfd\"\s*,\s*([^,]+),"
        r"[^;]+MALLOC_CAP_INTERNAL[^;]+MALLOC_CAP_DMA",
        src,
        re.S,
    )
    if not m:
        raise AssertionError("pfd_task must use xTaskCreatePinnedToCoreWithCaps with MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA")
    expr = m.group(1).strip()
    val = eval(expr, {"__builtins__": {}}, {})  # safe arithmetic like 8 * 1024
    if val < 8192:
        raise AssertionError(f"pfd_task stack {val} < 8192 B (SPM size)")
    if re.search(r"\bvTaskDelete\s*\(", src):
        raise AssertionError("pfd_task early exit must pair vTaskDeleteWithCaps(NULL) with xTaskCreatePinnedToCoreWithCaps")
    if "vTaskDeleteWithCaps(NULL)" not in src:
        raise AssertionError("pfd.c missing paired vTaskDeleteWithCaps(NULL)")
    if not re.search(r"if\s*\(\s*elapsed\s*\+\s*pdMS_TO_TICKS\(\d+\)\s*<\s*period\s*\)\s*\{\s*vTaskDelayUntil\([^;]+;\s*\}\s*else\s*\{[^}]*vTaskDelay\s*\(", src, re.S):
        raise AssertionError(
            "pfd.c frame pacer must explicitly yield via vTaskDelay() when frame draw exceeds budget "
            "(prevents IDLE0 starvation -> CONFIG_ESP_TASK_WDT_PANIC blue screen on V5)"
        )


def check_map_spiram_allocs(mbtiles_src: str, labels_src: str, loader_src: str) -> None:
    if re.search(r"tinfl_decompressor\s*\*\s*\w+\s*=\s*malloc\s*\(", mbtiles_src) and "MALLOC_CAP_SPIRAM" not in mbtiles_src:
        raise AssertionError("pk_mbtiles.c must allocate tinfl_decompressor in SPIRAM on ESP_PLATFORM")
    if "heap_caps_malloc(sizeof(*decompressor), MALLOC_CAP_SPIRAM" not in mbtiles_src:
        raise AssertionError("pk_mbtiles.c missing SPIRAM tinfl_decompressor alloc")
    if "heap_caps_calloc(value_count, sizeof(*values), MALLOC_CAP_SPIRAM" not in labels_src:
        raise AssertionError("pk_mvt_labels.c missing SPIRAM values alloc")
    if not re.search(r"#if\s+PK_MAP_STORE_VECTOR.*?#define\s+LOADER_TASK_STACK\s+12288", loader_src, re.S):
        raise AssertionError("pk_tile_loader.c V5 vector LOADER_TASK_STACK must be 12288 B")
    for worker in ("tile_ld0", "tile_ld1"):
        if not re.search(
            rf"xTaskCreatePinnedToCoreWithCaps\s*\(\s*loader_task\s*,\s*\"{worker}\"\s*,\s*LOADER_TASK_STACK[^;]+MALLOC_CAP_SPIRAM",
            loader_src,
            re.S,
        ):
            raise AssertionError(f"pk_tile_loader.c worker {worker} must use PSRAM stack via WithCaps")
    if "vctx->allow_yield" not in loader_src or "vTaskDelay(pdMS_TO_TICKS(10))" not in loader_src:
        raise AssertionError("pk_tile_loader.c vector decoder must cooperatively yield to prevent V5 IDLE0 Task WDT panic")


def check_nvs_flash_small_stacks(path_map: dict[str, tuple[str, bool]]) -> None:
    """Small (<8 KiB) NVS/OTA tasks must pin stacks to HP-DRAM and pair WithCaps delete."""
    for name, (src, exits) in path_map.items():
        if "xTaskCreateWithCaps" not in src or "MALLOC_CAP_DMA" not in src:
            raise AssertionError(f"{name}: NVS/flash task must pin stack to MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA")
        if exits:
            if re.search(r"\bvTaskDelete\s*\(", src) or "vTaskDeleteWithCaps(NULL)" not in src:
                raise AssertionError(f"{name}: exiting WithCaps task must use vTaskDeleteWithCaps(NULL)")


def check_adsb_pre_create_heap_log(adsb_src: str) -> None:
    m = re.search(r"void\s+pk_adsb_link_start\s*\(void\)\s*\{(.*?)\n\}", adsb_src, re.S)
    if not m:
        raise AssertionError("adsb_link_task.c missing pk_adsb_link_start")
    body = m.group(1)
    idx_log = body.find("heap_caps_get_largest_free_block")
    idx_create = body.find("xTaskCreatePinnedToCore")
    if idx_log < 0 or idx_create < 0 or idx_log > idx_create:
        raise AssertionError("pk_adsb_link_start must log internal heap free + largest block BEFORE creating adsb_lnk")


class PfdSpmAndMapRamGuardTest(unittest.TestCase):
    def test_production_sources_pass(self) -> None:
        check_pfd_stack_guard((MAIN / "pfd.c").read_text(encoding="utf-8"))
        check_map_spiram_allocs(
            (MAIN / "pk_mbtiles.c").read_text(encoding="utf-8"),
            (MAIN / "pk_mvt_labels.c").read_text(encoding="utf-8"),
            (MAIN / "pk_tile_loader.c").read_text(encoding="utf-8"),
        )
        check_nvs_flash_small_stacks({
            "config_airband.c": ((MAIN / "config_airband.c").read_text(encoding="utf-8"), False),
            "pk_clock_persist.c": ((MAIN / "pk_clock_persist.c").read_text(encoding="utf-8"), False),
            "pk_boot_health.c": ((MAIN / "pk_boot_health.c").read_text(encoding="utf-8"), True),
            "pk_p4_update.c": ((MAIN / "pk_p4_update.c").read_text(encoding="utf-8"), True),
            "wifi_sta.c": ((MAIN / "wifi_sta.c").read_text(encoding="utf-8"), False),
            "sw3_button.c": ((MAIN / "sw3_button.c").read_text(encoding="utf-8"), False),
            "pk_firmware_update.c": ((MAIN / "pk_firmware_update.c").read_text(encoding="utf-8"), False),
            "airband_remote.c": ((MAIN / "airband_remote.c").read_text(encoding="utf-8"), False),
            "wifi_recordings.c": ((MAIN / "wifi_recordings.c").read_text(encoding="utf-8"), True),
            "settings_page.c": ((MAIN / "settings_page.c").read_text(encoding="utf-8"), True),
        })
        imu_src = (MAIN / "imu_task.c").read_text(encoding="utf-8")
        if "xTaskCreatePinnedToCoreWithCaps" not in imu_src or "MALLOC_CAP_DMA" not in imu_src:
            raise AssertionError("imu_task.c must pin 4 KiB stack to MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA")
        check_adsb_pre_create_heap_log((MAIN / "adsb_link_task.c").read_text(encoding="utf-8"))

    def test_mutations_are_rejected(self) -> None:
        pfd_src = (MAIN / "pfd.c").read_text(encoding="utf-8")
        with self.assertRaises(AssertionError):
            check_pfd_stack_guard(pfd_src.replace("8 * 1024", "6 * 1024"))
        with self.assertRaises(AssertionError):
            check_pfd_stack_guard(pfd_src.replace("MALLOC_CAP_DMA", "0"))
        with self.assertRaises(AssertionError):
            check_pfd_stack_guard(pfd_src.replace("vTaskDeleteWithCaps(NULL)", "vTaskDelete(NULL)"))
        with self.assertRaises(AssertionError):
            check_pfd_stack_guard(pfd_src.replace("vTaskDelay(pdMS_TO_TICKS(5));", "/* removed */"))

        mbtiles_src = (MAIN / "pk_mbtiles.c").read_text(encoding="utf-8")
        labels_src = (MAIN / "pk_mvt_labels.c").read_text(encoding="utf-8")
        loader_src = (MAIN / "pk_tile_loader.c").read_text(encoding="utf-8")
        with self.assertRaises(AssertionError):
            check_map_spiram_allocs(mbtiles_src.replace("MALLOC_CAP_SPIRAM", "0"), labels_src, loader_src)
        with self.assertRaises(AssertionError):
            check_map_spiram_allocs(mbtiles_src, labels_src.replace("MALLOC_CAP_SPIRAM", "0"), loader_src)
        with self.assertRaises(AssertionError):
            check_map_spiram_allocs(mbtiles_src, labels_src, loader_src.replace("xTaskCreatePinnedToCoreWithCaps", "xTaskCreatePinnedToCore"))
        with self.assertRaises(AssertionError):
            check_map_spiram_allocs(mbtiles_src, labels_src, loader_src.replace("12288", "6144"))
        with self.assertRaises(AssertionError):
            check_map_spiram_allocs(mbtiles_src, labels_src, loader_src.replace("vctx->allow_yield", "false"))

        boot_src = (MAIN / "pk_boot_health.c").read_text(encoding="utf-8")
        with self.assertRaises(AssertionError):
            check_nvs_flash_small_stacks({"pk_boot_health.c": (boot_src.replace("vTaskDeleteWithCaps(NULL)", "vTaskDelete(NULL)"), True)})

        adsb_src = (MAIN / "adsb_link_task.c").read_text(encoding="utf-8")
        with self.assertRaises(AssertionError):
            check_adsb_pre_create_heap_log(adsb_src.replace("heap_caps_get_largest_free_block", "noop"))


if __name__ == "__main__":
    unittest.main()
