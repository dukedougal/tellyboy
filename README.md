# tellyboy

Composite video, and audio, from one digital pin of a cheap microcontroller. No DAC, no added
components: every level on the wire is a density of ones in a bitstream.

This repository is published progressively from a private working tree. What is here now:

| | |
|---|---|
| `targets/ch559/` | the WCH CH559 (8051) target and its programs; `targets/ch559/BUILD.md` says how to build and flash |
| `shared/` | the parts of the portable contract and the shared timing code the CH559 target uses |
| `webflash/` | the browser flasher, served at the site below |

**Build it yourself:** install SDCC, a C compiler, `make` and Python 3, then

```sh
git clone https://github.com/dukedougal/tellyboy.git
cd tellyboy/targets/ch559
make APP=demo                  # -> build/demo/main.bin
```

`targets/ch559/BUILD.md` covers the toolchain for macOS and Linux, building every program, and
flashing, from the browser or the command line.

**Flash a board from the browser:** https://dukedougal.github.io/tellyboy/ (Chrome or Edge;
WebUSB is not available in Firefox or Safari).

Licence: MIT (`LICENSE`).
