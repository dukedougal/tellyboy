/*
 * apps/videofromusbstick -- apps/videofromusbserver's player, reading its films from a USB memory stick instead of
 * taking a stream from the computer: STREAM1.BIN to STREAM9.BIN in the root of a FAT32 stick in the
 * board's USB2 socket, each one that is there, in that order. A program of its own so that it has a
 * name to build and flash by (make APP=videofromusbstick; the web flasher lists programs by name); every
 * line of it is apps/videofromusbserver/main.c, built with VIDEOFROMUSB_SOURCE_STICK (sources.mk), which says
 * what the two builds do differently.
 *
 * BUILD: make APP=videofromusbstick     FLASH: make APP=videofromusbstick flash
 */
#include "../videofromusbserver/main.c"
