"""用本机 Noto Sans SC 生成 LVGL 点阵及控制台字宽表，编译固件时无需 Python。"""
import json
import sys
from pathlib import Path
from PIL import ImageFont

ROOT = Path(__file__).resolve().parents[1]
SOURCE = sys.argv[1] if len(sys.argv) > 1 else 'C:/Windows/Fonts/NotoSansSC-VF.ttf'
chinese = set()
for row in range(0xb0, 0xf8):
    for cell in range(0xa1, 0xff):
        chinese.update(bytes([row, cell]).decode('gb2312', 'ignore'))
assert len(chinese) == 6763
body = chinese | set(map(chr, range(32, 127))) | set('，。？！：；、“”‘’《》（）【】…—·￥％＋～／－℃°¥→①②③')
titles = '扫码用车待连接开锁中骑行还已告警离线正在联网请稍候'

def emit(out, name, chars, size, weight, height, base, bpp):
    face = ImageFont.truetype(SOURCE, size)
    face.set_variation_by_axes([weight])
    keys = sorted(set(chars))
    pixels = bytearray()
    descriptors = ['{0}']
    widths = {}
    for ch in keys:
        mask, (left, top) = face.getmask2(ch, mode='L', anchor='ls')
        width, rows = mask.size
        advance = int(face.getlength(ch) + .5)
        widths[ch] = advance
        assert -top <= height - base and top + rows <= base, (ch, top, rows)
        descriptors.append('{%d,%d,%d,%d,%d,%d}' % (
            len(pixels), advance * 16, width, rows, left, -top - rows))
        # 每个字形独立按字节对齐，高位优先。
        value = bits = 0
        for alpha in mask:
            value = (value << bpp) | ((alpha * ((1 << bpp) - 1) + 127) // 255)
            bits += bpp
            if bits == 8:
                pixels.append(value)
                value = bits = 0
        if bits:
            pixels.append(value << (8 - bits))

    def array(dtype, suffix, data, count):
        out.write('static const %s %s_%s[] = {\n' % (dtype, name, suffix))
        for i in range(0, len(data), count):
            out.write(','.join(map(str, data[i:i+count])) + ',\n')
        out.write('};\n')

    start = ord(keys[0])
    array('uint8_t', 'pixels', pixels, 32)
    array('lv_font_fmt_txt_glyph_dsc_t', 'glyphs', descriptors, 4)
    array('uint16_t', 'codes', [ord(ch)-start for ch in keys], 16)
    out.write(f'''static const lv_font_fmt_txt_cmap_t {name}_map = {{
    .range_start={start}, .range_length={ord(keys[-1])-start+1}, .glyph_id_start=1,
    .unicode_list={name}_codes, .list_length={len(keys)}, .type=LV_FONT_FMT_TXT_CMAP_SPARSE_TINY
}};
static const lv_font_fmt_txt_dsc_t {name}_data = {{
    .glyph_bitmap={name}_pixels, .glyph_dsc={name}_glyphs, .cmaps=&{name}_map, .cmap_num=1, .bpp={bpp}
}};
const lv_font_t {name} = {{
    .get_glyph_dsc=lv_font_get_glyph_dsc_fmt_txt, .get_glyph_bitmap=lv_font_get_bitmap_fmt_txt,
    .line_height={height}, .base_line={base}, .dsc=&{name}_data
}};
''')
    print(name, len(keys), len(pixels))
    return widths

from io import StringIO
out = StringIO()
out.write('/* 由 tools/build_fonts.py 生成，Noto Sans SC，许可见 FONT-LICENSE.txt。 */\n#include "lvgl.h"\n')
emit(out, 'ride_font', titles, 30, 720, 40, 9, 4)
emit(out, 'ride_clock', '0123456789:', 46, 670, 56, 10, 4)
widths = emit(out, 'ride_body', body, 18, 520, 25, 6, 2)
(ROOT / 'ride_font.c').write_text(out.getvalue(), encoding='utf-8')
(ROOT.parent / 'host/display-font.json').write_text(
    json.dumps(widths, ensure_ascii=False, separators=(',', ':')), encoding='utf-8')
