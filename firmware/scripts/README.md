# firmware/scripts — i18n Catalog and Font Glyph Set Generation

Chinese version: [`README-zh_CN.md`](README-zh_CN.md)

This directory holds the firmware's code and resource generators. This document covers the **multilingual catalog** chain:
catalog source → glyph generation → built into the firmware.

```
i18n_catalog.py            single source of truth for strings (KEY + per-language text)
      │
      ├── gen_i18n_assets.py      ① generates the C lookup table (**the only thing it does**)
      │                              → firmware/main/i18n_catalog.{h,c}
      │
      ├── gen_pfd_aa_font.py      ② generates the glyphs actually drawn on screen (CJK subset included)
      │                              → firmware/main/pfd_aa_font.c
      │
      └── gen_lv_font.py          ③ generates the font used by LVGL widgets (toasts, etc.)
                                      → firmware/main/lv_font_zh.c
```

> **There are three font pipelines, not one.** ①②③ each own a separate job, and skipping any of them fails differently:
> skip ② and Chinese characters on the **direct-drawn pages** (PFD, settings, about, …) vanish (a failed lookup advances the
> width and draws nothing); skip ③ and LVGL widgets (toasts) turn into tofu boxes. ① produces no glyphs at all.

---

## 1. Adding a New Language

Write the translations straight into `i18n_catalog.py`: add the language code to `LANGS` and add that language's text to every entry.

Every translation must follow these rules:

| Rule | Why |
|---|---|
| The printf placeholder set must match the English source (`%d` / `%s` / `%.1f` / `%02d`) | The C side's `snprintf` arguments are fixed; one placeholder too many or too few is an **out-of-bounds stack read** |
| Aviation abbreviations stay as they are (QNH / IMU / PFD / ALT / TRK / GS / V/S / ICAO …) | Abbreviations are not translated |
| If the source is a single line, the translation must not contain a line break | These are fixed-height single-line controls; `\n` is drawn as a box |

If a translation is much longer than the English (common for German and Russian), check the column widths on the device.

Then re-run the three commands below (**none of the three may be skipped**):

```bash
python3 firmware/scripts/gen_i18n_assets.py    # catalog table
python3 firmware/scripts/gen_pfd_aa_font.py    # glyphs for the direct-drawn pages (CJK included)
python3 firmware/scripts/gen_lv_font.py        # font for LVGL widgets
```

The glyph set is a **subset of the characters that actually occur in the catalog**
(`collect_cjk_codes()` in `gen_pfd_aa_font.py`, plus eight directional arrows).
Characters of a new language that are not in the subset come out blank on screen.
The last two commands need ImageMagick's `magick` command and `fontTools`.

Finally, look at the result in `sim/` or on the device:

- Any characters rendered blank. When a lookup in `pfd_aa_text.c` fails it **only advances the width and draws nothing**
  (better a gap than a misplaced glyph), so the symptom is "a few characters missing" rather than tofu boxes;
- Whether any column width is blown out. Non-ASCII code points are always laid out in the wide `PK_AA_*_CJK_W` cell —
  Cyrillic letters and accented Latin letters (`é` / `ü` / `ã`) take this path too, not only Chinese characters.
  A set of `_Static_assert`s pins the list-page column widths (see the top of `adsb_list.c`); if they are blown out, the build fails.

---

## 2. Terms That Are Not Translated

An entry whose `zh` is **identical** to its `en` is a term that stays untranslated
(QNH / IMU / PFD / ALT / TRK / GS / V/S / ICAO / ESP-IDF / LVGL / microSD …).

This is decided per entry, not per word: the same word can be handled differently in different contexts.
`DIAG_CARD_IMU` is `en=IMU / zh=IMU` (a diagnostic card title, not translated),
while `ABOUT_IMU` is `en=IMU / zh=姿态` (an about-page label, translated).
A blanket per-word rule would turn the latter into `IMU` as well and override that decision.

The translation principles are in the comment block in front of the catalog in `i18n_catalog.py`
(aviation terms are not translated / status descriptions are / lines with numbers are not turned into format strings).
Read it before changing the terminology policy.

---

## 3. When Adding Catalog Entries (No New Language Involved)

After editing `i18n_catalog.py` to add `("KEY", {"en": ..., "zh": ...})`, you **must** re-run the three commands from Section 1:
skipping `gen_i18n_assets.py` means the new entries have no enum values at all (a compile-time error, visible);
skipping `gen_pfd_aa_font.py` means the new Chinese characters are not in the glyph subset, and those
characters simply vanish on screen (**silent** — only visible to the eye).

If the new Chinese characters are all already in the existing subset (e.g. reusing 「校」「准」, characters that already
appear elsewhere), the font files will not change after re-running, and `git diff` is empty — that does not mean the
run failed.
