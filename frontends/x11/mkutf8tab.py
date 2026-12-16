#!/usr/bin/env python3
"""Generate utf8tab.h: what to send a VT525 for each character above U+00FF.

usage: mkutf8tab.py names.tsv > utf8tab.h
       mkutf8tab.py -b > boxtab.h

names.tsv is written by core/mkglyphs.py: the Unicode character at each
code of each of the terminal's character sets.  A character that is in one
of the sets that can be designated is sent from that set.  The rest get a
character that looks alike, from DEC Special Graphics or ISO Latin-1 and of
the same width, or a question mark.
"""
import sys
import unicodedata

# The sets used, in order of preference, with what follows ESC to make
# each G3.  ISO Latin-1 is not here: it is what the terminal is left in.
SETS = (('94:0', '+0'), ('96:B', '/B'), ('96:F', '/F'), ('96:L', '/L'), ('96:H', '/H'), ('96:M', '/M'),
        ('94:>', '+>'), ('94:%5', '+%5'))
# The DEC Turkish, Greek, Hebrew and Cyrillic sets (%0, "?, "4, &4) have
# nothing that these have not.

# one character of DEC Special Graphics
GRAPHICS = {
    0x25c6: '`', 0x2666: '`', 0x2592: 'a', 0x2591: 'a', 0x2593: 'a', 0x2264: 'y', 0x2265: 'z',
    0x03c0: '{', 0x2260: '|', 0x23ba: 'o', 0x23bb: 'p', 0x23bc: 'r', 0x23bd: 's', 0x23bf: 'm',
    0x2409: 'b', 0x240c: 'c', 0x240d: 'd', 0x240a: 'e', 0x2424: 'h', 0x240b: 'i',
}
LINES = {
    'LR': 'q', 'L': 'q', 'R': 'q', 'DU': 'x', 'U': 'x', 'D': 'x', 'DR': 'l', 'DL': 'k', 'RU': 'm',
    'LU': 'j', 'DRU': 't', 'DLU': 'u', 'DLR': 'w', 'LRU': 'v', 'DLRU': 'n',
}
# ASCII or Latin-1 of the same width
LOOKALIKE = {
    0x2022: '\xb7', 0x2219: '\xb7', 0x22c5: '\xb7', 0x2027: '\xb7', 0x2026: '.', 0x2013: '-',
    0x2014: '-', 0x2015: '-', 0x2010: '-', 0x2011: '-', 0x2212: '-', 0x2018: "'", 0x2019: "'",
    0x201a: ',', 0x201c: '"', 0x201d: '"', 0x201e: '"', 0x2039: '<', 0x203a: '>',
    0x21d0: '<', 0x21b3: '>',
    0x21b5: '<', 0x25b6: '>', 0x25b8: '>', 0x25ba: '>', 0x25b7: '>', 0x25b9: '>', 0x276f: '>',
    0x276e: '<', 0x25c0: '<', 0x25c2: '<', 0x25c4: '<', 0x25b2: '^', 0x25b4: '^', 0x25bc: 'v',
    0x25be: 'v', 0x23f5: '>', 0x23f4: '<', 0x23f6: '^', 0x23f7: 'v',
    0x25cf: '*', 0x23fa: '*', 0x25c9: '*', 0x2b24: '*', 0x25cb: 'o', 0x25ef: 'o', 0x25e6: 'o',
    0x25a0: '#', 0x25aa: '#', 0x25fc: '#', 0x25a1: 'o', 0x25ab: 'o', 0x2610: 'o', 0x2611: 'x',
    0x2612: 'x', 0x2713: '+', 0x2714: '+', 0x2717: 'x', 0x2718: 'x', 0x2715: 'x', 0x2716: 'x',
    0x26a0: '!', 0x2139: 'i', 0x2605: '*', 0x2606: '*', 0x2217: '*', 0x2248: '~', 0x221e: '8',
    0x2318: '#', 0x2325: '~', 0x21e7: '^', 0x23ce: '<', 0x21b2: '<', 0xfffd: '?', 0x20ac: 'E',
    0x2122: 'T', 0x2030: '%', 0x2044: '/', 0x2215: '/',
}


# another character that one of the sets has
ALIKE = {
    0x23b2: 0x23a1, 0x23b3: 0x23a3,                     # summation, as brackets
    0x27f5: 0x2190, 0x27f6: 0x2192, 0x21e6: 0x2190, 0x21e8: 0x2192, 0x21e7: 0x2191, 0x21e9: 0x2193,
    0x2b05: 0x2190, 0x27a1: 0x2192, 0x2b06: 0x2191, 0x2b07: 0x2193, 0x279c: 0x2192, 0x2794: 0x2192,
    0x21a6: 0x2192, 0x27f9: 0x21d2, 0x27fa: 0x21d4, 0x2194: 0x21d4, 0x27f7: 0x21d4,
    0x25ba: 0x2192, 0x25c4: 0x2190, 0x25b6: 0x2192, 0x25c0: 0x2190,
    0x2206: 0x0394, 0x2126: 0x03a9, 0x2211: 0x03a3, 0x220f: 0x03a0, 0x03f5: 0x03b5, 0x03d5: 0x03c6,
    0x03d1: 0x03b8, 0x03f1: 0x03c1, 0x03d6: 0x03c0, 0x2208: 0x03b5, 0x2205: 0x00d8, 0x2300: 0x00d8,
    0x2245: 0x2243, 0x2248: 0x2243, 0x2242: 0x2243, 0x2286: 0x2282, 0x2287: 0x2283,
    0x22c0: 0x2227, 0x22c1: 0x2228, 0x22c2: 0x2229, 0x22c3: 0x222a, 0x2a2f: 0x00d7, 0x2715: 0x00d7,
    0x2713: 0x221a, 0x2714: 0x221a, 0x222e: 0x222b, 0x22ef: 0x00b7, 0x2666: 0x25c6, 0x25c7: 0x25c6,
    0x25c8: 0x25c6, 0x2b25: 0x25c6, 0x2591: 0x2592, 0x2593: 0x2592, 0x23af: 0x2500, 0x2015: 0x2500,
    0x2014: 0x2500, 0x2212: 0x2500, 0x23d0: 0x2502, 0x2223: 0x2502, 0x2758: 0x2502,
}

def read_sets(path):
    """{character: (index into SETS, code)} for what the sets have."""
    index = {name: n for n, (name, _) in enumerate(SETS)}
    exact = {}
    for l in open(path):
        if l.startswith('#'):
            continue
        name, code, font, glyph, uni, how = l.rstrip('\n').split('\t')
        if name not in index or uni == '-':
            continue
        cp = int(uni, 16)
        # a blank, or the terminal's sign for a character it has not got
        if cp < 0x100 or (int(font), int(glyph, 16)) in ((0, 0), (1, 0x1a)):
            continue
        old = exact.get(cp)
        if old is None or index[name] < old[0]:
            exact[cp] = (index[name], int(code, 16))
    return exact


def translate(cp, exact):
    """(kind, byte): kind is DROP, CHAR, WIDE or the number of a set."""
    ch = chr(cp)
    if unicodedata.category(ch) in ('Mn', 'Me', 'Cf'):
        return 'DROP', 0
    if cp in exact:
        return exact[cp]
    if cp in ALIKE and ALIKE[cp] >= 0x100:
        return exact[ALIKE[cp]]
    if cp in ALIKE:
        return 'CHAR', ALIKE[cp]
    if cp in GRAPHICS:
        return 0, ord(GRAPHICS[cp])
    if cp in LOOKALIKE:
        return 'CHAR', ord(LOOKALIKE[cp])
    name = unicodedata.name(ch, '')
    if name.startswith('BOX DRAWINGS'):
        if 'DIAGONAL' in name:
            return 'CHAR', ord('X' if 'CROSS' in name else '/' if 'UPPER RIGHT TO' in name else '\\')
        words = name.replace('HORIZONTAL', 'LEFT RIGHT').replace('VERTICAL', 'UP DOWN').split()
        ends = ''.join(sorted(w[0] for w in set(words) & {'UP', 'DOWN', 'LEFT', 'RIGHT'}))
        if ends in LINES:
            return 0, ord(LINES[ends])
    if 0x2580 <= cp <= 0x2590 or 0x2594 <= cp <= 0x259f:
        return 'CHAR', ord('#')
    if 0x2800 <= cp <= 0x28ff or 0x2720 <= cp <= 0x274b:
        return 'CHAR', ord('*')
    if unicodedata.east_asian_width(ch) in ('W', 'F'):
        return 'WIDE', 0
    # without its accents, or in its plain form
    flat = unicodedata.normalize('NFKD', ch)
    base = ''.join(c for c in flat if unicodedata.category(c) not in ('Mn', 'Me'))
    if base != ch and len(base) == 1:
        if ord(base) in exact:
            return exact[ord(base)]
        if ord(base) < 0x100 and base.isprintable():
            return 'CHAR', ord(base)
    return 'CHAR', ord('?')


def boxarms():
    """Print boxtab.h: the arms of each box drawing character, two bits
    each for up, down, left and right: 1 light, 2 heavy, 3 double."""
    styles = {'LIGHT': 1, 'SINGLE': 1, 'HEAVY': 2, 'DOUBLE': 3}
    dirs = {'UP': (0,), 'DOWN': (1,), 'LEFT': (2,), 'RIGHT': (3,), 'VERTICAL': (0, 1), 'HORIZONTAL': (2, 3)}
    table = []
    for cp in range(0x2500, 0x2580):
        name = unicodedata.name(chr(cp))[len('BOX DRAWINGS '):]
        if 'DIAGONAL' in name:
            table.append(0)
            continue
        for word in ('DOUBLE DASH', 'TRIPLE DASH', 'QUADRUPLE DASH', 'ARC', 'AND'):
            name = name.replace(word, '')
        arm, prefix, waiting = [0, 0, 0, 0], 0, []
        for word in name.split():
            if word in styles:
                if waiting:             # "DOWN LIGHT": the style follows
                    for d in waiting:
                        arm[d] = styles[word]
                    waiting, prefix = [], 0
                else:
                    prefix = styles[word]
            else:
                for d in dirs[word]:
                    if prefix:
                        arm[d] = prefix
                    else:
                        waiting.append(d)
        assert not waiting and any(arm), name
        table.append(arm[0] | arm[1] << 2 | arm[2] << 4 | arm[3] << 6)
    print('/* Generated by mkutf8tab.py -b from Unicode %s; do not edit. */' % unicodedata.unidata_version)
    print()
    print('static const uint8_t boxarms[128] = {')
    for at in range(0, 128, 8):
        print('\t' + ' '.join('0x%02x,' % v for v in table[at:at + 8]))
    print('};')


def main():
    if sys.argv[1] == '-b':
        boxarms()
        return
    exact = read_sets(sys.argv[1])
    runs, count = [], {}
    for cp in range(0x100, 0x30000):
        if 0xd800 <= cp < 0xe000:
            continue
        t = translate(cp, exact)
        if t == ('CHAR', ord('?')):
            continue
        how = 'exact' if cp in exact else t[0] if isinstance(t[0], str) else 'alike'
        count[how] = count.get(how, 0) + 1
        # not the character itself: a soft font may do better
        t = t + (how in ('alike', 'CHAR'),)
        if runs and runs[-1][1] == cp - 1 and runs[-1][2] == t:
            runs[-1][1] = cp
        else:
            runs.append([cp, cp, t])
    print('/* Generated by mkutf8tab.py from Unicode %s; do not edit. */' % unicodedata.unidata_version)
    print()
    print('/* What follows ESC to make each character set G3. */')
    print('static const char *const utf8sets[] = {')
    for name, seq in SETS:
        print('\t"%s",' % seq.replace('"', '\\"'))
    print('};')
    print()
    print('static const struct utf8map utf8tab[] = {')
    for first, last, (kind, byte, approx) in runs:
        print('\t{ 0x%05x, 0x%05x, %s%s, 0x%02x },' % (first, last, 'U_APPROX | ' if approx else '',
              '(U_SET + %d)' % kind if isinstance(kind, int) else 'U_' + kind, byte))
    print('};')
    print(', '.join('%s %d' % kv for kv in sorted(count.items())), file=sys.stderr)
    for n, (name, _) in enumerate(SETS):
        print('%-6s %d' % (name, sum(1 for v in exact.values() if v[0] == n)), file=sys.stderr)


if __name__ == '__main__':
    main()
