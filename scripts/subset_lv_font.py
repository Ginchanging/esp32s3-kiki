#!/usr/bin/env python3
"""Copy a few characters out of an LVGL built-in font (lv_font_conv output, uncompressed,
class kerning) into a small font of their own, byte for byte: same bitmaps, advances,
offsets, metrics and kerning, so the text renders exactly as with the full font.

Used by scripts/gen_fonts.sh for the OTA screen's digits (LVGL no longer ships the TTF
its Montserrat fonts were made from):
    python3 scripts/subset_lv_font.py third_party/lvgl/src/font/lv_font_montserrat_48.c \\
        "%0123456789" dash_font_ota48 > components/dash_ui/fonts/dash_font_ota48.c
"""
import re
import sys


def ints(text):
    return [int(v, 0) for v in re.findall(r"-?0x[0-9a-fA-F]+|-?\d+", text)]


def array(src, name):
    m = re.search(r"\b" + name + r"\[\]\s*=\s*\{(.*?)\n\};", src, re.S)
    if not m:
        sys.exit(f"{name}[] not found")
    return m.group(1)


def field(src, name):
    m = re.search(r"\." + name + r"\s*=\s*(-?\d+)", src)
    if not m:
        sys.exit(f".{name} not found")
    return int(m.group(1))


def main():
    path, chars, name = sys.argv[1], sys.argv[2], sys.argv[3]
    src = open(path, encoding="utf-8").read()
    if "--no-compress" not in src or field(src, "bitmap_format") != 0 or field(src, "kern_classes") != 1:
        sys.exit("expects an uncompressed font with class kerning")

    # Glyph descriptions: id 0 is reserved.
    dsc = [dict((k, int(v)) for k, v in re.findall(r"\.(\w+)\s*=\s*(-?\d+)", e))
           for e in re.findall(r"\{([^{}]*)\}", array(src, "glyph_dsc"))]
    bitmap = ints(re.sub(r"/\*.*?\*/", "", array(src, "glyph_bitmap"), flags=re.S))
    bpp = field(src, "bpp")

    # Code point -> glyph id through the cmaps (the format-0 range covers ASCII).
    ranges = re.findall(r"\.range_start\s*=\s*(\d+),\s*\.range_length\s*=\s*(\d+),\s*\.glyph_id_start\s*=\s*(\d+),"
                        r"\s*\.unicode_list\s*=\s*NULL,\s*\.glyph_id_ofs_list\s*=\s*NULL", src)

    def glyph_id(c):
        for start, length, first in ((int(a), int(b), int(g)) for a, b, g in ranges):
            if start <= ord(c) < start + length:
                return first + ord(c) - start
        sys.exit(f"U+{ord(c):04X} is not in a plain range cmap")

    wanted = sorted(set(chars))
    old_ids = [glyph_id(c) for c in wanted]

    left = ints(array(src, "kern_left_class_mapping"))
    right = ints(array(src, "kern_right_class_mapping"))
    values = ints(array(src, "kern_class_values"))
    right_cnt = field(src, "right_class_cnt")
    left_used = sorted({left[g] for g in old_ids} - {0})
    right_used = sorted({right[g] for g in old_ids} - {0})
    lmap = {c: i + 1 for i, c in enumerate(left_used)}
    rmap = {c: i + 1 for i, c in enumerate(right_used)}

    out = []
    w = out.append
    w("/*******************************************************************************")
    w(f" * {name}: {''.join(wanted)} copied byte for byte from")
    w(f" * {path.split('third_party/')[-1]} by scripts/subset_lv_font.py. Do not edit.")
    w(" ******************************************************************************/")
    w('#include "lvgl.h"\n')
    w("static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {")
    index, new_dsc = 0, [dsc[0]]
    for c, g in zip(wanted, old_ids):
        d = dsc[g]
        size = (d["box_w"] * d["box_h"] * bpp + 7) // 8
        data = bitmap[d["bitmap_index"]:d["bitmap_index"] + size]
        if len(data) != size:
            sys.exit(f"bitmap of U+{ord(c):04X} is short")
        w(f"    /* U+{ord(c):04X} \"{c}\" */")
        for i in range(0, size, 16):
            w("    " + ", ".join(f"0x{b:02x}" for b in data[i:i + 16]) + ",")
        new_dsc.append(dict(d, bitmap_index=index))
        index += size
    w("};\n")
    w("static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {")
    for d in new_dsc:
        w(f"    {{.bitmap_index = {d['bitmap_index']}, .adv_w = {d['adv_w']}, .box_w = {d['box_w']}, "
          f".box_h = {d['box_h']}, .ofs_x = {d['ofs_x']}, .ofs_y = {d['ofs_y']}}},")
    w("};\n")

    # One format-0 range per run of consecutive code points.
    runs, new_id = [], 1
    for c in wanted:
        if runs and ord(c) == runs[-1][0] + runs[-1][1]:
            runs[-1][1] += 1
        else:
            runs.append([ord(c), 1, new_id])
        new_id += 1
    w("static const lv_font_fmt_txt_cmap_t cmaps[] = {")
    for start, length, first in runs:
        w(f"    {{.range_start = {start}, .range_length = {length}, .glyph_id_start = {first}, .unicode_list = NULL,")
        w("     .glyph_id_ofs_list = NULL, .list_length = 0, .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY},")
    w("};\n")

    w("static const uint8_t kern_left_class_mapping[] = {" +
      ", ".join(["0"] + [str(lmap.get(left[g], 0)) for g in old_ids]) + "};")
    w("static const uint8_t kern_right_class_mapping[] = {" +
      ", ".join(["0"] + [str(rmap.get(right[g], 0)) for g in old_ids]) + "};")
    pairs = [values[(lc - 1) * right_cnt + (rc - 1)] for lc in left_used for rc in right_used]
    w("static const int8_t kern_class_values[] = {" + (", ".join(map(str, pairs)) or "0") + "};")
    w("static const lv_font_fmt_txt_kern_classes_t kern_classes = {")
    w("    .class_pair_values = kern_class_values, .left_class_mapping = kern_left_class_mapping,")
    w(f"    .right_class_mapping = kern_right_class_mapping, .left_class_cnt = {len(left_used)},"
      f" .right_class_cnt = {len(right_used)},")
    w("};\n")
    w("static const lv_font_fmt_txt_dsc_t font_dsc = {")
    w("    .glyph_bitmap = glyph_bitmap, .glyph_dsc = glyph_dsc, .cmaps = cmaps, .kern_dsc = &kern_classes,")
    w(f"    .kern_scale = {field(src, 'kern_scale')}, .cmap_num = {len(runs)}, .bpp = {bpp}, .kern_classes = 1,"
      " .bitmap_format = 0,")
    w("};\n")
    w(f"const lv_font_t {name} = {{")
    w("    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,")
    w("    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,")
    for f in ("line_height", "base_line", "cap_height", "x_height", "underline_position", "underline_thickness"):
        w(f"    .{f} = {field(src, f)},")
    w("    .subpx = LV_FONT_SUBPX_NONE,")
    w("    .static_bitmap = 1,")
    w("    .dsc = &font_dsc,")
    w("    .fallback = NULL,")
    w("    .user_data = NULL,")
    w("};")
    print("\n".join(out))


if __name__ == "__main__":
    main()
