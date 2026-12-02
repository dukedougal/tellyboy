# CH559 programs

What each program in `apps/` (and the shared `hello`) shows on the television. The web flasher's page
is built from this file: `#` headings are the groups, each `##` heading is a program's name as `make
APP=<name>` takes it, the line after it is its title, and the paragraph after that is its description.
A line holding only a link, `[words](address)`, becomes a link under the description (an address
with no `://` is a file of the published site). A picture of the program on a television goes in
`screenshots/<name>.jpg` (or `.png`, `.webp`).

# Demos

## demo
Scene reel with speech
Checkerboards in three sizes, a page of text in normal and inverted video, and all 256 characters of the
font, a new scene every few seconds, while a recorded voice plays on the audio pin. NTSC.

## maze8bit
First-person maze
A maze is generated at start and walked through in first person, with a creature wandering it and a chest
to find. 320 x 200 in shades of grey.

## cubeshaded
Shaded cube
A solid cube turning in four shades, with the faces turned away from you never drawn. Built a scanline at a
time, with no picture held in memory.

## torusmesh
Wireframe torus
A torus drawn as a mesh of wires, turning, with the wires on its far side left out. Alternates between
NTSC and PAL, and names the one on the screen in the top left corner.

## cube
Wireframe cube
A three-dimensional wireframe cube, turning, drawn a scanline at a time with no picture in memory.

## plasma
Plasma
Three overlapping sine waves, dithered into the four shades one pin can hold, moving across a 320 x 200
picture. Alternates between NTSC and PAL.

## videofromusbstick
Films from a USB stick
The movie player: 256 x 192 video with sound, every field of the picture, read from a USB memory stick in
the board's USB2 socket. Two films are ready to download below. To use them, format a stick as FAT32
with one partition in an MBR table (macOS: diskutil eraseDisk FAT32 TELLYBOY MBRFormat /dev/diskN, which
erases it; Windows: format as FAT32, 32 GB or smaller), copy the files to its top folder keeping the names
STREAM1.BIN and STREAM2.BIN, eject it, put it in USB2 and reset the board. It plays STREAM1.BIN to
STREAM9.BIN in turn, and the screen says what it is doing when it is not playing. To make your own film
from any video file, with ffmpeg and a C compiler installed, get the source (link below) and run
SEND=0 START=00:00:00 END=00:05:00 tools/stream_movie.sh yourfilm.mp4 in targets/ch559, then copy
tmp/videofromusb/STREAM.BIN to the stick as STREAM1.BIN. A minute of film is 22 MB.
[Film 1: The 7th Voyage of Sinbad, the 1958 trailer (77 MB, 3 minutes)](media/ch559/STREAM1.BIN)
[Film 2: Frequency Modulation, Part I, US Army film, the first 4 minutes (92 MB)](media/ch559/STREAM2.BIN)
[The source, with tools/stream_movie.sh](https://github.com/dukedougal/tellyboy)

## videofromusbserver
Films streamed from a computer
The same player, fed over the board's own USB cable instead of from a stick: python3 tools/stream_send.py
FILE.BIN sends a film and prints the board's count of anything that went wrong, and tools/stream_movie.sh
yourfilm.mp4 makes one from any video file and sends it. One stream after another with no reset, and the
screen says what the board is waiting for.
[The source, with the tools](https://github.com/dukedougal/tellyboy)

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
of late audio refills that should stay at zero. Connect P4.4 (the header pin labelled P44) to the television's audio input.

## usbsticktest
USB memory stick test
Reads a USB memory stick in the board's USB2 socket while the picture runs: 48 MB at a time, every
packet landed by DMA, every sector of a known test file checked byte by byte. When done it reports the
read rate and any errors to the computer over the board's own USB cable. Needs a FAT32 stick prepared
with tools/stick_testfile.py.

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
Cycle benchmark (broken)
BROKEN as of 2026-12-02: the picture is faulty on a television. Measures what individual operations
cost on this processor, in system clocks, and is meant to show the results on the television.
