# firmware/scripts —— i18n 词条与字库生成

英文版：[`README.md`](README.md)

本目录放固件的代码和资源生成脚本。本文说明**多语言词条**这条链路：
词条源 → 生成字库 → 编进固件。

```
i18n_catalog.py            词条唯一真源（KEY + 各语言译文）
      │
      ├── gen_i18n_assets.py      ① 生成 C 查表（**只有**这一样）
      │                              → firmware/main/i18n_catalog.{h,c}
      │
      ├── gen_pfd_aa_font.py      ② 生成屏上真正在用的字形（含 CJK 子集）
      │                              → firmware/main/pfd_aa_font.c
      │
      └── gen_lv_font.py          ③ 生成 LVGL 控件用的字体（toast 等）
                                      → firmware/main/lv_font_zh.c
```

> **字体管线有三套，不是一套。**①②③ 各管一摊，漏跑哪一个的症状都不一样：
> 漏 ② 是**直绘页面**（PFD/设置/关于…）上的汉字整片空白（查表落空只推进
> 宽度、不画），漏 ③ 是 LVGL 控件（toast）变豆腐块。①不产任何字形。

---

## 1. 加一种新语言

译文直接写进 `i18n_catalog.py`：在 `LANGS` 里加上语言码，并给每个条目补上
该语言的译文。

译文要满足这几条：

| 规则 | 为什么 |
|---|---|
| printf 占位符集合必须与英文源一致（`%d` / `%s` / `%.1f` / `%02d`） | C 侧 `snprintf` 的参数写死了，占位符多一个少一个就是**越界读栈** |
| 航电缩写原样保留（QNH / IMU / PFD / ALT / TRK / GS / V/S / ICAO …） | 缩写不能翻 |
| 源是单行时译文不许有换行 | 屏上是定高单行控件，`\n` 会画成方框 |

译文比英文长得多时（德语、俄语常见），上机看一眼列宽。

然后重跑下面三条命令（**三条都不能跳过**）：

```bash
python3 firmware/scripts/gen_i18n_assets.py    # 词条表
python3 firmware/scripts/gen_pfd_aa_font.py    # 直绘页面的字形（含 CJK）
python3 firmware/scripts/gen_lv_font.py        # LVGL 控件的字体
```

字模是**按 catalog 里实际出现的字符**做子集的
（`gen_pfd_aa_font.py` 的 `collect_cjk_codes()`，另外并进八个方向箭头）。
新语言的字形不在子集里，屏上就是空白。后两条需要 ImageMagick 的 `magick`
命令与 `fontTools`。

最后用 `sim/` 或直接上机看一遍：

- 有没有渲染成空白的字。`pfd_aa_text.c` 查表落空时**只推进宽度、不画**
  （宁可留白也不画错位字形），所以症状是“少了几个字”而不是豆腐块；
- 列宽有没有被撑破。非 ASCII 码位一律按该档的 `PK_AA_*_CJK_W` 宽格排版——
  西里尔字母、带音标的拉丁字母（`é` / `ü` / `ã`）也走这条宽格路径，不是只有
  汉字。列表页的列宽有一组 `_Static_assert` 钉着（见 `adsb_list.c` 顶部），
  撑破了编译就会报。

---

## 2. 术语不译

某条的 `zh` 与 `en` **完全相同**，说明这条是术语、不译
（QNH / IMU / PFD / ALT / TRK / GS / V/S / ICAO / ESP-IDF / LVGL / microSD …）。

按条目判定，不按词面：同一个词面在不同语境里处置不同。
`DIAG_CARD_IMU` 是 `en=IMU / zh=IMU`（诊断卡片标题，不译），
而 `ABOUT_IMU` 是 `en=IMU / zh=姿态`（关于页的说明行，要译）。
按词面一刀切会把后者也变成 `IMU`，覆盖掉人工决策。

翻译原则的出处在 `i18n_catalog.py` 里词条表前面的注释（航电术语不译 /
状态描述要译 / 带数字的行不做整句格式串）。改动术语策略前先读那段。

---

## 3. 加词条（不涉及新语言）时

改 `i18n_catalog.py` 加 `("KEY", {"en": ..., "zh": ...})` 之后，**必须**重跑
第 1 节的那三条命令：漏 `gen_i18n_assets.py` 是新词条根本没有枚举值（编译期
报错，看得见）；漏 `gen_pfd_aa_font.py` 是新汉字不在字模子集里、屏上那几个字
直接消失（**静默**，只有肉眼看得出）。

新汉字如果全部已经在既有子集里（比如复用「校」「准」这种别处已经出现过的
字），字库文件重跑后不会变，`git diff` 是空的——这不是没跑成功。
