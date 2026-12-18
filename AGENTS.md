# Notes for agents working on this repository

`xvt525` is a DEC VT525 terminal emulated at ROM level: the terminal's own firmware runs on a
model of its hardware (a standalone C core), in an X11 window that connects the terminal's
Comm1 to a pseudo-terminal. The owner has a physical VT520 (firmware V2.1) used as a black-box
reference; nothing has been measured on a real VT525.

## This repository and the research

The hardware and firmware were worked out in another repository,
https://github.com/dgl/vt525-research. It holds the notes (`re/notes/`), the scripts that
produced them (`re/scripts/`: disassembler, dumpers, fuzzing harness) and a MAME driver patch.
This code began there and was split out with its history; the copy of it there is to be
removed.

- The notes are the evidence for every hardware and firmware claim this code rests on. Read
  them before guessing:
  [the board](https://github.com/dgl/vt525-research/blob/main/re/notes/hardware.md),
  [the gate array: memory, registers, display, ports](https://github.com/dgl/vt525-research/blob/main/re/notes/asic-registers.md),
  [what the firmware does and where it keeps things](https://github.com/dgl/vt525-research/blob/main/re/notes/firmware.md),
  [the emulators and what they assume](https://github.com/dgl/vt525-research/blob/main/re/notes/emulators.md),
  [character sets](https://github.com/dgl/vt525-research/blob/main/re/notes/charsets.md),
  [sessions and TD/SMP](https://github.com/dgl/vt525-research/blob/main/re/notes/tdsmp.md),
  [firmware audit](https://github.com/dgl/vt525-research/blob/main/re/notes/firmware-audit.md).
- When a change here rests on something new about the hardware or firmware, or shows a note
  to be wrong, update the note in the research repository as well. A change that is only
  about the frontend needs none.
- Claims in the notes are marked *seen*, *inferred* or *guess*, with the address or the
  experiment. When a later test contradicts a note, correct the note.

## Layout

| Path | What |
|---|---|
| `core/` | Standalone core: `mcs51.c` (8032), `vt525.c` (gate array, UARTs, EEPROM, video), `lk411.c` (keyboard) |
| `frontends/x11/` | `xvt525`: X11 window, pty, UTF-8 translation, soft-font Unicode, TD/SMP sessions (`mux.c`) |
| `regress/` | `vtrun` (headless runner), `vtfilter`, and `make check` (boot and filter checks against expected output) |
| `tools/ssumux.py` | Python reference for the TD/SMP host side that `mux.c` was ported from |
| `tools/vtshow.sh` | Steps through display features a screen at a time, to compare with a real terminal; `regress/show.sh` renders the same steps to pictures |
| `tools/vtaltkeys/` | Defines Alt+key to send ESC and the key's character (needs `xvt525 -S`) |
| `roms/` | Firmware images, if kept here. User-supplied, gitignored, never commit or upload them |
| `.scratch/` | Gitignored scratch space. Use it; `/` is nearly full |

## Building and checking

```
cd frontends/x11 && make            # GNUmakefile on Linux and macOS, Makefile (bsd.prog.mk) on OpenBSD
cd regress && make check ROM=../roms/vt525/23-011ed-00.e23
```

- Linux finds X, fontconfig and FreeType with pkg-config. macOS takes them from XQuartz in
  `/opt/X11` (`make X11BASE=...` for another place) and needs no pkg-config.
- `compat/` holds what other systems lack of OpenBSD. On macOS that includes `poll()`, done
  with `select()`: the system's own does not work on devices, which a pseudo-terminal is.
  `CFLAGS='-O2 -DCOMPAT_POLL -DCOMPAT_REALLOCARRAY' make` builds those parts on Linux, which
  is how to test them without a Mac. The owner has built and run the macOS build on one.

- Build with no warnings. The code is plain C in OpenBSD KNF, X11 only, minimal
  dependencies (fontconfig and FreeType only in the pledged font helper).
- `xvt525` pledges `stdio tty` once everything is open; the font helper `stdio rpath`.
  Anything new that opens files or sockets must happen before the pledge.
- Lint the manual with `mandoc -Tlint xvt525.1` on OpenBSD (only the RCS id style note
  is expected).
- The man page is part of the change. Update it with the code, and the notes in the research
  repository where they are touched (see above).

## Testing recipes that worked

- `regress/vtrun -e nvram -i time:text -k time:hexcode -c cells -m memory -p ppm rom seconds`
  runs the terminal headless. Its stdout is what the terminal transmits; screen text is only
  in the `-c` output. The self-test takes about 16 emulated seconds; input before then is lost.
- GUI tests run under `Xvfb` with `xdotool` on Linux. OpenBSD has no xdotool; a ten-line
  XTest program does the same job.
- To compare two builds, send one deterministic byte stream through both and diff the final
  screenshots. Hide the cursor first, and allow for the session icons in the window frame,
  which change with time.
- Idle cost is a regression target: about 50 ms of CPU per 10 s, a handful of wakeups.
- Stop only processes you started, by pid. Do not `pkill` by name on a shared machine.

## Things that were learned the hard way

**Time.** The firmware assumes it owns a CPU and times things itself.
- The frontend skips the firmware's idle loops and sleeps until the screen would change.
- Running the terminal ahead of real time ("fast output", soft-font loads) must stop while
  a key is held: the firmware times auto-repeat itself. Without that, one held ^L became
  hundreds, and typing during output doubled keys.
- Fast output applies when session 1's Fkey rate limit is None and `-A` is not given.

**The line.**
- Programs pad by the pty's speed (OpenBSD ksh pads clear-screen with NULs). The pty is told
  the terminal's speed. ksh reads it once at start, so it is set before exec.
- With `-m` the terminal accepts about 2500 characters a second per session whatever the line
  speed (the real VT520 measured the same), so those ptys are told at most 19200.
- The pty's window size follows the session's page (columns, and lines per *page*, not
  lines per screen). Page lengths the firmware takes: 24, 25, 36, 42, 48, 72.

**Sessions (TD/SMP).** See [tdsmp.md](https://github.com/dgl/vt525-research/blob/main/re/notes/tdsmp.md).
- The terminal only joins when two or more sessions share Comm1. Otherwise it prints the
  probe as text (`!@AD`), so the frontend reads the port assignment first and only then probes.
- Never poll a session's pty for reading while it has no credits: that was a 100% CPU loop.
- The firmware itself writes a credit count over a session's word size and rate limits when
  the transmit rate limit is None (3:C9A9). The core puts the store right (`vt525_mend()`),
  except with `-A`. Settings that change by themselves are not always the emulator's doing.

**Keyboard.** Keys map by X keysym by default (so xmodmap and swapped Ctrl/Caps work, and the
logo keys stay with the window manager); `-k` maps by position. Esc is sent as Ctrl+3,
because an LK411 has F11 there.

**Display.**
- `DISPLAY.md` says how the picture is made and how far each part of it is known to be
  right. Keep it in step with `vt525_screen()` and `vt525_render()`.
- Smooth scroll is three gate array registers (first line, last line, scanline offset);
  see [asic-registers.md](https://github.com/dgl/vt525-research/blob/main/re/notes/asic-registers.md).
- Soft fonts: one 96-character set, loaded in both the 80- and 132-column forms, and the
  firmware repaints the whole screen after every load. Unicode the terminal lacks is drawn
  through it (`soft.c`). Sessions share it, but each must load a shape itself to use it, and
  which slots are in use is read from page memory, not only the screen
  ([charsets.md](https://github.com/dgl/vt525-research/blob/main/re/notes/charsets.md)).
- A blank EEPROM boots without the window frame and status line; a fully saved one shows
  them. `nvdefault.h` is an image the firmware wrote itself, generated by `mknvram.py`
  driving Set-Up with key presses.

**Reading firmware state.** Several frontend features read the terminal's RAM directly
(title, port assignment, rate limits, page size). These offsets are for firmware V2.1 only
and are guarded by a ROM CRC check (`vt->known`). Each one is recorded in
[firmware.md](https://github.com/dgl/vt525-research/blob/main/re/notes/firmware.md) with how
it was found, usually by changing a setting and comparing memory dumps.

## Security notes

- [firmware-audit.md](https://github.com/dgl/vt525-research/blob/main/re/notes/firmware-audit.md)
  records a memory-safety review of the V2.1 firmware by
  fuzzing in emulation: what was found, what was checked and found bounded, and what was
  not covered. Treat it as the starting point; do not repeat that work from scratch.
- The terminal has features that send host-chosen text back to the host, or let the host say
  what keys send: a loaded answerback message is returned on ENQ, the screen can be sent, and
  keys and macros can be defined. That is genuine VT520 behaviour, and it matters more for
  `xvt525` than for a serial terminal because the "host" is the user's shell: displaying
  untrusted bytes can type into it. `frontends/x11/filter.c` leaves these control functions
  out of what the terminal is sent unless `-S` or `-A` is given; the manual's SECURITY section
  lists them, and the audit notes record what was tried on the firmware.
- The filter must judge exactly what the firmware will act on. The firmware drops the eighth
  bit at VT100 level and in VT52 mode, and takes 0xA0-0xFF as 0x20-0x7F inside a sequence;
  both were ways round an earlier version. After changing the filter run `make check` in
  `regress/` (`filter.in` holds the cases) and a differential test: mutated attack sequences
  through `regress/vtfilter` into `vtrun`, then ENQ and key presses.
- The emulator must stay memory-safe whatever state the firmware gets into. A harness that
  scrambles RAM, registers and CPU state and then runs and renders under ASan and UBSan
  completed 3000 rounds with no errors. Keep new code that indexes by firmware-controlled
  values masked or bounds-checked, and rerun that kind of test after touching the renderer.

## Working agreements

- Commit only when asked, in small commits that each build. Nothing is pushed without a
  request.
- Say what was and was not tested. Several bugs here survived because a check was run on one
  machine or one mode and reported as general.

## Open items

- `-m`: three and four sessions, and a terminal leaving the protocol mid-run, are untested.
- Fast output follows session 1's rate limit only.
- The filter knows only the VT modes; RIS, local echo and reports are sent on (see the manual).
- Comparison against other terminal emulators was dropped from the plan for now.
