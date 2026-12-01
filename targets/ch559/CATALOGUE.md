# CH559 programs

What each program in `apps/` (and the shared `hello`) shows on the television. The web flasher's page
is built from this file: `#` headings are the groups, each `##` heading is a program's name as `make
APP=<name>` takes it, the line after it is its title, and the paragraph after that is its description.
A picture of the program on a television goes in `screenshots/<name>.jpg` (or `.png`, `.webp`).

# Demos

## demo
Scene reel with speech
Checkerboards in three sizes, a page of text in normal and inverted video, and all 256 characters of the
font, a new scene every few seconds, while a recorded voice plays on the audio pin. NTSC.

## maze8bit
First-person maze
A maze is generated at start and walked through in first person, with a creature wandering it and a chest
to find. 320 x 200 in shades of grey.

## maze8bitcolor
First-person maze, in colour
The same maze in colour, from the same single pin: the colour is in the bitstream itself, locked to the
television's colour burst.

## cubeshaded
Shaded cube
A solid cube turning in four shades, with the faces turned away from you never drawn. Built a scanline at a
time, with no picture held in memory.

## torusmesh
Cube and torus
A shaded cube, then a shaded torus, ten seconds each, over and over.

## cube
Wireframe cube
A three-dimensional wireframe cube, held still, drawn a scanline at a time with no picture in memory.

## plasma
Plasma
Three overlapping sine waves, dithered into the four shades one pin can hold, moving across a 320 x 200
picture. Alternates between NTSC and PAL.

## alien
Living surface
A one-dimensional cellular automaton drawn as its own history: each line of the picture is one generation,
so the screen shows the patterns it grows as they travel down it.

## lattice
Crystal lattice
An interference pattern of nested triangles in diagonal bands, every pixel worked out from where it is and
when, sweeping slowly across the screen.

## hello
Hello, portable
The portable reference program: three lines of text written through the tellyboy contract alone. The same
source builds for other microcontrollers.

# Tests and measurements

## textstress
Text stress test
Four pages in turn: a still page and a page rewritten as fast as possible, each in NTSC and PAL. A still
page must not move or shimmer; a changing one must stay readable.

## audiotest
Audio test
Silence, five pitches an octave apart and five volume steps, each named on screen as it plays, with a count
of late audio refills that should stay at zero. Connect P1.5 to the television's audio input.

## grayscaletest
Grey levels
Vertical bars of every grey the pin can make, solid and dithered, at two clock speeds in NTSC and then PAL.

## clocktest
Clock test
Steps through every clock setting in both standards, holding each so the picture can be judged, and builds a
scoreboard on screen. Hold PROG to stay on a setting.

## box320
Picture position
A 320 x 200 box outline, centred, at each clock setting in both standards, to compare where the picture
lands. Hold PROG to stay on a setting.

## border
Overscan ruler
A one-pixel frame around the picture and nothing else: a missing side means the television is cutting it
off, a thick side means the geometry is wrong.

## cyclebench
Cycle benchmark
Measures what individual operations cost on this processor, in system clocks, and shows the results on
the television.
