# maze8bit — design

A first-person maze for the CH559, designed from the top for this part and this display, from what
the 8-bit machines actually did. It inherits one thing from the tree: `tv_scanout.c`, the video
display mechanism. Everything about the picture is new.

## 1. The model: a lattice-locked view

The viewer stands at the centre of a grid cell facing one of four directions and never leaves that
lattice. Moving is a step to the next cell; turning is a quarter turn. Both are a change of state and
a redraw. This is 3D Monster Maze, Dungeon Master, Bard's Tale, Eye of the Beholder, Wizardry — none
of which raycast, and all of which are crisp for the same reason: **there are only finitely many
pictures.** Every wall that can ever be seen lands in one of a fixed set of screen *slots*, and a
slot's outline never changes. Only whether it is drawn does.

So the outline of every slot on every row is computed once, on the host, in floating point
(`gen_geometry.py`) and shipped as ROM tables (`maze8bit_geometry.h`). The device does **no
projection arithmetic**: rendering is "for each slot, look at the map; if it is a wall, it is drawn".

### The camera
Cells are unit squares, the eye is at half the wall height, so the picture is symmetric about its
centre row. Two focal lengths, deliberately different:
- `F_X = 160 px`: the near face of the cell directly ahead (z = ½, x = ±½) lands exactly on the
  screen edges. The wall ahead fills the width; the viewer's own cell's side walls project exactly
  *onto* the edges and so have no visible panel — depth 0 draws nothing.
- `F_Y = 90 px`: that same wall fills 90 % of the height. A floor and ceiling strip is visible even
  face-on to a wall, so the picture **always has a horizon and can never be a featureless field** —
  which was the raycaster's worst failure and is designed out here rather than patched.

Depth 1..6 and lateral offset −2..+2. Depth 6 still projects to 14 columns × 16 lines. Beyond it,
the void.

### The panels (46 of them)
- **Facing** `F(d,k)`: the near face of cell (d,k), a rectangle. Drawn iff that cell is a wall.
- **Side** `S(d,k)`, k ≥ 1: the inner face of cell (d,k), the plane x = k−½ between depths d−½ and
  d+½, a trapezoid. Drawn iff cell (d,k) is a wall and cell (d,k−1) is open. Mirrored for k ≤ −1.

Priority is near-to-far, and at equal depth **facing beats side**: `F(d,·)` lies in the plane
z = d−½ and `S(d,·)` recedes from that plane, so a wall directly ahead hides the side faces beside it
completely. Occlusion needs nothing else — painter's order over opaque panels, exactly as Dungeon
Master's draw list is ordered.

### Shades
Thirteen greys. A facing wall is two shades darker per cell of depth (12, 10, 8, 6, 4, 2); a side
face is one darker than its facing wall — the same "half the brightness per layer" rule the dungeon
tile sets state, and the only depth cue a flat-shaded picture has. Floor and ceiling bands darken
with depth on the same schedule; the ceiling a touch darker than the floor.

## 2. Built for the row-at-a-time display

There is no framebuffer and there cannot be one (32 KB for 320×200×4bpp; the part has 6 KB). The
scanout produces one line at a time into a buffer that already holds the previous line, so a row
costs only the bytes that *change*. Two things about a lattice-locked view make this fit unusually
well:

1. **The picture is static between moves.** So its description is built once per move, in the main
   loop, with no time pressure — and the producer interrupt does almost nothing per line.
2. **Each row is a few spans.** The composited picture on any row is the panels covering it, in
   priority order, over a background band. Consecutive rows differ at a handful of columns: the
   diagonal edges of side walls move by a column or two per row, and a facing wall's top and bottom
   are single full-width rows.

### The description: a per-row event list, double-banked
On a move, the main loop:
1. evaluates each of the 46 panels' visibility from the map (46 cell tests);
2. composites the picture **one row at a time** into a 160-byte row image, near-to-far, using the
   ROM span tables — a facing panel is one span per row, a side panel one span per row from its
   table — so each panel's span is written only where nothing nearer has written yet;
3. diffs that row against the previous row and emits **span events** (first column, last column,
   shade) into that row's bucket. A side-wall edge is one or two 1-column events per row; a facing
   wall's top is one wide event.

The producer interrupt's row hook then applies the row's events to the buffer — the same mechanism
`apps/maze` proved (its `patch_row`), but with an order of magnitude fewer events because the
picture is panels, not 160 independent columns. The description is double-banked and swapped only in
`tv_field_ended`, so a field is always drawn from one consistent description.

Budget, from the geometry: a full corridor view is ~330 one-column diagonal events + ~30 wide
events ≈ 360 events × 3 bytes ≈ 1.1 KB per bank, plus a 2-byte-per-row bucket index. ~1.5 KB per
bank, 3 KB double-banked, 1 KB of line templates, leaving ~2 KB for everything else.

The row hook must not multiply or divide (SDCC's helpers are not reentrant) and must not use locals
(SDCC overlays them across the interrupt). It is the one hot path and the first candidate for
assembly, once `cyclebench` has said what MOVX and MOVC actually cost on this core.

## 3. The maze
16×16 cells, two wall bits per cell (north, west) — the outer boundary is implicit. 64 bytes.
Generated by **hunt-and-kill** (no stack, no lists, ~100 bytes of state, 11 % dead ends, long
corridors — the character that reads well in first person) followed by a **braiding pass** that
opens a fraction of dead ends into loops, which defeats wall-following and removes the long
walk-back. Both from the research; both trivial on this part.

## 4. Movement
A step forward or a quarter turn, each a state change and a redraw, as in every classic. The view
does not animate through a turn — the research is unambiguous that a turn reveals surfaces that were
outside the frustum and for which no intermediate picture exists, and that the instantaneous cut is
what made those games readable. A **compass** in the picture orients the viewer instead, as Monster
Maze and Wayout did. Smooth *walking* is possible later by baking the slot tables at intermediate
positions along a step (more ROM, same engine); it is not in the first build.

The first build walks itself (the map's least-visited-neighbour rule, one step per second or so);
keyboard control would need a USB host stack, which this port does not have.

## 5. Creatures and objects
Sprites live in slots too: a creature in cell (d,k) is drawn inside `F(d,k)`'s rectangle, one
artwork per depth, its feet on that depth's floor line. Because the picture is static and sprites
animate, they are not baked into the event list: the row hook composites them over the static row
as an overlay, keying transparent nibbles against a *shadow* of the static row it maintains
alongside the buffer. Details await the sprite research now in progress.

## 6. What the 8051 gets — from WCH's own cycle table

WCH's "CH55X 汇编指令说明" (CH551/2/4/8/9; the CH559 datasheet itself has no cycle table) gives
per-instruction costs in periods of the **system clock**:

| | clocks |
|---|---|
| `MUL AB`, `DIV AB` (CH558/559) | 1 each |
| `MOVX`, any form; `INC DPTR`; register ops | 1 |
| `MOV DPTR,#` 3 · `MOV A,#` 2 · `MOV A,direct` 2 | |
| `MOVC A,@A+DPTR` | 5/6/7 (+1 at an odd address, +1 if the next instruction is odd) |
| `DJNZ Rn` taken 4/5/6 · `LCALL` 5/6 · `RET` 4/5 · `JB` taken 5/6/7 | |
| `DB 0xA5` = `MOVX @DPTR1,A` then `INC DPTR1` | 1 |

What follows from it:
- **Hardware multiply and divide are cheaper than any lookup.** A code-table read costs 10–12
  clocks (`MOV DPTR` + `MOV A` + `MOVC`); `MUL AB` costs one. Tables are for functions that are not
  a multiply. This is the opposite of 6502/Z80 folklore and of the raycaster's reciprocal tables.
- **A hot table belongs in XRAM.** `MOVX` is one clock; `MOVC` is five to seven. `tv_shade_byte`
  is already there. Anything the row hook reads per event goes there too.
- **The `0xA5` fill.** With DPTR1 pointing into a line buffer, a run of `0xA5` bytes with A held
  writes one byte per clock. A full-width wall row (160 bytes) is ~170 clocks — the one case the C
  row hook could not meet is trivial in assembly. Two independent pointers (DPTR0 source, DPTR1
  destination) also make a copy two clocks per byte.
- **Odd addresses cost.** `MOVC`, `JMP @A+DPTR` and taken branches pay +1 per odd address
  involved; hot code and branch targets get `.even`.
- **The unit question.** The port's budgets assume "4 clocks per machine cycle" (912 per line).
  The vendor's table is in Fsys clocks. `apps/cyclebench` now counts at Fsys to settle which; if
  the table is right, every budget in the tree is 4× pessimistic.
- Cold path (per move): `MUL AB`/`DIV AB` and SDCC's 16-bit helpers freely — a move is rare.
- Bit-addressable RAM for flags; the 46-bit panel mask as bytes (bits are immediate-only).

## 6a. What is assembly, and what it measured

Every function that runs per scanline in the producer interrupt is assembly, with the CH559's
second data pointer walking the destination through the one-clock `0xA5` write. Instruction
counts per call from the generated code (`build/maze8bit/main.asm`), and the per-line total against
a PAL line of 3,686 clocks at 57.6 MHz:

| function | before (C) | now |
|---|---|---|
| `tv_picture_row` event loop | 67 per event + 7 per byte | 20 per event + 1 per byte (×4 unrolled) |
| `tv_picture_prime` | 114 per column | ~6 per column |
| sprite overlay (`overlay_fetch_and_blit`) | 411 per call, 49 per pixel | 122 per call, 7 per pixel |
| shade lookup | XRAM `tv_shade_byte[shade][parity]` per pixel | one `MOV A,@R0` from a 26-byte idata table |
| an ordinary line | — | ~960 clocks (26 %) |
| a line crossed by a sprite | ~6,100 (over) | ~2,600 (70 %) |

In the main loop, once per frame: the edge walk (`edge_walk`, accumulators in R2–R5, shade in B)
and the counting-sort placement (`event_put_asm`) are assembly; the whole frame build went from
4.7 M instructions (the row-image scan/diff/copy) to ~0.5 M, about 0.5 field.

Things learned the hard way, all now in comments at the site:
- SDCC emits an interrupt vector only if the handler's prototype is visible in `main()`'s file.
- A leaf function's parameters are overlaid with other leaves'; nothing called from the interrupt
  may have parameters.
- `row * 2` as an 8-bit add loses the ninth bit for rows ≥ 128 — it corrupted the event index
  and the picture died after a few seconds.
- Direct internal RAM is 128 bytes and full: only per-pixel/per-event operands live there; loop
  state goes in registers, setup values in idata loaded through R0.
- The two `tv_picture_row` calls of a line must both use the BUFFER's parity, not the row's.

## 7. Milestones, each proven on the television
1. Foundation: thirteen grey bars, no per-line work. *(built)*
2. Static picture from the ROM tables. *(built; host replay of the event lists bit-exact)*
3. Map + walker + compass. *(built; walker simulated 3000 actions, never enters a wall)*
4. Floor/ceiling bands and the void. *(in 2: the background band per row)*
5. Sprites: a creature (two walk frames) and a chest, depths 2–5, straight-ahead column only,
   run-per-row art from `gen_sprites.py`, overlaid in the hook against a shadow row.
   *(built; hook replay pixel-exact with two sprites)*
6. Maze generation on the device: hunt-and-kill on an 8×8 cell grid at odd block coordinates,
   then a braid of one dead end in three. *(built)*
7. Assembly for the row hook with the `0xA5` fill, sized by `cyclebench`. *(waiting on the bench)*
8. Keyboard control. *(blocked: the port has no USB host stack)*

None of 2–6 has yet been seen on the television: the board has been off the bus.
