#!/usr/bin/env python3
"""
gen_alien.py — the one page apps/alien reads, for the CH559.

SIX RULES, AND HOW THEY WERE CHOSEN, BECAUSE THE FIRST SET WAS CHOSEN BY EYE AND WAS NOISE.

The first version of this demo used totalistic rules invented here, with a phase term walking the
rule index every line. On a television it was pixel noise, and the reason turned out to have very
little to do with the rules: on the CH559 each scanline is one generation, so a field shows
generations n..n+199 and the next field, a sixtieth of a second later, shows n+200..n+399. The
whole picture was being replaced by an unrelated stretch of the automaton's history sixty times a
second. No rule survives that. See main.c for how the scroll fixes it.

With that fixed the rules could be chosen on evidence instead of hope, and they were, in a desktop
model of this exact renderer under these exact constraints — sim/ has the programs and the pictures:

  sim/scanline_sim.c  the CH559's picture on the desktop: uint8_t state, table lookups indexed the
                      way the 8051 indexes them, four densities, one generation per scanline. It
                      measures the free-running field model at 0.19 to 0.92 flicker and the
                      scrolling one at 0.00, which is the defect above, in a number.
  sim/search.c        every one of the 4^10 four-state totalistic rules, scored.
  sim/search2.c       outer-totalistic rules, sampled, scored for structure at two block scales.
  sim/search3.c       both families again, after three separate rounds in which the score was
                      satisfied by a degenerate picture — period-2 jailbars, frozen fields, and
                      half a screen of static white beside a busy half. Every term in that score
                      is there because a sweep without it produced a confident, dead winner.
  sim/published.c     the sixteen k=3 class-4 codes A New Kind of Science names, run to generation
                      3000 rather than 400.

The result that decided this file: the exhaustive three-state sweep ranked code 1635 FIRST of all
2187, independently arriving at a rule the literature already names as class 4 — but every rule the
sweeps found that was NOT on that published list was dead by generation 800, emptied or frozen or
looping. Class 4 is an asymptotic classification: it is about what a rule is still doing after
arbitrarily long, which is exactly the property a demo left running needs and exactly the property
a four-hundred-generation sweep cannot see. So the six below are all from the published list, and
all were verified still complex at generation 3000.

    code   name     alive settled novelty   what it draws
    1635   coral     0.78   0.58    1.00    triangles and migrating domains; the best of the sixteen
    1329   drifts    0.28   0.73    1.00    growth fronts spreading over dark ground, like lichen
    1086   lace      0.23   0.74    1.00    Sierpinski columns on open black
    1038   flux      0.79   0.25    1.00    a dense surface never at rest
    2049   shoals    0.84   0.63    1.00    dense and slow, close-packed
    1599   veins     0.33   0.64    0.78    coarse dark domains with hard edges
    (measured at generation 3000 by sim/published.c, one cell disturbed every 97 generations)

AND THE DISTURBANCE IS NOT A DECORATION. Eighty cells is a finite state space, so every one of
these rules eventually falls onto a cycle: left alone, code 1635 — the most complex rule of the
sixteen at generation 400 — is in a short repeating loop by generation 3000, and code 1329 is dead
outright. One cell written every 97 fields puts the surface back where the rule is interesting, and
takes the sixteen published codes from six survivors to eleven. It is the cheapest intervention
available and it is what makes the difference between a rule that is complex and one that stays
complex.

THE RULE FORM. Every one of the six is TOTALISTIC: the next state depends only on the sum of the
cell and its two neighbours, 0..6. That is why the inner loop is two adds and three MOVX reads —
the whole rule is one table read at prev+cur+next. A Wolfram code is that table written as a number
in base k, least significant digit first. wolframscience.com/nks/notes-6-2--class-4-cellular-automaton-rules
"""
import os

CELLS        = 80
CELL_BASE    = 1                 # cell x lives at CELL_BASE + x; guards sit either side of the run
SEED_BASE    = 82                # the top-of-screen state, 80 bytes, no guards needed
SHADE_BASE   = 162
RULE_BASE    = 166
RULE_ENTRIES = 10                # sums 0..9: seven are reachable, the rest defined rather than left
RULE_COUNT   = 6
STATES       = 4                 # four densities exist; these k=3 rules use three of them
COLOURS      = 3                 # the rules' own alphabet

# (Wolfram code, name, what sim/published.c measured at generation 3000)
RULES = [
    (1635, "coral",  "triangles and migrating domains; first of all 2187 on the sweep"),
    (1329, "drifts", "growth fronts over dark ground; DEAD without the disturbance"),
    (1086, "lace",   "Sierpinski columns on open black"),
    (1038, "flux",   "a dense surface never at rest"),
    (2049, "shoals", "dense, slow, close-packed"),
    (1599, "veins",  "coarse dark domains with hard edges"),
]

# The four pure densities. Anything between them repeats every 8 bits — about 3.6 MHz, close enough
# to the colour subcarrier that a set may decode it as colour. See core/tv_line_format.h.
# States 0..2 are what the rules produce; state 3 exists only where a disturbance puts it.
DENSITY_FOR_STATE = [0x4, 0xC, 0xB, 0xF]

def main():
    here = os.path.dirname(os.path.abspath(__file__))
    assert SEED_BASE  >= CELL_BASE + CELLS + 1, "the cells and the seed overlap"
    assert SHADE_BASE >= SEED_BASE + CELLS,     "the seed and the shades overlap"
    assert RULE_BASE  >= SHADE_BASE + STATES,   "the shades and the rules overlap"
    assert RULE_BASE + RULE_COUNT * RULE_ENTRIES <= 256, "the rules leave the page"
    assert len(RULES) == RULE_COUNT, "the rule list and the rule count disagree"

    page = [0] * 256
    for state in range(STATES):
        density = DENSITY_FOR_STATE[state]
        page[SHADE_BASE + state] = (density << 4) | density
    for index, (code, name, _) in enumerate(RULES):
        remaining = code
        for total in range(RULE_ENTRIES):
            page[RULE_BASE + index * RULE_ENTRIES + total] = remaining % COLOURS
            remaining //= COLOURS

    o = []; A = o.append
    A("/* alien_tables.h — GENERATED by gen_alien.py; do not edit. That file says where the six")
    A(" * rules came from, and why the disturbance in main.c is load-bearing. */")
    A("#ifndef ALIEN_TABLES_H"); A("#define ALIEN_TABLES_H"); A("#include <stdint.h>"); A("")
    A(f"#define ALIEN_CELLS        {CELLS}u")
    A(f"#define ALIEN_CELL_BASE    {CELL_BASE}u   /* cell x at ALIEN_CELL_BASE + x, guards either side */")
    A(f"#define ALIEN_SEED_BASE    {SEED_BASE}u  /* the top-of-screen state the field is drawn from  */")
    A(f"#define ALIEN_SHADE_BASE   {SHADE_BASE}u /* a state in, the byte of two pixels it wears out  */")
    A(f"#define ALIEN_RULE_BASE    {RULE_BASE}u")
    A(f"#define ALIEN_RULE_ENTRIES {RULE_ENTRIES}u")
    A(f"#define ALIEN_RULE_COUNT   {RULE_COUNT}u")
    A(f"#define ALIEN_STATE_MAX    {COLOURS - 1}u  /* the rules' own alphabet, not the palette's     */")
    A("")
    A("/* THE SIX RULES, WRITTEN OUT AS PICTURES. Each row is the rule's table: the state a cell")
    A(" * takes when it and its two neighbours sum to 0,1,2..., drawn as . - + for states 0 1 2.")
    A(" * Sums above six cannot occur while every cell is 0..2; those entries are defined anyway so")
    A(" * that a stray value reads a defined byte instead of another rule table.")
    for index, (code, name, note) in enumerate(RULES):
        row = "".join(".-+#"[page[RULE_BASE + index * RULE_ENTRIES + t]] for t in range(7))
        A(f" *   {index} {name:<7} code {code:<5} sum 0..6 -> |{row}|   {note}")
    A(" */")
    A("static __code const uint8_t alien_page[256] = {")
    for i in range(0, 256, 16):
        A("  " + ",".join("0x%02X" % v for v in page[i:i+16]) + ",")
    A("};")
    A("#endif")
    open(os.path.join(here, "alien_tables.h"), "w").write("\n".join(o) + "\n")
    print(f"{CELLS} cells, {RULE_COUNT} class-4 rules, one 256-byte page "
          f"({RULE_BASE + RULE_COUNT*RULE_ENTRIES} bytes used)")

if __name__ == "__main__":
    main()
