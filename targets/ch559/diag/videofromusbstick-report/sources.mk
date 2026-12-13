# diag/videofromusbstick-report -- apps/videofromusbstick built as its diagnostic report build, as
# diag/videofromusbstick-report is videofromusbstick's: the same program, counting what the player meets (PLAYER_REPORT,
# apps/videofromusbserver/stream_player.h), which after the last film becomes the telemetry device and posts the report
# (diag/videofromusbstick-report/report.c, the one report module both builds link: it holds nothing of the picture's
# size; tools/videofromusbstick_read.py --format 2). Everything else is the program's own build: its sources.mk, read
# here, and then the telemetry, whose endpoint buffers are file.h's command slot and staging packet (TB_FILE_XRAM: report.c
# says why the two never meet, and asserts it; until 2026-12-09 they were its run table, now one run of 8 bytes).
include apps/videofromusbstick/sources.mk
APP_MAIN  := apps/videofromusbstick/main.c
# the program's main.c, found before the player's directory's own main.c (videofromusbserver's); the report module's
# directory, for report.c
APP_VPATH := apps/videofromusbstick $(APP_VPATH) diag/videofromusbstick-report
APP_EXTRA += core/ch559_telemetry.c diag/videofromusbstick-report/report.c
APP_DEFS  += -DPLAYER_REPORT=1 -DCH559_TELEMETRY_XRAM=0x1678
