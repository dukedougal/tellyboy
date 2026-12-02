# ⚠ AN INTERRUPT THAT PUSHES DPL/DPH HAS **NOT** SAVED DPTR0 — DPS BANKS THEM

**Applies to:** any CH559 code where an interrupt written in C can preempt code that uses the second
data pointer. On this port that is every app whose picture is filled through DPTR1 — the fill runs
inside the producer interrupt, and `led_isr` preempts it once per scanline.

---

## The symptoms

They look like several unrelated faults. They are one.

- **A black screen with sync intact.** The television locks, the raster is there, nothing is drawn.
- **The first frame flashes for about a millisecond after reset, then black.** The picture is built
  and displayed correctly until the first unlucky interrupt, and never recovers.
- **Heavy, continuous tearing** in a picture that is otherwise correct and animating.
- **A fill that is byte-exact in C and destroys the picture in assembly** — the same events, the
  same arithmetic, the same output where it can be compared.
- **Runs that are impossible from the data**: `last < first`, or `last` past the width of the
  picture, from an event list that provably contains neither.
- **Shade indices that are not in the shade table**, appearing as single bright bytes in the wrong
  place.
- **Severity that depends on which buffer is written**, not on the code doing the writing: the
  identical fill is merely ugly against one destination and instantly fatal against another.

The last point is the one that misleads. It invites the conclusion that the destination is at
fault, and the destination is innocent.

## What is actually happening

`DPS` is bit 0 of `XBUS_AUX`, and it selects which data pointer the SFRs at 0x82 and 0x83 —
`DPL` and `DPH` — refer to. **They are not DPTR0's registers.** They are whichever pointer DPS
currently names. Every `mov dptr,#…`, `movx @dptr`, `inc dptr` and `movc` goes through that
selection, and so does every read or write of `DPL`/`DPH` by name.

SDCC's interrupt prologue pushes `DPL` and `DPH`. It has no knowledge of DPS, and no way to acquire
any: the push happens before any code you control has run. So the prologue saves **whichever
pointer DPS named at the moment of the interrupt**, and the epilogue restores that same one.

Now consider an interrupt arriving during the few instructions where a fill has raised DPS to load
DPTR1 with its destination:

- The prologue saves **DPTR1**.
- The interrupt body runs. Whatever it does with pointers, it does to **one** of the two — and
  whichever one that is, the other is now unsaved.
- The epilogue restores **DPTR1**.

If the interrupt leaves DPS alone, its body runs through DPTR1 and returns DPTR1 pointing at the
last thing the interrupt touched — on this port an SFR such as `LED_DMA_CN` — and the interrupted
fill finishes by writing its bytes into that register. If the interrupt forces DPS to 0 for its own
body (the obvious half-fix), then its body runs through DPTR0 and **destroys DPTR0** instead, which
is never saved by anyone. A fill that walks an event list through DPTR0 then resumes reading its
events from wherever the interrupt left the pointer.

That is the whole mechanism. The fill's code is correct; its input is not. Corrupted event bytes
produce exactly the impossible runs and out-of-table shades listed above.

**Why one destination is fatal and another is not.** A run whose length comes out wrong writes past
the end of its destination. A line buffer is wider than the picture — the picture window sits
inside it with blanking bytes either side — so an over-run has that margin to spend before it
reaches anything structural, and spends it as tearing. A row-image array sized exactly to the
picture width has **no** margin, and the bytes immediately after it belong to whatever the linker
placed next. When that is a pointer another part of the display path writes through, the first
over-run redirects it and the picture stops entirely. Same bug, same instruction, two severities.

## The fast copy instruction is why DPTR1 is live at all — and it is blameless

The reason a second data pointer is in use on this part is the CH559's added opcode **`0xA5`**,
which WCH's instruction table lists as the XRAM fast copy instruction: one byte, one cycle,
performing `MOVX @DPTR1,A` and then `INC DPTR1`. There is no mnemonic for it, so it is written
`.db 0xa5`. It turns a copy or fill into `movx a,@dptr` / `inc dptr` / `.db 0xa5` / `djnz` — a
store and a pointer advance for the price of one cycle, with the source pointer left walking
independently in DPTR0. Nothing else on this part fills memory at that rate, which is what makes a
picture possible with no framebuffer.

**The instruction addresses DPTR1 implicitly. It does not consult DPS.** That is not an inference —
it is how the vendor's own example uses it, and it is what the fill loops here do: DPS is 0 for the
entire duration of the fill, and the bytes land through DPTR1 correctly.

Two consequences follow, and together they explain the shape of this bug.

- **The fill loop itself is completely safe.** While it is running, DPS is 0, and an interrupt's
  prologue therefore saves DPTR0 exactly as SDCC intends. The vulnerable window is *not* the fast
  copy — it is the **setup** the fast copy forces on you. DPTR1 can only be loaded by raising DPS
  and writing `DPL`/`DPH`, and that handful of instructions, once per destination, is the entire
  exposure.
- **It explains why the corruption appeared in the input rather than the output.** Because `0xA5`
  ignores DPS, an interrupt that forces DPS to 0 does not misdirect the fill's writes — the
  destination pointer survives untouched and the run still lands where it was aimed. What is
  destroyed is DPTR0, the pointer the loop was *reading* from. Hence a fill that writes correct
  bytes to correct addresses from event data that has become nonsense: impossible runs,
  out-of-table shades. Looking for a bug in the write path is looking at the half of the loop that
  was never in danger.

**Design consequence.** Exposure scales with the number of times DPS is raised, not with the number
of bytes written. Load DPTR1 **once per call** where the structure allows it, as the sprite blitters
and the row-priming copies do, rather than once per item — a loop that re-points DPTR1 for every
element pays the window every time round. This reduces exposure; it does not remove it, and it is
not a substitute for saving DPTR0 in the interrupt.

**Why it is intermittent.** The window is a handful of instructions per use of DPTR1, against an
interrupt that arrives once a scanline. Shortening the window makes the failure rarer, never
absent. A build can look stable for seconds and then lose the picture.

## The fix

Every C interrupt that can preempt DPTR1 code must save **both** the mode bit and DPTR0, and must
put the mode bit back only *after* DPTR0 has been restored — so that SDCC's epilogue pops into the
same bank its prologue pushed from, whichever that was.

```c
/* String-form asm is not preprocessed, so the DPS bit is written out; the assert ties the two. */
#if DPS != 0x01
#error "ISR_SAVE_DPS_SELECT_DPTR0 / ISR_RESTORE_DPS spell DPS as 0x01"
#endif
#define ISR_SAVE_DPS_SELECT_DPTR0()  __asm__("push _XBUS_AUX\n"     \
                                             "anl  _XBUS_AUX,#0xFE\n"  /* ~DPS */ \
                                             "push dpl\n"           \
                                             "push dph\n")
#define ISR_RESTORE_DPS()            __asm__("pop  dph\n"           \
                                             "pop  dpl\n"           \
                                             "pop  acc\n"           \
                                             "anl  a,#0x01\n"       /* DPS */ \
                                             "orl  _XBUS_AUX,a\n")
```

`ISR_SAVE_DPS_SELECT_DPTR0()` is the first statement of the interrupt and `ISR_RESTORE_DPS()` the
last. Five bytes of stack and nine instructions per interrupt.

Three details that are not optional:

- **Restore only the DPS bit.** `XBUS_AUX` carries read-only status bits; writing the saved byte
  back whole is not the same operation.
- **Order matters.** `push dpl/dph` must come *after* DPS is forced to 0, and `pop dph/dpl` must
  come *before* DPS is put back. Otherwise the extra save/restore covers the same pointer the
  prologue already handled and DPTR0 is still lost.
- **Do it in every such interrupt**, not only the one that seems to matter. A higher-priority
  interrupt preempts a lower-priority one that is itself mid-fill.

## Checks worth keeping

- **A length is not a bound.** A C loop written `for (col = first; col < last; col++)` writes
  nothing when `last <= first` and stops at `last` regardless; an assembly fill given
  `count = last - first` turns the same event into a run of about 250 bytes. Where a fill takes a
  length, have it reject a run that would end past the width of the picture. This does not fix the
  corruption above — it converts a silent, fatal one into a visible, survivable one, which is worth
  having on its own.
- **Do not size a row-sized array to exactly one row and trust it.** Anything the linker places
  after it is in the blast radius of the first length bug.

## What this is *not*

Distinct from the other DPTR1 trap on this part: **selecting** DPTR1 with `inc XBUS_AUX` /
`dec XBUS_AUX` — as WCH's own example does — never takes effect, and the selection must be made
with `orl _XBUS_AUX,#0x01` / `anl _XBUS_AUX,#0xFE`. That one prevents DPTR1 from ever being loaded;
this one loads it correctly and then loses the *other* pointer to an interrupt. Both produce a
black picture with sync intact.

---

*ch559 — solved problem, filed under "Interrupts and the second data pointer". Index: [SOLVED-PROBLEMS/README.md](README.md).*
