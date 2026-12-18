# xvt525: A real terminal emulator

<img src=".img/demo.png"><img src=".img/setup.png"><img src=".img/tig.png">

This is a real emulator of a VT525. That is, it emulates the CPU and other
components, using the real ROM from the actual device.

It exists because I find the VT525 very interesting. It was the end of the line
for DEC terminals and shows how far they had come, but for 1994, when Windows
was taking over the world it also shows how far behind they were. The inclusion
of the few local tools like the Clock and Calculator shows DEC was trying, but
it could hardly compete with a full desktop on your desk.

One of the most interesting features of the VT525 in particular is it supported
color and unlike previous DEC color terminals it supported the ANSI SGR
sequence, not a DEC specific one.

There unfortunately was never a full graphics terminal in the VT5xx range,
likely because DEC saw that getting replaced by PCs.

Because this terminal supports the basic colors in the same way modern
terminals do, software that uses color can just work on this terminal, which
makes for a quite usable device.

But a modern terminal needs a few more features:
- Text selection
- Unicode support
- Multiple "tabs"

It might surprise you, but those work! Without patching the ROM too. How?

- Text selection is done by looking at the characters rendered by the machine
  and copying it out of memory.
- Unicode support takes advantage of the fact there is a custom font support
  and renders the fonts into Sixel and sends them over to the machine.
- Multiple "tabs" (sessions) are supported by emulating the DEC SSU protocol,
  which allowed multiplexing back in the 90s.

## Security

VT525 contains a very powerful set of terminal escape sequences. If someone can
write raw terminal data to you, then they can do things like redefine the enter
key to send something else.

This tool is aiming to let you use a historically accurate terminal, with some
niceties added for modern usage. The historical security needs were likely
different. Therefore by default some of these sequences are filtered. You can
provide the `-S` option to turn this off, which is needed to use
[vtaltkeys](tools/vtaltkeys).

Otherwise this code takes reasonable modern precautions and will use `pledge`
on OpenBSD.

## Installing

```
cd frontends/x11
make
doas make install
```

## Running

See `man xvt525`.

## Tips

### Titles

Unlike a modern terminal's OSC 0/1 to set titles DEC used a different escape:

```
printf '\e]21;%s\e\\' "Title here"
```

This is shown in the framed mode and extracted to set the X11 title, even if
the frame isn't shown.

### Clock

The status bar supports a clock. You can set it with DECLTOD, for example:

```
if [[ $TERM = vt52? ]]; then
  printf '\e[%s,p' $(date '+%H;%M')
fi
```

(Exercise for the reader to send that at the right time.)

## Help?

If anyone has a more recent ROM than V2.1 I would be very interested. There is
a workaround in [e511355a5](https://github.com/dgl/xvt525/commit/e511355a5) for
a bug with TD/SMP credits, I'd be interested to know if DEC/Boundless actually
fixed that historically.

## Credits and authorship

This readme was entirely handwritten. I do not believe in subjecting people to
LLM prose, however LLM code is at the stage where it enables things which
wouldn't otherwise be possible. I would never have had the time to invest in
writing this terminal emulator.

Therefore Claude was used to reverse engineer and implement this, with my
guidance. Many people have written about DEC terminals and the components
inside them and I suspect that work has been used as input. This definitely
took inspiration from mmastrac/blaze, particularly the document about the SSU
protocol: https://github.com/mmastrac/blaze/blob/main/architecture/SSU.md
