# tellyboy

Composite video, and audio, from one digital pin of a cheap microcontroller. No DAC, no added
components: every level on the wire is a density of ones in a bitstream.

This repository is published progressively from a private working tree. What is here now:

| | |
|---|---|
| `targets/ch559/` | the WCH CH559 (8051) target and its programs; `targets/ch559/BUILD.md` says how to build and flash |
| `shared/` | the parts of the portable contract and the shared timing code the CH559 target uses |
| `webflash/` | the browser flasher, served at the site below |

**Flash a board from the browser:** https://crowdwave.github.io/tellyboy-public/ (Chrome or Edge;
WebUSB is not available in Firefox or Safari).

Licence: MIT (`LICENSE`).
