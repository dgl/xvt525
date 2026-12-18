#!/usr/bin/env python3
"""Generate glyphs.h: the Unicode character each glyph of the terminal's fonts shows.

usage: mkglyphs.py charsets.tsv [names.tsv] > glyphs.h

charsets.tsv is what charsets.py got from the terminal
(https://github.com/dgl/vt525-research/blob/main/re/scripts/charsets.py;
its output is kept there as re/notes/charsets.tsv): the font
and glyph it uses for each character of each of its character sets.  Where
it is known what a set has at a code, that names the glyph.  Glyphs no set
leads to (menu symbols and the like) are named by hand from their shapes.

names.tsv, if given, is written with a line for each character of each set:
set, code, font, glyph, Unicode character, and how that is known: "set" from
the definition of the set, "glyph" from the same glyph in another set.
"""
import collections
import sys

# DEC Special Graphics, 5f-7e
SPECIAL = ' \u25c6\u2592\u2409\u240c\u240d\u240a\u00b0\u00b1\u2424\u240b\u2518\u2510\u250c\u2514\u253c' \
    '\u23ba\u23bb\u2500\u23bc\u23bd\u251c\u2524\u2534\u252c\u2502\u2264\u2265\u03c0\u2260\u00a3\u00b7'

# DEC Technical, 21-7e; 0 where the set has no character
TECHNICAL = [
    0x23b7, 0x250c, 0x2500, 0x2320, 0x2321, 0x2502, 0x23a1, 0x23a3, 0x23a4, 0x23a6, 0x239b, 0x239d, 0x239e,
    0x23a0, 0x23a8, 0x23ac, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x2264, 0x2260, 0x2265, 0x222b,
    0x2234, 0x221d, 0x221e, 0x00f7, 0x0394, 0x2207, 0x03a6, 0x0393, 0x223c, 0x2243, 0x0398, 0x00d7, 0x039b,
    0x21d4, 0x21d2, 0x2261, 0x03a0, 0x03a8, 0, 0x03a3, 0, 0, 0x221a, 0x03a9, 0x039e, 0x03a5, 0x2282, 0x2283,
    0x2229, 0x222a, 0x2227, 0x2228,
    0x00ac, 0x03b1, 0x03b2, 0x03c7, 0x03b4, 0x03b5, 0x03c6, 0x03b3, 0x03b7, 0x03b9, 0x03b8, 0x03ba, 0x03bb,
    0, 0x03bd, 0x2202, 0x03c0, 0x03c8, 0x03c1, 0x03c3, 0x03c4, 0, 0x0192, 0x03c9, 0x03be, 0x03c5, 0x03b6,
    0x2190, 0x2191, 0x2192, 0x2193,
]

# 96-character sets, by the final character that designates them
SETS96 = (('A', 'iso8859_1'), ('B', 'iso8859_2'), ('F', 'iso8859_7'), ('H', 'iso8859_8'), ('L', 'iso8859_5'),
          ('M', 'iso8859_9'))

# sets whose contents are known, in the order they name glyphs
ISO = (('96:A', 'iso8859_1'), ('96:B', 'iso8859_2'), ('96:F', 'iso8859_7'), ('96:H', 'iso8859_8'),
       ('96:L', 'iso8859_5'), ('96:M', 'iso8859_9'))
# DEC Multinational differs from ISO Latin-1 in these (0 where it has nothing)
MCS = {0x20: None, 0x24: None, 0x26: None, 0x28: 0xa4, 0x2c: None, 0x2d: None, 0x2e: None, 0x2f: None,
       0x34: None, 0x38: None, 0x3e: None, 0x50: None, 0x57: 0x152, 0x5d: 0x178, 0x5e: None, 0x70: None,
       0x77: 0x153, 0x7d: 0xff, 0x7e: None, 0x7f: None}
# PCTerm character sets that are a code page Python knows
PC = (('pc:0', 'cp437'), ('pc:1', 'cp850'), ('pc:3', 'cp865'), ('pc:5', 'cp860'))
# what code page 437 shows for the control codes
PC_LOW = dict(zip(range(1, 0x20), '\u263a\u263b\u2665\u2666\u2663\u2660\u2022\u25d8\u25cb\u25d9\u2642'
                  '\u2640\u266a\u266b\u263c\u25ba\u25c4\u2195\u203c\u00b6\u00a7\u25ac\u21a8\u2191\u2193'
                  '\u2192\u2190\u221f\u2194\u25b2\u25bc'))

# from the shapes of the glyphs: (font, glyph): character
BY_HAND = {
    (0, 0x00): ' ', (0, 0x01): '\u2610', (0, 0x02): '\u2611', (0, 0x03): '\u25cb', (0, 0x04): '\u25c9',
    (0, 0x05): '\u25b6', (0, 0x06): '\u25b2', (0, 0x07): '\u25bc', (0, 0x08): 'S', (0, 0x09): '1',
    (0, 0x0a): '2', (0, 0x0b): '3', (0, 0x0c): '4', (0, 0x0d): '\u2261', (0, 0x0e): '\u237e', (0, 0x0f): '[',
    (0, 0x10): '\u2588', (0, 0x11): '0', (0, 0x12): '0', (0, 0x13): '0', (0, 0x7f): ' ',
    (0, 0x97): '\u0152', (0, 0x98): '\u0178', (0, 0x99): '\u0153',
    (1, 0x1a): '\u2426',
}


NONE = (1, 0x1a)        # the glyph the terminal shows for a character it has not got


def defined(name, code):
    """The character a set is defined to have at a code, or None."""
    if name == 'ascii':
        return chr(code)
    if name == '94:0':
        return SPECIAL[code - 0x5f] if code >= 0x5f else chr(code)
    if name == '94:>':
        return chr(TECHNICAL[code - 0x21]) if TECHNICAL[code - 0x21] else None
    if name == '94:%5':
        u = MCS.get(code, code | 0x80)
        return chr(u) if u else None
    for iso, codec in ISO:
        if name == iso:
            try:
                return bytes([code | 0x80]).decode(codec)
            except UnicodeDecodeError:
                return None
    for pc, codec in PC:
        if name == pc:
            if code < 0x20:
                return PC_LOW[code]
            return bytes([code]).decode(codec) if code >= 0x80 else chr(code)
    return None


def main():
    sets = collections.OrderedDict()
    for l in open(sys.argv[1]):
        if l.startswith('#') or not l.strip():
            continue
        name, code, font, glyph = l.rstrip('\n').split('\t')
        sets.setdefault(name, {})[int(code, 16)] = (int(font), int(glyph, 16))

    table = {}
    order = ['ascii', '96:A', '94:0', '94:>', '94:%5'] + [n for n, _ in ISO[1:]] + [n for n, _ in PC]
    for name in order:
        for code, key in sorted(sets[name].items()):
            ch = defined(name, code)
            if ch is None or (key == (0, 0) and ch != ' ') or key == NONE:
                continue        # not displayed
            table.setdefault(key, ch)
    for i in range(0x20):
        table.setdefault((1, i), chr(0x2400 + i))
    for key, ch in BY_HAND.items():
        table.setdefault(key, ch)

    print('/* Generated by mkglyphs.py from the V2.1 firmware; do not edit. */')
    print()
    print('static const uint16_t glyphs[3][256] = {')
    for font in range(3):
        print('\t{')
        for base in range(0, 256, 8):
            print('\t\t' + ' '.join('0x%04x,' % ord(table.get((font, base + i), '\0')) for i in range(8)))
        print('\t},')
    print('};')
    for font in range(3):
        print('font %d: %d glyphs named' % (font, sum(1 for k in table if k[0] == font)), file=sys.stderr)

    if len(sys.argv) > 2:
        with open(sys.argv[2], 'w') as f:
            f.write('# set\tcode\tfont\tglyph\tunicode\tfrom\n')
            for name, codes in sets.items():
                for code, key in sorted(codes.items()):
                    ch, how = defined(name, code), 'set'
                    if ch is None or (key == (0, 0) and ch != ' '):
                        ch, how = table.get(key), 'glyph'
                    # a code page the firmware has differently than Python
                    if name.startswith('pc:') and table.get(key, ch) != ch:
                        ch, how = table[key], 'glyph'
                    if key == NONE:
                        ch = None
                    f.write('%s\t%02x\t%d\t%02x\t%s\t%s\n' % (name, code, key[0], key[1],
                            '%04x' % ord(ch) if ch else '-', how if ch else '-'))
    used = set(k for codes in sets.values() for k in codes.values())
    unnamed = sorted(k for k in used if k not in table)
    print('%d glyphs in use have no name: %s' % (len(unnamed), ' '.join('%d.%02x' % k for k in unnamed)),
          file=sys.stderr)


if __name__ == '__main__':
    main()
