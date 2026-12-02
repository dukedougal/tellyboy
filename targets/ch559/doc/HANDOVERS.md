# Cross-context variables, as copied

Every variable that more than one context touches, with the context that writes it at each
transition. All but the three under "Added in this port" come across from `ports/ch559` as they are.
The contexts are
listed in the plan's section 4.4: main, the reload interrupt (`tv_ring_dma_isr`, INT0, high priority,
bank 1), the producer (`tv_ring_producer_isr`, Timer0, low priority), the audio feed (UART1, high,
bank 1, sharing it with the reload interrupt), the audio modulator (Timer1's vector, low, bank 3) and the
USB interrupts (the telemetry's is in bank 2).

## The transport's ring (`core/tv_ring.c`, lines 51-56)

| Variable | Written by | Read by | Notes |
|---|---|---|---|
| `consumer_slot` | reload interrupt (advances it after each re-arm) | producer (ring-full test) | `tv_ring_start` writes it with `EA = 0` |
| `producer_slot` | producer (after each scheduled line) | reload interrupt (late test) | `tv_ring_start` writes it with `EA = 0` |
| `scheduled_addr_high[]`, `scheduled_addr_low[]` | producer, slot `producer_slot` only | reload interrupt, slot `consumer_slot` only | the index test keeps the two on different slots |
| `line_dma_words` | `tv_ring_start`, `EA = 0` | reload interrupt | lifecycle: changed only while stopped |
| `field_lines`, `segment_end_line[]`, `segment_kind[]`, `picture_top_line`, `picture_bottom_line` | `tv_ring_start`, `EA = 0` | producer | lifecycle |

## The transport's counters (`core/tv_ring.c`, line 46)

| Variable | Written by | Read by |
|---|---|---|
| `tv_ring_ticks` | producer, every Timer0 tick | main (wall clock) |
| `tv_ring_fields` | producer, at each field wrap | main (pacing) |
| `tv_ring_late_lines` | reload interrupt, when the slot to send is the producer's | main (report only) |

`tv_ring_start` zeroes `tv_ring_fields` and `tv_ring_late_lines` with `EA = 0`. Each is a 16-bit word
in XDATA, written by one context; a reader in main can see a torn value across a carry, which matters
only for reports and pacing, never for what goes on the air.

## The audio bit ring (`core/ch559_audio_sd.h`, lines 18-27)

The feed (UART1, high priority, bank 1) alone moves the read position (its bank's R1, its chunk count R5) and counts
halves played, and pends the modulator by setting TF1 at the end of each half. The modulator (Timer1's
vector, low priority, bank 3) alone writes the ring's contents, refilling the half the feed is not
reading, and alone counts halves filled and late. The main program changes the sample source only with
the modulator held off (`ET1 = 0`). Tested on the host by `make audio-sd-test`.

## Added in this port (2026-12-01)

| Variable | Written by | Read by | Notes |
|---|---|---|---|
| `audio_sd_timer0_stood_aside` (one bit, `core/ch559_audio_sd.c`) | the producer sets it when it returns between lines because the modulator is pending (`TF1`); the modulator clears it as it leaves and pends Timer0 again | each reads its own write only | the two share a priority, so neither runs inside the other. Built only where `TV_RING_STANDS_ASIDE_FOR_AUDIO` is defined (`hello`, `audiotest`, `demo`). No host test yet; seen working on the board in `demo` |
| `text_expansion_page`, `text_space_level` (`core/tv.c`) | main, in `tv_invert`, both with the producer held off (`ET0 = 0`) | the producer's text renderer | a pair: normal or inverted page |
| `demo`'s two checker lines (`apps/demo/main.c`) | main, in `build_checker_lines`, with the producer held off; rebuilt at each checker scene | the DMA, when the producer has handed the transport that line's address | a line being sent while it is rebuilt shows the old or the new squares for that line, at a scene change only |

## Added 2026-12-02

| Variable | Written by | Read by | Notes |
|---|---|---|---|
| `requested_display_mode` -> `display_mode`, `cached_text_row` (`core/tv.c`) | main, in `set_video_mode`, with the producer held off (`ET0 = 0`); the producer also writes `cached_text_row` | the producer's `tv_ring_render` | until 2026-12-02 the caller wrote `display_mode` before the hold |
| `bank_pending` and the bank index (`apps/cube`, `apps/cubeshaded`, `apps/torusmesh`) | main sets `bank_pending` after building the other bank; the producer clears it and flips its bank on picture line 0 | each reads the other's | main builds only while `bank_pending` is 0 |
| `lines_written`, `lines_shown` (`apps/videofromusbserver/main.c`) | `lines_written` main only; `lines_shown` the producer only | main reads and writes with `ET0 = 0` | 16 bits each |
| `status_state_address` (`apps/videofromusbserver/main.c`) | main, with `ET0 = 0` | the producer, when no stream is being drawn | the address of a string in code flash |
| `sink_armed`, `sink_received`, `sink_resets`, `sink_resets_seen` (`core/ch559_telemetry.c`) | `sink_armed` and `sink_resets_seen` main only; `sink_received` and `sink_resets` the USB interrupt only | each side reads the other's | main arms and restarts with `IE_USB = 0` |
| `plasma`'s five steps (`apps/plasma/main.c`) | main, in `apply_shape`, with `ET0 = 0` | the producer | a set: one shape |

Read by the producer with no hold, as written: `plasma`'s three phases' high bytes. A byte is read whole.

## The text grids

`core/tv.c` (`hello`, `audiotest`, `demo`) and `core/source_text_ring.c` (`textstress`, `clocktest`):
the grid `textbuf` is written by main, one byte per cell, and read by the producer's text renderer.
A cell is one byte, so a cell is never seen half-written; a row can be seen part-way through a
change, which is the text mode's documented behaviour.

## The row source's picture state (`core/source_rows.c`, `core/tv_scanout.h`)

As the header comment of `core/tv_scanout.h` describes it:

| Variable | Written by | Read by |
|---|---|---|
| `tv_fields`, `tv_frame_ready` | producer, at the field's end | main (pacing; main clears `tv_frame_ready`) |
| `tv_prime_column` | producer (reset each field; advanced by the program's `tv_picture_prime`) | producer |
| each program's picture description (`maze8bit`: `build_pending`, `draw_bank`, `sprite_pending`, `sprite_next`) | main builds the back bank and sets `build_pending`; the program's `tv_field_ended`, in the producer, swaps the bank and clears it | producer |

`cyclebench`'s `tv_field_ended` is empty.

## The prebuilt-line programs (`box320`, `grayscaletest`)

Their line lists (`segment_end_line`, `segment_template`, grayscaletest's `segment_alternates`) and
their line buffers are written by main only with `EA = 0` (the step function, before `tv_ring_start`)
and read by the producer (`tv_ring_render`): lifecycle, changed only while the stream is stopped.
`current_segment` is the producer's own after the start.

## Not a handover

`core/tv.c`'s `fields_before_restart` is written and read by main only (`set_video_mode`, `tv_frames`);
it is folded in with the producer held off (`ET0 = 0`) so no field is counted twice or lost. The row
source's `schedule_field_line` and the hooks' `tv_ring_line_address` are the producer's alone
(`tv_ring_start` zeroes the first with `EA = 0`).
