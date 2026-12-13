/* tellyboy/file.h -- FILES ON REMOVABLE MEDIA, read only (docs/API.md C13): a USB memory stick, a card. A program
 * that plays something kept on a medium the user brings -- a film, a book, a sample bank -- opens a file there by name
 * and reads it from its start. The board's own memory is <tellyboy/storage.h>, not this.
 *
 *     if(tb_file_begin() == TB_OK && tb_file_state() == TB_FILE_READY && tb_file_open("STREAM1.BIN") == TB_OK)
 *         while((got = tb_file_read(buffer, TB_FILE_READ_UNIT)) > 0) use(buffer, got);
 *
 * THE MEDIUM MAY NOT BE THERE. tb_file_state() says whether one is in and readable; asking is what mounts a medium just
 * put in, and takes as long as the medium does to answer (the CH559's stick: a few fields). A call on a medium that is
 * not there fails with TB_ERR_ABSENT, never a silent nothing.
 * ONE FILE AT A TIME, read forward from its start or from where tb_file_seek puts it: opening a file, or listing the
 * directory, closes the last one.
 * NAMES are 8.3, "NAME.EXT", in the medium's root directory, matched without regard to case (FAT's short names).
 * A READ never waits longer than one transfer of the medium: it reads at most what one transfer brings
 * (TB_FILE_READ_UNIT, less at the file's end), and says how much. It asks for at least that many bytes, into a buffer
 * the board's transfer can land in (on the CH559 an even address, where USB DMA lands); a read the board cannot make
 * is refused, never shortened silently.
 *
 * CALLED FROM THE MAIN PROGRAM ONLY, like every capability. Absent from a build without the capability: calling any of
 * it is a compile or link error. NO INCLUDES: a public header stands on its own.
 */
#ifndef TB_FILE_H
#define TB_FILE_H

#ifdef __cplusplus
extern "C" {
#endif

/* THE RESULTS every public header shares, as an identical block in each (C11 6.10.3p2 allows an identical
 * redefinition; tools/conformance checks the blocks match token for token). 0 is done. */
#define TB_OK            0
#define TB_ERR_REFUSED (-1)   /* beyond this board's capacity, or not possible in the present state */
#define TB_ERR_ABSENT  (-2)   /* the device is not there now */
#define TB_ERR_BUSY    (-3)   /* the resource is held */

/* THE 8051'S MEMORY SPACE AND STACK, the same block in every public header that needs either (docs/API.md C8;
 * tools/conformance checks the blocks match token for token). Both are empty on every other board:
 *   TB_FAR         an out-pointer's memory space: on the 8051 what a call writes is in external RAM, and saying so in
 *                  the prototype makes any other pointer a compile error rather than a call that writes nothing;
 *   TB_STACK_CALL  a call that keeps its parameters on the stack: SDCC otherwise gives each such function fixed bytes
 *                  of internal RAM for good, and internal RAM is what the 8051 runs out of first. */
#if defined(__SDCC_mcs51)
#define TB_FAR        __xdata
#define TB_STACK_CALL __reentrant
#else
#define TB_FAR
#define TB_STACK_CALL
#endif

/* THE BOARD'S TRANSFER: a read asks for at least this many bytes, and brings at most this many */
#if defined(__SDCC_mcs51)
#define TB_FILE_READ_UNIT   64u       /* the CH559's USB host: a stick's bulk packet, landed by DMA */
#else
#define TB_FILE_READ_UNIT   512u      /* a memory card's block, one FAT sector (the STM32H7's microSD: SD spec 4.3.2) */
#endif

/* START READING FILES: the capability takes the hardware it reads through. TB_OK (and again if already begun);
 * TB_ERR_BUSY, and nothing starts, while that hardware is held by another capability that began first (the CH559's one
 * USB controller, when <tellyboy/console.h> has begun: the board's capacity, docs/API.md D4). */
int           tb_file_begin(void);

/* the medium. The states start at 1, so none of them reads as TB_OK or as an error. */
#define TB_FILE_ABSENT      1         /* nothing in, or nothing that answers                            */
#define TB_FILE_READY       2         /* in and mounted: a file may be opened                           */
#define TB_FILE_FAULT       3         /* in, but it could not be read (not FAT32, or an error mounting)  */
/* the medium's state, after tb_file_begin(); TB_ERR_REFUSED before it */
int           tb_file_state(void);

/* open `name` in the root directory, from its start: TB_OK; TB_ERR_ABSENT with no medium ready or no such file;
 * TB_ERR_REFUSED for a name that is not 8.3 */
int           tb_file_open(const char *name) TB_STACK_CALL;
/* the open file's length in bytes; 0 with none open */
unsigned long tb_file_size(void);
/* the next bytes of the open file: how many were read (0 at its end), at most one transfer of the medium; or
 * TB_ERR_REFUSED (no file open, or a buffer or length the board's transfer cannot take: see TB_FILE_READ_UNIT),
 * TB_ERR_ABSENT (the medium went, or failed: tb_file_state says which) */
int           tb_file_read(void TB_FAR *buffer, unsigned bytes) TB_STACK_CALL;
/* THE NEXT READ FROM `position` bytes into the open file, a whole number of TB_FILE_READ_UNITs (reads stay whole
 * transfers of the medium): TB_OK; TB_ERR_REFUSED with no file open, or a position not whole units or past the file's
 * end; TB_ERR_ABSENT if the medium went or failed. Back is as allowed as forward; on a medium read as a stream of
 * transfers (the CH559's stick) it costs a read of the file up to there. */
int           tb_file_seek(unsigned long position) TB_STACK_CALL;
/* THE ROOT DIRECTORY'S FILES, by number from 0, as "NAME.EXT" (8.3, upper case; at most TB_FILE_NAME_CHARS and a
 * terminator into `name`): TB_OK; TB_ERR_ABSENT past the last file, or with no medium ready. Listing closes the open
 * file, as opening another does. Directories and the volume's label are not files and are not listed. */
#define TB_FILE_NAME_CHARS  12u       /* "NAME.EXT": eight, a dot, three */
int           tb_file_list(unsigned index, char TB_FAR *name) TB_STACK_CALL;

/* the end of reading files (docs/API.md P-CH559-FILE-END): the capability gives back the hardware it reads through, so
 * another capability that shares it may begin (the CH559's USB controller, which <tellyboy/console.h> needs: D4). TB_OK,
 * done or nothing to give back; TB_ERR_REFUSED while a file is open part way through (a file read to its end, or whose
 * medium failed, is not). tb_file_begin() starts the capability again. A no-op where nothing is shared. */
int           tb_file_end(void);

#ifdef __cplusplus
}
#endif

#endif /* TB_FILE_H */
