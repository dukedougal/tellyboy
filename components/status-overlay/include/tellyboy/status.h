/* status.h -- the ONE status overlay, for every demo on every board.
 *
 * WHY ONE: each program that grew its own printed overlapping information in different orders under different names,
 * and a fix to one reached none of the others. One block decides what to say and where.
 *
 * WHAT IT KNOWS BY ITSELF, which is nearly everything: geometry, color count, oversample, standard, field rate and
 * whether chroma is generated come from tb_display_get_info(); the frame rate is the fps component's measurement
 * (frames that reached the screen, on the board's clock). A program supplies only what no driver can answer -- the
 * NAME of what is on the screen, and any line particular to itself.
 *
 * IT NEEDS TEXT, AND VIDEO: every line is written in text cells, each painting its own black ground, so it shows on
 * any board with a text page -- over a picture, or on the page alone. Where the build also has a display, the block
 * adds the picture's lines (oversample, which picture, levels, the signal policies); without one it gives the text
 * page's size instead, and tb_status_picture_kind() answers "text".
 *
 * WHITE ON BLACK, FORTY COLUMNS, BOTTOM LEFT, INSET THREE, fixed deliberately: a block that moves, or changes width
 * with the page behind it, has to be found before it can be read, and its value is being in the same place on every
 * board and demo. Forty columns of 8-pixel glyphs is 320 pixels, every picture in this tree; the three-character inset
 * keeps the first letter clear of the overscan edge. Bottom, because a picture's subject is usually in the middle and
 * above: tb_status_draw() composes the block once to count its conditional lines, then again from the bottom up, so
 * its last line lands on the last text row.
 */
#ifndef TB_STATUS_H
#define TB_STATUS_H

/* THE RESULTS every public header shares, as an identical block in each (C11 6.10.3p2 allows an identical
 * redefinition; tools/conformance checks the blocks match token for token). 0 is done. */
#define TB_OK            0
#define TB_ERR_REFUSED (-1)   /* beyond this board's capacity, or not possible in the present state */
#define TB_ERR_ABSENT  (-2)   /* the device is not there now */
#define TB_ERR_BUSY    (-3)   /* the resource is held */

#ifdef __cplusplus
extern "C" {
#endif

/* How many application lines the block will carry under its own. Four, because that is one more
 * than any current caller uses and the array is pointers, not text -- the strings belong to the
 * application and are not copied. */
#define TB_STATUS_EXTRA_LINES  4u

/* Select a 40-column configuration and the pixel overlay, and start measuring the frame rate. TB_OK, or
 * TB_ERR_REFUSED if this build has no 40-column text configuration, in which case the block draws in whatever is
 * current and every other call still works. Call after tb_display_begin() and tb_text_begin(). */
int  tb_status_begin(void);
/* Stop: tb_status_draw() draws nothing until the next begin. */
void tb_status_end(void);

/* The name of what is on the screen -- the one thing no driver can answer. Not copied: pass a
 * string that outlives the next draw, which a scene-name table does. */
void tb_status_set_name(const char *name);

/* A line only the application knows: a seed, a scene parameter, a measurement of its own. Slot 0
 * is drawn first, under the standard lines. NULL clears the slot. Not copied. */
void tb_status_set_extra(unsigned slot, const char *text);

/* Draw the block (nothing before begin). Each written CELL carries its own black ground (OVERLAY_CELL), so the lines are
 * legible over any picture and the cells between fields -- never written, so empty -- leave the
 * picture untouched.
 *
 * WHAT IT SAYS, in order: the name; the standard; the oversample; the geometry; the field rate beside
 * the MEASURED frame rate; which picture and how many levels; then the three signal policies --
 * colorburst, whole line completion, PAL V-switch -- and finally any application lines. The three
 * policies are ALWAYS shown, whether or not this board can change them: they state the signal on the
 * wire, and omitting a fixed one made its absence read as "off" rather than "not adjustable". */
void tb_status_draw(void);

/* WHICH OF THE THREE PICTURES IS ON THE SCREEN RIGHT NOW: "mono", "color" or "greyscale"; "text" with no display. Asks
 * the display capability itself, so the answer is what is RUNNING and not what a build selected.
 * Depth is tested before the burst -- a two-level surface is MONO however the burst is set, because
 * two levels have no chroma to carry, and only that order gets a 1bpp board right.
 *
 * A call of its own because the screen is not the only place this is named (the reel prints it to the console beside
 * each measurement), and a second copy of the rule once said "color" over a mono picture. No argument, so there is
 * no descriptor for a caller to fill in wrongly. */
const char *tb_status_picture_kind(void);

#ifdef __cplusplus
}
#endif

#endif /* TB_STATUS_H */
