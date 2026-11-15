#!/usr/bin/env python3
"""Regenerate the 8x8 fallback font tables from assets/font.ttf.

Renders each glyph at 32px, tightly crops to the ink, rescales into an 8x8
cell with a coverage threshold, and emits C tables:

  cwv_font8x8[95]     ASCII 0x20..0x7E (unchanged output for existing art)
  cwv_font_latin1[96] Latin-1 0xA0..0xFF (a-grave .. y-diaeresis)
  cwv_font_extra[]    a small set of typographic marks (dashes, curly
                      quotes, ellipsis, euro, arrows, ticks)

plus two static helpers the renderers share:

  cwv_font_glyph(cp)  -> 8 rows of bits, or NULL when unsupported
  cwv_utf8_next(&s)   -> next code point, advancing past its UTF-8 bytes

Writes both copies of the header (sources/wiiu and sources/shared), so the
two can never drift apart.  Run from the repo root:

  python3 tools/gen_font8x8.py [font.ttf]
"""
from PIL import Image, ImageDraw, ImageFont
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "assets/font.ttf"
TARGETS = [ROOT / "sources/wiiu/cwv_font8x8.h",
           ROOT / "sources/shared/sources/core/cwv_font8x8.h"]
RENDER = 32
THRESHOLD = 96          # coverage (0..255) that counts as an inked pixel

EXTRA_CODES = [0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D,
               0x2026, 0x20AC, 0x2190, 0x2192, 0x2191, 0x2193,
               0x2713, 0x2717]

font = ImageFont.truetype(str(SRC), RENDER)


def render_cell(code):
    """8 rows of bit masks for one code point (0 when the glyph is blank).

    This is the original ASCII pipeline byte for byte: render at 32px, crop
    to the ink, scale so the larger side is 8, centre horizontally, top-align
    vertically, threshold at 96.  Keeping it identical means the existing
    ASCII table (and every golden trace that depends on it) is untouched.
    """
    img = Image.new("L", (RENDER * 2, RENDER * 2), 0)
    ImageDraw.Draw(img).text((RENDER // 2, RENDER // 2), chr(code),
                             font=font, fill=255)
    bbox = img.getbbox()
    if not bbox:
        return [0] * 8
    g = img.crop(bbox)
    w, h = g.size
    scale = min(8.0 / w, 8.0 / h)
    nw, nh = max(1, round(w * scale)), max(1, round(h * scale))
    g = g.resize((nw, nh))
    cell = Image.new("L", (8, 8), 0)
    cell.paste(g, ((8 - nw) // 2, 0))
    px = cell.load()
    rows = []
    for y in range(8):
        row = 0
        for x in range(8):
            if px[x, y] > THRESHOLD:
                row |= 1 << x
        rows.append(row)
    return rows


def table(name, codes, comment):
    out = ["static const unsigned char %s[%d][8] = {" % (name, len(codes))]
    for code in codes:
        rows = render_cell(code)
        label = chr(code) if 32 < code < 127 else "U+%04X" % code
        out.append("    { %s }, /* %-6s */" %
                   (", ".join("0x%02X" % b for b in rows), label))
    out.append("};")
    return "\n".join(out)


ASCII = list(range(0x20, 0x7F))
LATIN1 = list(range(0xA0, 0x100))

parts = []
parts.append("""/* cwv_font8x8.h - 8x8 fallback font tables.
 * GENERATED from assets/font.ttf by tools/gen_font8x8.py - regenerate when
 * the TTF changes.  Used by Canvas 2D text rasterization and the Wii U
 * fallback font so text renders even when a TTF face cannot be loaded.
 * Row order: bit 0 = leftmost pixel, rows top to bottom.
 *
 * Coverage: ASCII 0x20..0x7E, Latin-1 0xA0..0xFF, plus the typographic
 * marks below.  Anything else falls back to '?' at draw time.
 */
#ifndef CWV_FONT8X8_H
#define CWV_FONT8X8_H
""")

parts.append(table("cwv_font8x8", ASCII, "ASCII"))
parts.append(table("cwv_font_latin1", LATIN1, "Latin-1"))
parts.append(table("cwv_font_extra", EXTRA_CODES, "typographic extras"))
parts.append("static const unsigned short cwv_font_extra_codes[%d] = {\n    %s\n};" %
             (len(EXTRA_CODES), ", ".join("0x%04X" % c for c in EXTRA_CODES)))

parts.append("""
/* The 8 rows for one code point, or NULL when the font has no glyph.
 * Callers draw '?' or skip the advance when this returns NULL. */
static const unsigned char *cwv_font_glyph(unsigned cp) {
    static const unsigned char question[8] = {
        0x3E, 0x63, 0x60, 0x30, 0x18, 0x00, 0x18, 0x00
    };
    unsigned i;
    if (cp >= 0x20 && cp <= 0x7E) return cwv_font8x8[cp - 0x20];
    if (cp >= 0xA0 && cp <= 0xFF) return cwv_font_latin1[cp - 0xA0];
    for (i = 0; i < sizeof(cwv_font_extra_codes) / sizeof(cwv_font_extra_codes[0]); i++)
        if (cwv_font_extra_codes[i] == cp) return cwv_font_extra[i];
    if (cp == 0x00A0) return cwv_font8x8[0];      /* no-break space */
    return (cp >= 0x20) ? question : NULL;        /* controls: no glyph */
}

/* Decode one UTF-8 code point and advance *s.  Invalid bytes advance by one
 * and decode as themselves, which is what the HTML side assumes. */
static unsigned cwv_utf8_next(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    unsigned cp;
    if (!p || !*p) return 0;
    if (p[0] < 0x80) { *s += 1; return p[0]; }
    if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
        cp = ((unsigned)(p[0] & 0x1F) << 6) | (unsigned)(p[1] & 0x3F);
        *s += 2;
        return cp < 0x80 ? 0xFFFD : cp;
    }
    if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        cp = ((unsigned)(p[0] & 0x0F) << 12) | ((unsigned)(p[1] & 0x3F) << 6) |
             (unsigned)(p[2] & 0x3F);
        *s += 3;
        return (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF)) ? 0xFFFD : cp;
    }
    if ((p[0] & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 &&
        (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
        cp = ((unsigned)(p[0] & 0x07) << 18) | ((unsigned)(p[1] & 0x3F) << 12) |
             ((unsigned)(p[2] & 0x3F) << 6) | (unsigned)(p[3] & 0x3F);
        *s += 4;
        return (cp < 0x10000 || cp > 0x10FFFF) ? 0xFFFD : cp;
    }
    *s += 1;
    return p[0];
}

#endif /* CWV_FONT8X8_H */
""")

text = "\n\n".join(parts)
for target in TARGETS:
    target.write_text(text)
    print("wrote %s (%d bytes)" % (target.relative_to(ROOT), len(text)))
