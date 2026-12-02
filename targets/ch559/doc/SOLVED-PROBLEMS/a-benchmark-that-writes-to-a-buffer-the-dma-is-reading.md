# ⚠ A BENCHMARK THAT WRITES TO A BUFFER THE DMA IS READING

**Applies to:** any port where a timing harness runs in the main loop after interrupts are up and
uses a real output buffer as its subject. On this port it was the teletext stage benchmark, which
timed the renderer by running it 500 times into `packet_waveforms[0]`.

---

## The symptoms

- **The page updates erratically on the television** — rows arriving late, out of order, or not at
  all — from the commit that added the benchmark onward.
- **A period in the corruption that matches something plausible and innocent.** Here every fourth row
  looked healthy, and `VIDEO_RING_DEPTH` is 4. Hours went into the ring. The ring was fine.
- **Every internal counter says the transmitter is healthy.** No underruns, no waveform errors, every
  packet built and aired at an identical rate, no dependence on row position.
- **Reverting the optimisations does not help.** Each one can be taken out of circuit and the fault
  stays, because the fault is not in any of them.

## What is actually happening

The benchmark runs in the main loop *after* `EA = 1`. Every one of its ~2000 iterations writes into
`packet_waveforms[0]` — a buffer the DMA is transmitting at that moment — and it blocks the main loop
for up to 1.2 seconds, so `build_send_list` never runs and nothing is queued behind it.

It is one-shot, which is why it took so long to see: it corrupts start-up and then stops. But the
board is reset on every flash, and a bench session is thirty resets.

## The fix

Off by default (`TTX_BOOT_BENCHMARK`), and it must stay off whenever a picture is being judged. The
proper fix is to point it at a scratch buffer outside the transmit pool: writing into live DMA memory
is a defect whether or not a flag guards it, and a flag only means the defect is one build away.

## Why it cost a whole day

The benchmark was added to stop the author estimating instead of measuring, and its commit message
said so. It was then left switched on in **every comparison**, including every comparison that
exonerated a suspect. Sixteen hypotheses were eliminated — the insert path, the fragment tables, the
xRAM map, pool depth, packets per field, header cadence, the scan break, the blank fill, parity, row
content, the RC clock, ring depth, row position, the dirty set — and all sixteen eliminations were
measurements taken with the instrument corrupting the subject.

**An instrument that perturbs what it measures does not merely report wrongly. It makes every other
reading a measurement of itself.**

It was found by a 2x2 that held everything else constant:

| 30 KB of tables in the image | benchmark | result |
|---|---|---|
| in  | on  | slow |
| out | on  | improved (the benchmark was shorter — stages compiled out) |
| out | off | **fast** |
| in  | off | **fast** |

See also [MEASURE THE THING THAT IS RUNNING](measure-the-thing-that-is-running.md).
