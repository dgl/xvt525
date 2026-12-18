# How xvt525 draws the screen, and where it may be wrong

`xvt525` runs the VT525's own firmware, so what is on the screen (which character where,
in what rendition, how the page scrolls) is the firmware's doing and is as right as the
model of the hardware under it. Turning that into dots is the emulator's own work, and it
is built on a reading of the display hardware that is partly inference and in places
guesswork: nothing was measured on a real VT525. This says how the picture is made and,
for each part, how far it can be trusted.

The evidence for the hardware is in the research repository:
[asic-registers.md](https://github.com/dgl/vt525-research/blob/main/re/notes/asic-registers.md)
(the gate array),
[firmware.md](https://github.com/dgl/vt525-research/blob/main/re/notes/firmware.md)
(what the firmware does with it, and the comparison with a real VT520). When something
here turns out wrong, correct the note there as well.

## From firmware to pixels

1. **The firmware writes registers and memory.** `io_write()` in `core/vt525.c` takes the
   writes to the gate array's registers; RAM writes go to `vt->ram`.
2. **The core keeps what the display hardware would hold:**
   - `vt->cells`, 256 rows of 256 cells. The firmware cannot read or write display memory
     directly; it gives the gate array commands (`cell_command()`): write a character to
     a run of cells (9Ch), erase (9Eh), write a character of a soft font (BCh), copy cells
     (9Dh). A cell keeps the character, the attribute byte (whose low two bits choose one of
     three fonts), and the rendition, size and colour registers as they were when it was
     written.
   - the registers that shape the picture: mode (7FB8), frame colour (7FB9), line table
     select (7FB1), smooth scroll (7FCA-7FCC);
   - the RAM the hardware reads while drawing: the line table and the fonts;
   - the palette (`dac_write()`).
3. **`vt525_screen()` lays out the lines.** It reads the line table from RAM (CPU 7E00 or
   7E80 by bit 1 of 7FB1): for each line of the screen, the row of cells shown there and an
   attribute byte. Every row has the height the mode register gives (16, 10 or 8 scanlines)
   except the two ends of a region that is being smooth scrolled. It stops at the entry
   marked as the last, or at 480 scanlines.
4. **`vt525_render()` makes 802 by 480 pixels** of RGB. For each line, each scanline, each
   cell: two palette indexes from the cell's colours and rendition, ten (or six) dots of
   the character's shape read from font RAM, and the frame.
5. **The frontend shows it.** `frontends/x11/x11.c` scales the picture to the window and
   redraws when `vt525_generation()` says something that shows has changed. `regress/vtrun
   -p` writes the same picture as a PPM, which is what the tests and the comparisons with
   photographs use.

Nothing is cached between 2 and 4: fonts and line table are read from the terminal's RAM
at every redraw, as the hardware reads them every frame. That is why a soft font loaded
over characters on the screen changes them at once, as on the terminal.

### A cell's colours

In `vt525_render()`, in this order:

1. foreground = the high nibble of the cell's colour byte, background = the low: palette
   entries 00-0F;
2. dim: both become entries 10-1F;
3. reversed, if the cell's reverse bit differs from the mode register's "whole screen
   reversed" bit: the two change places;
4. blink, in the second half of each two seconds: the foreground (after 3) is taken from
   10-1F;
5. invisible: the foreground becomes the background.

Bold is nothing here: the firmware writes bold text in colours 8-15.

### A cell's shape

The scanline of the shape is the scanline of the row, or half of it (plus half a row for
the bottom half) for a double-height character. The ten dots come from font RAM at linear
10000h, or from the page and block the cell names for a soft font. An underlined cell has
all its dots set on the last scanline but one of the shape. A double-width character is
two cells, each showing half the shape with every dot doubled. In 132 columns a cell is six
dots.

### The frame

A line whose attribute has bit 3 gets a dot in the frame colour (the palette entry 7FB9
names) left and right of its 800 dots; bits 4 and 5 give a full scanline in that colour at
the bottom and the top of the row. With Framed windows off the firmware sets the colour
to entry 0, which is how the frame goes away.

### Time

- Blink: the core counts frames, 72 to each state (a second), from power on.
- The cursor is the firmware's: it rewrites the cell under it, with its own timing.
- Smooth scroll is the firmware's too, a register write at each vertical interrupt.
- The frontend does not show 72.9 frames a second. It draws when the picture changes, and
  when a program writes faster than the line's speed allows it lets the terminal run ahead
  of real time, so states in between may never be shown.

### What the frontend adds

- Scaling. The window keeps the picture's proportions, 802 to 480; at a size that is not a
  whole multiple the dots are averaged by area.
- The selection, shown by inverting the dots of the cells selected.
- Unicode. Characters the terminal has no set for are loaded into its soft font and shown
  through it (`soft.c`), so their shapes are drawn by the frontend, not by DEC.

## How sure each part is

"VT520" means compared with photographs of the owner's VT520 (mono, same firmware
version); "inferred" that the firmware works and the screen looks right when built so;
"guess" that it only fits.

| Part | As drawn | Standing |
|---|---|---|
| Which character is in which cell, its font, the character sets | from the cell commands | VT520: glyph for glyph in the three sets photographed |
| The shapes | the firmware's own, from its RAM | exact; the firmware unpacks them from ROM |
| 80 and 132 columns; 24, 36, 48 lines | mode register | VT520 |
| Double width, double height | size bits of the cell | VT520 |
| Reverse, and the whole screen reversed | as above | VT520 (bold on a reversed screen is a lighter block there too) |
| Invisible | nothing of the character shows | VT520 for plain text. That its underline is hidden as well is a guess |
| Underline in rows of 16 scanlines | scanline 14 | VT520, by eye: a clear gap under the letters. Not measured to the scanline |
| Underline of a double-height character | once, two scanlines thick, in the bottom half | VT520 |
| Underline in rows of 10 and 8 scanlines | the last scanline but one (8, 6), which is the scanline the letters stand on | guess. On the VT520 the line is close under the letters; the photograph cannot tell this from the scanline below |
| Dim | palette entries 10-1F for foreground and background | VT520 dims the same items. The background part is inferred, and it shows: the firmware's dim black is a dark grey (0C of 3F), so a dim cell has a faintly grey background here |
| Blink | foreground from entries 10-1F, a second in two | VT520: a second each way, "greys slightly". Which entries, and whether the background changes, is a guess. The phase is the core's own, not the register bit the firmware toggles each second (7FB1 bit 3), which may be what the hardware uses |
| Colours | six-bit palette values spread to eight bits, linearly | the values are the firmware's. No monitor is modelled: no gamma, no phosphor, no convergence |
| Frame: where its lines are | first and last scanline of the row; dots 0 and 801 | inferred from one VT520 photograph of four sessions; the scanlines were not measured |
| Frame on a reversed screen | the firmware makes its colour entry 0; the side dots of rows without a frame stay black | the second half is a guess |
| Frames off | same layout, two blank rows at the top | the VT520's text moves up a little and may be slightly larger. Not understood: no register differs except the frame colour |
| Smooth scroll | lines of the region drawn from an offset, the last coming in at the bottom | inferred from the register writes. Never compared with a terminal. Bits 5-6 of 7FCA ignored |
| Cursor | the firmware's cell | VT520, block and underline; rates from video |
| Two sessions on the screen at once | drawn as one window | not done: the second set of mode and frame colour registers (7FBC-7FBE) and line attribute bit 7 are ignored. Untested; expect it wrong if the two windows differ in width or frame |
| CRT saver | the firmware loads a black palette, so the window goes black | as far as it goes. The register bits it also sets (7FB1 bits 2, 5; energy saving, perhaps) are ignored |
| Frame in 132 columns | the cells take 792 dots; the right-hand line follows them at dot 793 and the last eight dots are black | guess |
| Proportions | square dots: 802 by 480 is 1.67 to 1 | dots on a real screen are taller than wide: about 1.4 times on the owner's VT520 (one photograph, rough), 1.25 if a picture fills a 4 to 3 monitor. So characters here are squatter than on a terminal. Not an error in the dots, but the first thing that looks different |
| Outside the 802 by 480 | nothing | a monitor shows a border; its colour is not known |

## Registers and bits the firmware writes that are not drawn from

Found by counting, for every register, the values the firmware writes while it runs
through the display tests (see "How these were found" in asic-registers.md). Any of these
could be something a real screen shows and this one does not.

| Register | Bits | What is known |
|---|---|---|
| 7FB1 | 3 | changes once a second: the blink phase, perhaps |
| 7FB1 | 2, 5 | set by the CRT saver |
| 7FB2 | all | written before cell commands: session number, second window, 132 columns, row height. The core has one display memory and ignores it |
| 7FB5 | 1-3 | the height of a row less four. Purpose unknown |
| 7FB8 | 5 | set while Set-Up is showing |
| 7FB9 | 4-7 | 31h at reset, 07h or 00h after. The core takes the whole byte as a palette entry, so the high nibble is not ignored but not understood either |
| 7FBA | 0-1 | 02h or 03h |
| 7FBC-7FBE | all | the second window's mode, frame colour and 7FBA |
| 7FC7 | all | in cell commands, the height of a row negated. The core finds a row by its number alone |
| 7FCA | 5, 6 | 6Fh and 21h at the start of a smooth scroll step |
| 7FCD | 0, 1 | 03h with soft font characters; 01h and 02h were also seen written |
| 7FD0, 7FD2 | | 00h and 88h, rewritten with the RAMDAC's command registers |
| 7FA4-7FA7 | | the RAMDAC's registers 4-7 (A6 = E0h is its command register): stored, not acted on |
| palette 20-7F | | loaded by the firmware, never chosen by the core |

Cell commands the firmware contains that the core does not act on, because they were never
seen to run: 9Fh, 1Ch, 1Eh, 8Ch, 8Eh. 8Dh is taken to be 9Dh counting down, also unseen.

## Other ways the picture can differ

- **Timing.** The gate array's commands take no time here and its "ready" line is always
  high. A real terminal may show a partly drawn screen for a frame where this shows the
  finished one, and the other way round.
- **The vertical interrupt** is raised after line 480. Where it really comes is not known;
  the firmware changes the line table and the scroll registers on it, so this is only a
  matter of which frame a change lands in.
- **Display memory** is modelled as a separate array indexed by row number and column.
  Where the hardware keeps cells is not known. Row numbers are in units of two scanlines,
  which hints that rows of different heights could overlap in the real memory; the core
  treats every number as its own row. No case where that matters has been seen (the
  firmware rewrites everything when the row height changes).
- **Memory layout.** The core gives the firmware more RAM than the board has, and the
  firmware then keeps its tables in different pages than it probably does on a real
  terminal. The display does not depend on it: the picture was the same to the dot in
  every layout tried. The addresses the frontend reads in the firmware's RAM (title, page
  size, rate limits) are for this layout and firmware V2.1 only.
- **Not exercised at all:** two windows; a ROM cartridge; "26 lines" in Set-Up; screen
  alignment and the other Set-Up displays beyond those `tools/vtshow.sh` and the tests
  walk through; a VT525 with a colour monitor, for anything to do with how colours look.

## Checking against a real terminal

`tools/vtshow.sh` shows the display features a screen at a time on whatever terminal it is
run on, and `regress/show.sh` makes the emulator's picture of each step. Photograph the
one, look at the other. The eighteen steps have been compared once with a VT520; the
results are in firmware.md, "Compared with the VT520". Good things to add to it, given the
table above: underlined text in 36 and 48 lines seen close up, dim text on a reversed
screen, blinking text filmed next to steady text, a smooth scroll filmed, and anything at
all on a VT525.
