# ⚠ A LENGTH OF ZERO IS NOT HARMLESS — `DJNZ` READS IT AS 256

**Applies to:** every hand-written 8051 loop in this tree that is handed a *length* rather than an
end pointer. It has bitten three separate times in one app, always the same way, always with a
different symptom.

---

## The symptoms

There is no single one, which is why it kept being mistaken for three unrelated faults:

- **A black screen with sync intact**, immediately or after the first unlucky frame.
- **A picture that runs for seconds or minutes and then locks up**, frozen on screen with sync
  still good — the interrupts alive, the main loop stuck or its state destroyed.
- **Heavy tearing** in an otherwise correct, animating picture.
- **Failures whose time-to-appear scales with frame rate** — minutes at a slow pace, seconds when
  the same code is run flat out. The bug is not rate-dependent; only how soon you reach the input
  that triggers it.
- **A fault that moves when unrelated things change**, because what the over-run lands on depends
  on what the linker placed after the array.

## Why it happens

`DJNZ Rn,rel` decrements **then** tests. Loaded with 0 it decrements to 255 and keeps going: the
loop runs **256 times**, not none. So a run whose computed length is zero does not write nothing —
it writes 256 elements, starting wherever the destination pointer happens to be.

The C that such a loop replaces is not written as a length, and that is the trap. This:

```c
for (col = first; col < last; col++) ...
```

is self-limiting: it writes nothing when `last <= first`, and stops at `last` regardless. The
assembly that replaces it is handed `count = last - first`, an 8-bit subtraction with no
self-limit. Zero becomes 256; an inverted run becomes ~250. **The bound left the code when the
loop was translated, and nothing announces that it has gone.**

**It is also usually a divide.** A width of zero is frequently the divisor of whatever step or
scale the same routine computes, so the same input produces a division by zero in the setup and a
256-iteration over-run in the loop. Fixing only the division leaves the loop.

## Where it landed in this app, three times

| Loop | Length from | What the over-run reached |
|---|---|---|
| Buffer fill (picture) | `last - first` of an event run | The line buffer's blanking tail — ~23 bytes of slack, so it showed as tearing |
| Shadow fill (row image) | the same run | An array sized to exactly one row, with the sprite blitter's own destination pointer in the next bytes — instantly fatal, black picture |
| Edge walk (column description) | `quad.last - quad.first` of a panel seen edge-on | 256 × 3 bytes through a 480-byte `col_desc` — ~300 bytes over the walker's own state, so it froze minutes later |

Note the third: the *same* defect, in a routine written months apart from the other two, reached by
an input (a panel exactly edge-on) that only comes up at particular view angles. It was present at
every frame rate and was found only because running the demo flat out reached that angle twelve
times sooner.

## The rule

**Refuse zero before the loop can see it, and refuse it at the point the length is computed.**

```c
build_width = (uint8_t)(q->last - q->first);
if (build_width == 0u) continue;      /* before BOTH the divide and the DJNZ */
```

Three things about where the check goes:

- **Not "it can't happen".** Every one of these was in code where zero was believed impossible.
  A degenerate case — an edge-on panel, an empty run, a glyph row with no pixels — is normal input,
  not corruption.
- **The zero test is not a range test, and they do not live in the same place.** A range test
  ("does this run end inside the picture?") protects the *destination* and can be hoisted to
  wherever the data is produced. The zero test protects the *loop counter* and must sit immediately
  before the loop, in the same routine, because it is a property of the instruction, not the data.
- **Do not size a destination to exactly its nominal extent and trust the loop.** Whatever the
  linker puts after it is in the blast radius, and the severity of every one of these was decided
  by what happened to be there.

## Checking for it

The loops are easy to find mechanically — search the generated assembly for `djnz` and, for each,
find where its register is loaded and whether anything upstream can make that value zero:

```
grep -n "djnz" build/<app>/main.asm
```

Any length derived from a subtraction of two positions is a candidate. So is any count passed from
C into an assembly routine through a variable, since the compiler has no idea the routine will use
it as a loop counter.

---

*ch559 — solved problem, filed under "Hand-written loops". Index: [SOLVED-PROBLEMS/README.md](README.md).*
