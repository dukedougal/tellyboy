# A PARAMETER IN SDCC'S OVERLAY IS SHARED WITH THE INTERRUPT'S CALL TREE

## Symptoms

A function on the main path behaves as though one of its arguments changes while it is executing.
The value is right where it is passed and wrong where it is used, and nothing in between assigns
it. What you see depends on which argument it is:

- A length becomes a different length. The USB telemetry endpoint was asked for 64 bytes and the
  host received 26, then 64, then 26 again, with the 64-byte packets perfectly correct — the same
  code, the same data, a different length each time.
- A loop copies the wrong number of bytes, so the tail of a buffer holds the previous contents.
- A nine-byte record inside a packet arrives as nine copies of one arbitrary value, with the bytes
  before and after it intact. A hole in the middle of a correct structure, not a truncated tail.
- Arithmetic on the main path produces an occasional wrong result with no pattern, because the
  clobbered operand belongs to a compiler helper routine rather than to your own function.

The rate matters: the more interrupts per second, the more often it happens, and a program that
posts a packet once a second may never show it at all while one that posts continuously shows it
several times a second. That makes it look like a rate or throughput problem, which it is not.

## Reason

SDCC does not put a non-reentrant function's parameters and locals on the stack. It gives them
fixed addresses in a shared area — `OSEG`, the *overlay* — and lets unrelated functions use the
same bytes. This is safe under one assumption: two functions that share an overlay slot are never
live at the same time, which the compiler establishes from the call tree.

**An interrupt is a second call tree, and the compiler cannot always see it.** SDCC's overlay
analysis works from the call graph it can build, and that graph does not reliably span translation
units. So a function called only from `main()` and a function called only from an interrupt look,
to the linker, like two functions that are never live together — and they are given the same bytes
of internal RAM. They are live together every time the interrupt fires.

In `apps/torus` the link map said so plainly:

```
OSEG                                0000005A    00000020 =          32. bytes (REL,OVR)
     0000005A  _ch559_telemetry_post_PARM_2       ch559_telemetry
     0000005A  _torus_scan_paint_PARM_2           torus_core
     0000005A  _tv_line_fill_PARM_2               tv_line_templates
     0000005A  ___memcpy_PARM_2                   __memcpy
     0000005A  __mulint_PARM_2                    _mulint
```

`ch559_telemetry_post` runs on the main path. `torus_scan_paint` and `tv_line_fill` run inside the
scanline interrupt, which fires about 15,700 times a second. They share byte `0x5A`. The
interrupt's second argument overwrote the packet length, and the device sent short packets made of
whatever number the painter had last passed.

**The compiler's own helper routines are in the overlay too, and they are called from both trees.**
`__mulint`, `__divsint`, `__memcpy`, `__gptrget` and `__gptrput` have overlaid parameters at the
same address. An index into an array of structures compiles to a call to `__mulint`; a pointer with
no memory space in its type compiles to a call to `__gptrget`. If the main path and the interrupt
path both contain one of those, they collide — and the corruption lands in arithmetic, which is
exactly where it is hardest to attribute.

**Nothing faults.** The build is clean at `--Werror`. The generated code is correct. The overlay is
a linker decision, visible only in the map, and the symptom appears in whichever caller lost the
race.

## Solution

**Mark every main-path function that an interrupt can preempt `__reentrant`,** on the definition and
the declaration both. Its parameters and locals then live on the stack, where they cannot be shared:

```c
uint8_t ch559_telemetry_post(__xdata const uint8_t *packet, uint8_t length) __reentrant;
```

Not `--stack-auto`, which applies the same change to everything including the library and breaks
the small-model helpers — see the note on `__reentrant` versus `--stack-auto` in this port's build
documentation.

**For the compiler's helper routines, remove the call rather than the overlay,** because the library
is built non-reentrant and cannot be marked. Both common sources have a direct rewrite:

- An index into an array of structures calls `__mulint`. Walk a pointer forward instead.
- A pointer whose type has no memory space calls `__gptrget` / `__gptrput`. Write `__xdata` (or
  `__code`) in the type and it becomes a direct access.

**Check the map, because the map is where the answer is.** After any change that adds a function to
the interrupt's call tree, or adds a call on the main path:

```sh
awk '/^OSEG/{f=1} f' build/<app>/main.map
```

Read the module column. If one symbol at an address belongs to a module that runs in an interrupt
and another at the same address belongs to one that runs on the main path, that is this bug,
waiting. It does not need to have misbehaved yet.

## The general lesson

The 8051 gives no fault, and this failure hides one level below the source: the C is right, the
assembly is right, and the defect is an address the linker chose. Reading the code cannot find it
and neither can the compiler's warnings. The link map can, in one command, and it states the
problem as a fact rather than a theory — which is why the map is worth opening before the third
hypothesis, not after it.
