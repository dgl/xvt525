#!/usr/bin/env python3
"""Host side of DEC TD/SMP (SSU): several terminal sessions multiplexed over one serial line.

  ssumux.py --listen 2323 [-n 4] [command ...]      wait for a TCP connection (MAME's -bitb socket)
  ssumux.py --device /dev/ttyUSB0 --baud 9600 ...   a real terminal on a serial port

Each session runs COMMAND (default: $SHELL) on its own pty. The terminal must have the sessions
assigned to the same comm port (Set-Up, Communication, Port select); F4 then cycles through them.

Protocol as described in https://github.com/mmastrac/blaze/blob/main/architecture/SSU.md (taken
from a VT420), with the differences seen on VT520/VT525 firmware V2.1 noted in
https://github.com/dgl/vt525-research/blob/main/re/notes/tdsmp.md. Commands are DC4 opcode
parameters FS; parameters are value + 40h.

  ssumux.py --plain --listen 2323 ...               one session, no multiplexing (faster)

--utf8 lets UTF-8 programs run on the terminal, which knows only 8-bit character sets. Output is
turned into ISO Latin-1 where that has the character, line drawing into the DEC Special Graphics
set (reached through G3 with a single shift, so the program's own G0/G1/GR use is left alone),
and anything else into a look-alike of the same width or '?'. Keyboard input goes the other way.
"""
import argparse, codecs, fcntl, os, pty, select, signal, socket, struct, sys, termios, time, unicodedata

DC4, FS, US, XON, XOFF = 0x14, 0x1c, 0x1f, 0x11, 0x13
GRANT = 2048        # credits kept available to the terminal for each session
LOW = 512           # top up when the terminal has fewer than this left
ESCAPES = {DC4: ord('T'), XON: ord('Q'), XOFF: ord('S')}


# Unicode -> one character of DEC Special Graphics
GRAPHICS = {'\u25c6': '`', '\u2666': '`', '\u2592': 'a', '\u2591': 'a', '\u2593': 'a', '\u2264': 'y',
            '\u2265': 'z', '\u03c0': '{', '\u2260': '|', '\u23ba': 'o', '\u23bb': 'p', '\u23bc': 'r',
            '\u23bd': 's', '\u23bf': 'm', '\u2409': 'b', '\u240c': 'c', '\u240d': 'd', '\u240a': 'e',
            '\u2424': 'h', '\u240b': 'i'}
LINES = {'LR': 'q', 'L': 'q', 'R': 'q', 'DU': 'x', 'U': 'x', 'D': 'x', 'DR': 'l', 'DL': 'k', 'RU': 'm',
         'LU': 'j', 'DRU': 't', 'DLU': 'u', 'DLR': 'w', 'LRU': 'v', 'DLRU': 'n'}
# Unicode -> ASCII or Latin-1 of the same width
LOOKALIKE = {
    '\u2022': '\xb7', '\u2219': '\xb7', '\u22c5': '\xb7', '\u2027': '\xb7', '\u2026': '.', '\u2013': '-',
    '\u2014': '-', '\u2015': '-', '\u2010': '-', '\u2011': '-', '\u2212': '-', '\u2018': "'", '\u2019': "'",
    '\u201a': ',', '\u201c': '"', '\u201d': '"', '\u201e': '"', '\u2039': '<', '\u203a': '>',
    '\u2190': '<', '\u2192': '>', '\u2191': '^', '\u2193': 'v', '\u21d0': '<', '\u21d2': '>', '\u21b3': '>',
    '\u21b5': '<', '\u25b6': '>', '\u25b8': '>', '\u25ba': '>', '\u25b7': '>', '\u25b9': '>', '\u276f': '>',
    '\u276e': '<', '\u25c0': '<', '\u25c2': '<', '\u25c4': '<', '\u25b2': '^', '\u25b4': '^', '\u25bc': 'v',
    '\u25be': 'v', '\u23f5': '>', '\u23f4': '<', '\u23f6': '^', '\u23f7': 'v',
    '\u25cf': '*', '\u23fa': '*', '\u25c9': '*', '\u2b24': '*', '\u25cb': 'o', '\u25ef': 'o', '\u25e6': 'o',
    '\u25a0': '#', '\u25aa': '#', '\u25fc': '#', '\u25a1': 'o', '\u25ab': 'o', '\u2610': 'o', '\u2611': 'x',
    '\u2612': 'x', '\u2713': '+', '\u2714': '+', '\u2717': 'x', '\u2718': 'x', '\u2715': 'x', '\u2716': 'x',
    '\u26a0': '!', '\u2139': 'i', '\u2605': '*', '\u2606': '*', '\u2217': '*', '\u2026': '.', '\u00a0': ' ',
    '\u2248': '~', '\u221e': '8', '\u2318': '#', '\u2325': '~', '\u21e7': '^', '\u23ce': '<', '\u21b2': '<',
    '\ufffd': '?', '\u20ac': 'E', '\u2122': 'T', '\u2030': '%', '\u2044': '/', '\u2215': '/',
}


def translate(ch):
    """A character above U+00FF as (is_graphics, bytes); the bytes fill as many columns as ch does."""
    if unicodedata.category(ch) in ('Mn', 'Me', 'Cf'):          # combining marks, joiners, selectors
        return False, b''
    if ch in GRAPHICS:
        return True, GRAPHICS[ch].encode()
    if ch in LOOKALIKE:
        return False, LOOKALIKE[ch].encode('latin-1')
    name = unicodedata.name(ch, '')
    if name.startswith('BOX DRAWINGS'):
        if 'DIAGONAL' in name:
            return False, b'X' if 'CROSS' in name else b'/' if 'UPPER RIGHT TO' in name else b'\\'
        words = name.replace('HORIZONTAL', 'LEFT RIGHT').replace('VERTICAL', 'UP DOWN').split()
        ends = ''.join(sorted(w[0] for w in set(words) & {'UP', 'DOWN', 'LEFT', 'RIGHT'}))
        if ends in LINES:
            return True, LINES[ends].encode()
    if '\u2580' <= ch <= '\u2590' or '\u2594' <= ch <= '\u259f':    # block elements
        return False, b'#'
    if '\u2800' <= ch <= '\u28ff' or '\u2720' <= ch <= '\u274b':    # braille (spinners), dingbat stars
        return False, b'*'
    if unicodedata.east_asian_width(ch) in ('W', 'F'):
        return False, b'??'
    flat = unicodedata.normalize('NFKD', ch)[:1]
    if flat != ch and ord(flat) < 0x100 and flat.isprintable():
        return False, flat.encode('latin-1')
    return False, b'?'


class Utf8Output:
    """UTF-8 from a program -> bytes for the terminal."""
    def __init__(self):
        self.decoder = codecs.getincrementaldecoder('utf-8')('replace')
        self.cache = {}
        self.designated = False     # G3 was set to Special Graphics by the previous character

    def feed(self, data):
        out = bytearray()
        for ch in self.decoder.decode(data):
            if ch < '\u0100':
                out.append(ord(ch))
                self.designated = False     # anything may have been a reset
                continue
            if ch not in self.cache:
                self.cache[ch] = translate(ch)
            graphics, b = self.cache[ch]
            if graphics:
                if not self.designated:
                    out += b'\x1b+0'        # G3 = DEC Special Graphics
                    self.designated = True
                out += b'\x1bO' + b         # SS3: next character from G3
            elif b:
                out += b
                self.designated = False
        return bytes(out)


def utf8_input(data):
    """Bytes from the terminal -> UTF-8. 8-bit C1 controls become ESC Fe."""
    out = bytearray()
    for b in data:
        if b < 0x80:
            out.append(b)
        elif b < 0xa0:
            out += bytes([0x1b, b - 0x40])
        else:
            out += chr(b).encode()
    return bytes(out)


def log(*a):
    if ARGS.verbose:
        print('%8.3f' % (time.time() - T0), *a, file=sys.stderr, flush=True)


def encode_credits(n):
    return bytes([0x20 | (n >> 10) & 0x1f, 0x20 | (n >> 5) & 0x1f, 0x40 | (n >> 10) & 0x20 | n & 0x1f])


def decode_credits(p):
    """p is the parameter bytes after the session id: [x] [y] z, z being the only one >= 40h."""
    z = p[-1]
    mid = [b & 0x1f for b in p[:-1]]
    while len(mid) < 2:
        mid.insert(0, 0)
    return (z & 0x20) << 10 | mid[0] << 10 | mid[1] << 5 | z & 0x1f


class Session:
    def __init__(self, number, command, term):
        self.number = number
        self.open = False
        self.credits = 0        # bytes we may send to the terminal
        self.granted = 0        # bytes the terminal may still send to us
        self.pending = b''      # pty output waiting for credits
        self.utf8 = Utf8Output() if ARGS.utf8 else None
        self.pid, self.fd = pty.fork()
        if self.pid == 0:
            for sig in (signal.SIGINT, signal.SIGQUIT, signal.SIGTSTP):     # may be ignored if we run in the background
                signal.signal(sig, signal.SIG_DFL)
            os.environ['TERM'] = term
            os.environ['SSU_SESSION'] = str(number)
            os.execvp(command[0], command)
        fcntl.ioctl(self.fd, termios.TIOCSWINSZ, struct.pack('HHHH', ARGS.rows, ARGS.columns, 0, 0))
        self.alive = True

    def interrupts(self, data):
        """Is there a key in data that makes the tty driver signal the program and flush its output?"""
        try:
            attr = termios.tcgetattr(self.fd)
        except termios.error:
            return False
        if not attr[3] & termios.ISIG or attr[3] & termios.NOFLSH:
            return False
        return any(attr[6][i][0] in data for i in (termios.VINTR, termios.VQUIT, termios.VSUSP) if attr[6][i] != b'\0')

    def keys(self, data):
        """Keyboard input for the program. An interrupt key also throws away the output from before it: what we
        hold and what the program has already written to the pty (Linux leaves several kilobytes there).
        The end of it is kept, as that is where the program's reaction to the key is."""
        os.write(self.fd, utf8_input(data) if self.utf8 else data)
        if not self.interrupts(data):
            return
        tail, deadline = b'', time.time() + 0.2
        while time.time() < deadline and select.select([self.fd], [], [], 0.03)[0]:
            try:
                tail = (tail + os.read(self.fd, 65536))[-512:]
            except OSError:
                break
        if len(tail) == 512 and b'\n' in tail:
            tail = tail[tail.index(b'\n') + 1:]
        if self.utf8:
            self.utf8 = Utf8Output()
            tail = self.utf8.feed(tail)
        self.pending = tail


class Mux:
    def __init__(self, rfd, wfd, sessions):
        self.rfd, self.wfd = rfd, wfd
        self.sessions = sessions
        self.enabled = False
        self.rx_session = None      # session the terminal is sending for
        self.tx_session = None      # session we last selected
        self.command = None         # bytes of a command being received, after DC4
        self.paused = False         # terminal sent XOFF
        self.out = b''
        self.last_probe = 0
        self.unanswered = 0
        self.parity_hint = False
        self.budget = 0
        self.last_flush = time.time()

    # ---- sending
    def send(self, data):
        self.out += data

    def send_command(self, body):
        log('->', body)
        self.send(bytes([DC4]) + body + bytes([FS]))

    def flush(self):
        """Write no faster than the line: what is already in a buffer cannot be held back by XOFF."""
        now = time.time()
        self.budget = min(self.budget + (now - self.last_flush) * ARGS.baud / 10, max(32, ARGS.baud / 400))
        self.last_flush = now
        n = min(len(self.out), int(self.budget))
        if n and not self.paused:
            n = os.write(self.wfd, self.out[:n])
            self.out = self.out[n:]
            self.budget -= n

    def grant(self, s):
        if s.open and s.granted < LOW:
            add = GRANT - s.granted
            s.granted += add
            self.send_command(b'+' + bytes([0x40 + s.number]) + encode_credits(add))

    def pump(self, s):
        """Send as much pending pty output for s as its credits allow."""
        if not (self.enabled and s.open and s.pending and s.credits > 0):
            return
        if self.tx_session is not s:
            self.send_command(b'#' + bytes([0x40 + s.number]))
            self.tx_session = s
        data, s.pending = s.pending[:s.credits], s.pending[s.credits:]
        s.credits -= len(data)
        out = bytearray()
        for b in data:
            if b in ESCAPES:
                out += bytes([DC4, ESCAPES[b]])
            else:
                out.append(b)
        self.send(bytes(out))

    # ---- receiving
    def received(self, data):
        if not self.enabled and bytes([DC4 | 0x80]) in data and not self.parity_hint:
            self.parity_hint = True
            print('ssumux: the terminal answers with the top bit set: it is sending 7 bits with parity. '
                  'Set Word size to 8 bits and Parity to None (Set-Up, Communication).', file=sys.stderr, flush=True)
        for b in data:
            if b == XOFF:                   # link level, wherever it appears
                self.paused = True
            elif b == XON:
                self.paused = False
            elif self.command is not None:
                if not self.command and b in b'QST':
                    self.command = None
                    self.data(bytes([{0x51: XON, 0x53: XOFF, 0x54: DC4}[b]]))
                elif b == FS:
                    body, self.command = bytes(self.command), None
                    self.handle(body)
                elif len(self.command) < 64:
                    self.command.append(b)
                else:                       # not a command: noise
                    self.command = None
            elif b == DC4:
                self.command = bytearray()
            elif self.enabled:
                self.data(bytes([b]))

    def data(self, data):
        s = self.rx_session
        if s and s.alive:
            s.granted -= len(data)
            s.keys(data)
            self.grant(s)

    def session(self, code):
        return self.sessions.get(code - 0x40)

    def handle(self, body):
        log('<-', body)
        if not body:
            return
        op, p = body[0:1], body[1:]
        if op == b'!':
            self.unanswered = 0
            if p[:1] == b'@':               # terminal says it is disabled: start again and say we are enabled
                self.enabled = False
                self.rx_session = self.tx_session = None
                for s in self.sessions.values():
                    s.open = False
                    s.credits = s.granted = 0
                self.send_command(b'!A' + p[1:2] + bytes([0x40 + len(self.sessions)]))
            else:                           # answer to our probe
                self.send_command(b'=!a@')
                if p[:1] == b'B':           # it still has sessions from an earlier host: have it name them
                    self.enabled = True
                    self.send_command(b';')
                else:
                    self.start()
        elif op == b'=':
            if p[:1] == b'!' and p[-1:] == b'@':
                self.start()
            elif p[:1] == b'"' and p[-1:] in b'@c':      # c: seen when the terminal has the session open already
                s = self.session(p[1])
                if s:
                    s.open = True
                    self.grant(s)
        elif op == b'"':                    # terminal opens a session
            s = self.session(p[0])
            self.send_command(b'="' + p[:1] + (b'@' if s else b'e'))
            if s:
                s.open = True
                self.grant(s)
        elif op == b'#':
            s = self.session(p[0])
            self.rx_session = s
            self.send_command(b'=#' + p[:1] + (b'@' if s else b'e'))
            if s:
                self.grant(s)
        elif op == b'+':
            s = self.session(p[0])
            if s:
                s.open = True               # the report for our open request does not always arrive
                s.credits += decode_credits(p[1:])
                self.grant(s)
        elif op == b'0':
            s = self.session(p[0])
            if s:
                s.credits = 0
            self.send_command(b'=0' + p[:1] + b'@')
        elif op == b'-':
            s = self.session(p[0])
            self.send_command(b'=-' + p[:1] + b'@')
            if s:
                s.granted = 0
                self.grant(s)
        elif op == b'*':
            for s in self.sessions.values():
                if p[:1] == b'@' or self.session(p[0]) is s:
                    s.credits = s.granted = 0
            self.send_command(b'=*' + p[:1] + b'@')
            for s in self.sessions.values():
                self.grant(s)
        elif op == b'.':
            s = self.session(p[0])
            if s:
                s.open = False
            self.send_command(b'=.' + p[:1] + b'@')
        elif op == b'/':
            self.enabled = False
            self.send_command(b'=/a@')
        elif op == b'?':
            s = self.session(p[0])
            self.send_command(b'=?' + p[:1] + (b'@' if s and s.open else b'e'))
        elif op == b'<':                    # the terminal starts naming its sessions
            self.send_command(b'=<a@')
        elif op == b'>':                    # ... and has finished: open the ones it did not name
            self.send_command(b'=>a@')
            self.open_all()
        elif op == b';':
            self.send_command(b'=;a@')
            self.send_command(b'<')
            self.open_all()
            self.send_command(b'>')

    def start(self):
        if not self.enabled:
            self.enabled = True
            self.open_all()

    def open_all(self):
        for s in self.sessions.values():
            if s.alive and not s.open:
                self.send_command(b'"' + bytes([0x40 + s.number]) + b'@')

    # ---- main loop
    def run(self):
        while any(s.alive for s in self.sessions.values()):
            if not self.enabled and time.time() - self.last_probe > 2:
                self.last_probe = time.time()
                self.unanswered += 1
                if self.unanswered == 5:
                    print('ssumux: no answer from the terminal yet. It answers only when two or more sessions are '
                          'assigned to this port (Set-Up, Communication, Port select) and the speeds agree; '
                          '-vv shows what it sends.', file=sys.stderr, flush=True)
                self.paused = False         # line noise before the link is up may have looked like XOFF or DC4
                self.command = None
                self.send_command(b'!@A' + bytes([0x40 + len(self.sessions)]))
            for s in self.sessions.values():
                self.pump(s)
            self.flush()
            # little is read ahead of what the terminal has taken, so that the program is the one that waits
            fds = [self.rfd] + [s.fd for s in self.sessions.values() if s.alive and len(s.pending) < 256]
            r, _, _ = select.select(fds, [], [], 0.002 if self.out and not self.paused else 0.5)
            for fd in r:
                if fd == self.rfd:
                    data = os.read(fd, 4096)
                    if not data:
                        return
                    if ARGS.verbose > 1:
                        log('rx', data)
                    self.received(data)
                else:
                    s = next(s for s in self.sessions.values() if s.fd == fd)
                    try:
                        data = os.read(fd, 512)
                    except OSError:
                        data = b''
                    if data:
                        s.pending += s.utf8.feed(data) if s.utf8 else data
                    else:
                        s.alive = False
                        if s.open:
                            s.open = False
                            self.send_command(b'.' + bytes([0x40 + s.number]) + b'@')


def run_plain(rfd, wfd, s):
    """One session, no multiplexing: bytes straight through, XON/XOFF from the terminal honoured."""
    paused, budget, last = False, 0, time.time()
    while s.alive:
        now = time.time()
        budget = min(budget + (now - last) * ARGS.baud / 10, max(32, ARGS.baud / 400))
        last = now
        n = min(len(s.pending), int(budget))
        if n and not paused:
            n = os.write(wfd, s.pending[:n])
            s.pending = s.pending[n:]
            budget -= n
        fds = [rfd] + ([s.fd] if len(s.pending) < 256 else [])
        r, _, _ = select.select(fds, [], [], 0.002 if s.pending and not paused else 0.5)
        if rfd in r:
            data = os.read(rfd, 4096)
            if not data:
                return
            keys = bytes(b for b in data if b not in (XON, XOFF))
            for b in data:
                if b in (XON, XOFF):
                    paused = b == XOFF
            if keys:
                s.keys(keys)
        if s.fd in r:
            try:
                data = os.read(s.fd, 512)
            except OSError:
                data = b''
            if data:
                s.pending += s.utf8.feed(data) if s.utf8 else data
            else:
                s.alive = False


def main():
    global ARGS, T0
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--listen', type=int, metavar='PORT', help='accept one TCP connection on 127.0.0.1:PORT')
    ap.add_argument('--device', help='serial device')
    ap.add_argument('--baud', type=int, default=9600)
    ap.add_argument('-n', '--sessions', type=int, default=2)
    ap.add_argument('--term', default='vt520')
    ap.add_argument('--rows', type=int, default=24)
    ap.add_argument('--columns', type=int, default=80)
    ap.add_argument('--plain', action='store_true', help='one session without TD/SMP (the terminal in its default '
                    'port assignment); about 2.5 times the throughput')
    ap.add_argument('--utf8', action='store_true', help='translate between UTF-8 programs and the terminal')
    ap.add_argument('-v', '--verbose', action='count', default=0, help='log protocol commands to stderr; twice: received bytes too')
    ap.add_argument('command', nargs=argparse.REMAINDER)
    ARGS = ap.parse_args()
    T0 = time.time()
    command = ARGS.command or [os.environ.get('SHELL', '/bin/sh')]

    if ARGS.listen:
        srv = socket.socket()
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        srv.bind(('127.0.0.1', ARGS.listen))
        srv.listen(1)
        conn, _ = srv.accept()
        rfd = wfd = conn.fileno()
    elif ARGS.device:
        rfd = wfd = os.open(ARGS.device, os.O_RDWR | os.O_NOCTTY)
        attr = termios.tcgetattr(rfd)
        speed = getattr(termios, 'B%d' % ARGS.baud)
        attr[0] = 0                                          # no input processing: XON/XOFF is ours to see
        attr[1] = 0
        attr[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        attr[3] = 0
        attr[4] = attr[5] = speed
        attr[6][termios.VMIN], attr[6][termios.VTIME] = 1, 0
        termios.tcsetattr(rfd, termios.TCSANOW, attr)
    else:
        ap.error('give --listen or --device')

    signal.signal(signal.SIGCHLD, signal.SIG_DFL)
    if ARGS.plain:
        run_plain(rfd, wfd, Session(1, command, ARGS.term))
        return
    sessions = {n: Session(n, command, ARGS.term) for n in range(1, ARGS.sessions + 1)}
    Mux(rfd, wfd, sessions).run()


if __name__ == '__main__':
    main()
