# Pilot Kit Box V5 3D 打印外壳 / V5 3D-Printed Enclosure

本目录提供与 **V5 扩展板**（[`hardware/expansion-board-v5/`](../../hardware/expansion-board-v5/)）配套的 3D 打印外壳文件（C99 H11 版），包含开箱即用的 3MF 分盘工程、单件与分盘 STL、OpenSCAD 源模型以及根目录整机 STEP（[`../pilot-kit-box-5.stp.zip`](../pilot-kit-box-5.stp.zip)）。

## 方案 A 还是方案 B？/ Variant A vs Variant B

两套方案的外尺寸、底座、顶盖、护甲、SD 门与垫片完全相同，**区别仅在第 4 盘的顶部 SMA 面板**：

- **方案 A（无托盘 / No tray，推荐大多数用户）**：顶部仅保留 4 个外置 SMA 孔位，内部空间更宽松，适合使用 V5 板载陶瓷 GNSS 天线或外接有源 GNSS 天线的常规装机。
- **方案 B（带内部托盘 / With tray）**：SMA 面板带一体浅托盘结构，用于需要在顶部内侧固定额外陶瓷天线/模块的用户。

> ⚠️ A 与 B **二选一打印即可**，不要同时打印两套第 4 盘。

## 打印入口 / Print Entry Points

以下 4 份 Bambu Studio 3MF 工程针对 A1 mini 四盘排版（推荐 PETG 打印主体以耐受座舱高温；使用其他打印机、喷嘴或耗材时请打开后重新选择机器与耗材配置，或直接导入 `stl/` 自行切片）：

| 方案 / Variant | 0.4 mm 喷嘴（常规推荐） | 0.2 mm 喷嘴（高精细文字/图标） |
|---|---|---|
| **A（无托盘 / No tray）** | [`3mf/pilot-kit-c99-h11-A-no-tray-a1mini-04-final.3mf`](3mf/pilot-kit-c99-h11-A-no-tray-a1mini-04-final.3mf) | [`3mf/pilot-kit-c99-h11-A-no-tray-a1mini-02-final.3mf`](3mf/pilot-kit-c99-h11-A-no-tray-a1mini-02-final.3mf) |
| **B（带托盘 / With tray）** | [`3mf/pilot-kit-c99-h11-B-with-tray-a1mini-04-final.3mf`](3mf/pilot-kit-c99-h11-B-with-tray-a1mini-04-final.3mf) | [`3mf/pilot-kit-c99-h11-B-with-tray-a1mini-02-final.3mf`](3mf/pilot-kit-c99-h11-B-with-tray-a1mini-02-final.3mf) |

## 装配要点 / Assembly Notes

1. **电池与测温**：电池（推荐 `955465`）先粘贴或固定在底壳电池位，合板时确保扩展板背面的 `RT1` NTC 紧贴电池表面。
2. **SMA 馈线**：先将 4 根 U.FL→SMA 穿板母头固定到第 4 盘的 SMA 面板上再插入外壳导轨槽，最后轻扣扩展板上的 U.FL 座（切勿拉扯焊盘）。
3. **屏幕与垫片**：按打印出的 4 枚垫片（`spacer.stl`）找平微雪 4.3 寸载板与 V5 扩展板之间的高度，再扣合前框与左右护甲，安装 SD 卡仓门。
4. 完整装机与首次烧录步骤见 [`docs/v5_quickstart-zh_CN.md`](../../docs/v5_quickstart-zh_CN.md)。

## 目录结构 / Directory Layout

- `3mf/`：A/B × 0.4 mm / 0.2 mm 共四份完整四盘 3MF 工程（打开后请重新切片确认打印机、耗材与支撑设置）。
- `stl/parts/assembly/`、`stl/parts/print/`：全部结构单件 STL（底座、顶盖、左右护甲、SMA 面板、SD 门、垫片等）。
- `stl/plates/A/`、`stl/plates/B/`：A/B 两套方案的完整分盘 STL。
- `scad/`：OpenSCAD 参数化源模型，可供二次调整公差或结构。
- [`../pilot-kit-box-5.stp.zip`](../pilot-kit-box-5.stp.zip)：整机装配 STEP 模型压缩包（单位 mm）。
- [`SHA256SUMS.txt`](SHA256SUMS.txt)：本目录文件的 SHA-256 校验清单。

## 授权 / License

遵循 `3d-case/LICENSE`（`CC-BY-NC-SA-4.0`，仅限个人与非商业用途，详见仓库根目录 [`LICENSING.md`](../../LICENSING.md)）。
