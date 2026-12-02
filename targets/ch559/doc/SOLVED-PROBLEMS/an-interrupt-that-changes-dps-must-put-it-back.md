# ⚠ AN INTERRUPT THAT CHANGES DPS MUST PUT IT BACK — AND DPTR1 WITH IT

**Applies to:** any CH559 code where an interrupt uses the second data pointer and the MAIN LOOP also
uses it. On this port that is the teletext app: the producer interrupt copies a packet waveform into a
ring slot with `0xA5`, and the main loop patches characters into a waveform through DPTR1.

This is the mirror of [AN INTERRUPT THAT PUSHES DPL/DPH HAS NOT SAVED
DPTR0](an-interrupt-that-pushes-dpl-dph-has-not-saved-dptr0.md). That entry is about an interrupt
failing to save the bank it did not select. This one is about an interrupt that **selects a different
bank and returns having left it selected.**

---

## The symptoms

- **Text that is mostly right.** Words render with a few characters wrong: `TELLYBOY COLOUR AND
  GRAPHICS` arrives as `mmOIjOY COLOUz5UXV:GRAPSIk4`. Runs of correct characters sit between wrong
  ones.
- **Colour, layout and structure are perfect.** Attributes survive, rows land in the right places,
  block graphics draw correctly. Only some characters are wrong.
- **It disappears when anything slows the main loop down.** Build with a per-row self-test that adds
  milliseconds per row and the page is flawless. Take the self-test out and the corruption returns.
- **Every transport counter says the transmitter is healthy**: no underruns, no waveform errors, 100%
  of built packets reaching a ring slot.
- **A ramp test shows nothing.** A page that walks the character set looks like a page that walks the
  character set whether or not the mapping is right. Only real WORDS fail visibly.

## The general rule, of which this was one instance

DPS lives in `XBUS_AUX` (0xA2), and **no compiler saves or restores it in an interrupt.** SDCC saves
`DPL`/`DPH`, which are merely whichever pointer DPS currently selects. So an interrupt inherits
whatever DPS and auto-increment state the main code left, and four distinct faults follow:

**1. The ISR runs on the wrong pointer.** If main has DPS=1 when the interrupt fires, the ISR uses
DPTR1. On its own this is **usually harmless**, and it is worth understanding why: the prologue saves
`DPL`/`DPH` of whichever bank is selected, the C body uses that same bank, and the epilogue restores
it — symmetric by accident. It breaks when the ISR **expects DPTR0**: hand-written assembly, or
library code, or anything that asserts DPS itself. That is exactly the case below.

**2. Auto-increment leaking in.** `bDPTR_AUTO_INC` (0x04) is in the same register and makes DPTR
advance after every `MOVX @DPTR`. If main enables it and an interrupt fires, compiler-generated MOVX
in the ISR gets pointers that move on their own. SDCC has no idea. *Not a fault on this port — nothing
here sets it, and `config.h` records it was measured NOT to increment on MOVX writes (it caused
ghosting in core/tv.c) — but it is in the same byte, so anything that saves and restores XBUS_AUX
wholesale covers it for free.*

**3. The INC/DEC toggle.** WCH's own header suggests flipping pointers with `INC XBUS_AUX` /
`DEC XBUS_AUX`. That only works if DPS is known to be 0 first. A `DEC` from 0 gives 0xFF, which also
sets `bDPTR_AUTO_INC` and `bALE_CLK_EN`. This port has already paid for that one — see the note about
INC/DEC leaving DPTR1 unselected, black picture with sync intact. **Use ORL/ANL, never INC/DEC.**

**4. An ISR that changes DPS or auto-inc and does not restore them** corrupts the main code's pointer
state. That is this entry.

## What is actually happening

`insert_character` selects DPTR1, points it at the waveform, and holds it across about twenty
instructions of masked read-modify-write — roughly 1.1 us, six hundred times a field.

If the producer interrupt fires inside that window on a teletext line, it calls the dual-DPTR copy,
which does its own `orl`/`anl` on `XBUS_AUX` and **returns with DPS clear and DPTR1 pointing at the
copy's destination.** The interrupted insert resumes believing DPTR1 is still selected and still its
own, and writes the rest of the character through whatever pointer it now has.

SDCC cannot save you. Its interrupt prologue pushes `DPL` and `DPH`, which are whichever bank DPS
selects, and it has no concept of DPS at all. With DPS set it saves DPTR1; with DPS clear it saves
DPTR0; the selector itself is never preserved, so the pointer that comes back can be the wrong
pointer entirely.

## The fix

Make the interrupt transparent, in the interrupt — not by masking interrupts around every caller.

```
    push _XBUS_AUX        ; the DPS bit as the interrupted code left it
    orl  _XBUS_AUX, #DPS
    push dpl              ; DPTR1, whoever was using it
    push dph
        ... the copy ...
    orl  _XBUS_AUX, #DPS  ; DPTR1 selected, so the pops land on it
    pop  dph
    pop  dpl
    pop  _XBUS_AUX        ; and DPS exactly as it was found
```

Three bytes of stack and eight instructions on a path that runs fifteen times a field. Fixing it here
rather than in the caller makes it correct for every caller, including ones not written yet, and adds
no interrupt latency to a hard-real-time path.

**Two details that make the difference between a fix and a half-fix:**

- **Saving XBUS_AUX alone is not enough.** This ISR does not merely change DPS; it points DPTR1 at its
  own destination. Restore DPS and the interrupted code still writes to the wrong ADDRESS. The
  pointer's VALUE must be saved too, which is what the pushes above are for.
- **Order matters at the epilogue.** DPS must be back to its entry value *before the compiler's
  epilogue pops `DPL`/`DPH`*, or that pop lands in the wrong bank and corrupts the very pointer it was
  meant to restore. Restoring "somewhere in the ISR" is not sufficient; it must be before return.

## The other mitigation, and why it was not chosen

The alternative is to wrap every main-code section that selects DPTR1 in `EA = 0; ... EA = 1;`. It
works, and on many programs it is the simpler choice. It is the wrong choice **here**: the window is
about 1.1 us and occurs six hundred times a field, so it would disable interrupts for roughly a
millisecond of every field in a producer that must service a scanline every 64 us. Pick one, not both
— but pick with the interrupt budget in view.

## Better than either: do not select DPTR1 at all

The strongest version of this fix is to remove the need. `insert_character` reads its five fragment
bytes from flash into registers first, so by the time it writes the waveform **DPTR0 has finished with
the table and is free**. Writing through DPTR0 means the function never touches DPS, and no ISR can
disturb what it never asserted.

The cost is one instruction: the three wholly-owned bytes lose the `0xA5` store-and-advance and use an
ordinary `MOVX @DPTR,A` plus `INC DPTR`, against the two DPS toggles saved.

**Both changes are in.** The ISR is transparent because every caller deserves that; the insert avoids
the window because the safest state to be interrupted in is one you never entered.

## How it was found, and why it took sixteen wrong answers

It was theory number one, raised within minutes, and then **eliminated on a measurement that could not
have detected it**: a counter incremented in the interrupt when `XBUS_AUX & DPS` was set, read in
builds where the insert path was switched off. The detector never once ran while an insert was in
progress. It read zero, and zero was reported as having cleared the suspect.

With the insert path genuinely active it read **63 collisions in twenty seconds.**

The lesson is not about DPS. It is that *a detector proves nothing unless the thing it detects is
running when it is read* — see [MEASURE THE THING THAT IS
RUNNING](measure-the-thing-that-is-running.md).
