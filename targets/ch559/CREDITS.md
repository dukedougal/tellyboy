# Credits and provenance

Everything in this directory is carried across from the project's earlier CH559 code or written for it; the sources of each file
are listed in `doc/VERIFICATION.md`. Two files are not this project's own work:

- `core/CH559.h` is WCH's register header for the CH559, the vendor's machine-readable form of its
  datasheet, carried verbatim from the vendor's header.
- `core/font_cp437_rp.h`, the CP437 8x8 font in row-plane layout. Its provenance, quoted from
  `shared/README-FONTS-PROVENANCE.md`:

  > `core/font_cp437_rp.h` is a **different artefact** — a
  > row-plane relayout for the 8051's `movc` addressing, with no int10h note. Whether the glyph data
  > underneath shares this origin has not been established; if it does, the same attribution applies and
  > belongs there too.

## The films on the web flasher's page

Film 3, `CompuServe RLE format images` (`STREAM3.BIN` on the web flasher's page), is 362
black-and-white pictures in CompuServe's RLE format, drawn by 1980s CompuServe and bulletin-board users
whose names are mostly unknown. No licence is stated for any of them, and a page of the film's opening
credits says so: copyright stays with the artists and with the owners of what the pictures show, they are
shown for their historical interest, and an owner may ask for one to be removed. Pin-ups and nudity
found in the collections were left out. The opening credits also name
where they were found:

- Michael B. Brutman's collection and write-up, https://www.brutman.com/RLE/RLE_Graphics.html: his 1987
  BBS set, the assorted set mirrored from 8bitfiles.net's TRS-80 Model 4 archive, and the set from the
  Walnut Creek CP/M CD-ROM by way of https://techtinkering.com/articles/walnut-creek-cd-rle-images/;
- Discmaster (https://discmaster.textfiles.com), the search of textfiles.com's and the Internet
  Archive's collections of CD-ROMs, floppies and FTP archives; the film's credits list each disc and
  archive a picture came from;
- the format as set down in "Standard for RLE Files", Chris Hopkins, 1 October 1986, for CompuServe.

The film's text uses the CP437 8x8 font from VileR's Ultimate Oldschool PC Font Pack
(https://int10h.org/oldschool-pc-fonts/, CC BY-SA 4.0; `shared/README-FONTS-PROVENANCE.md`). Its music
was made for it on the author's own synthesizer models (synthD, synth7, synth80 and synth6581).
