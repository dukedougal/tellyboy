# Credits and provenance

Everything in this directory is copied from `ports/ch559` or written for it; the sources of each file
are listed in `docs/VERIFICATION.md`. Two files are not this project's own work:

- `core/CH559.h` is WCH's register header for the CH559, the vendor's machine-readable form of its
  datasheet, carried verbatim from `ports/ch559/core/CH559.h`.
- `core/font_cp437_rp.h`, the CP437 8x8 font in row-plane layout. Its provenance, quoted from
  `shared/README-FONTS-PROVENANCE.md`:

  > `ports/ch559/core/font_cp437_rp.h` is a **different artefact** — a
  > row-plane relayout for the 8051's `movc` addressing, with no int10h note. Whether the glyph data
  > underneath shares this origin has not been established; if it does, the same attribution applies and
  > belongs there too.
