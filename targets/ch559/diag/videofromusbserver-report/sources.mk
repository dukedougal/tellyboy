# diag/videofromusbserver-report -- apps/videofromusbserver built as its diagnostic report build, as
# diag/videofromusbstick-report is videofromusbstick's: the same program, counting what the player meets (PLAYER_REPORT,
# apps/videofromusbserver/stream_player.h), which posts the report on the telemetry device's endpoint 0x82 when the
# stream ends (tools/stream_send.py prints it). Everything else is the program's own build: its sources.mk, read here.
# One mechanism for both players' reports since 2026-12-09; until then this was PLAYER_REPORT=1 on the make line.
include apps/videofromusbserver/sources.mk
APP_MAIN  := apps/videofromusbserver/main.c
APP_VPATH := apps/videofromusbserver $(APP_VPATH)
APP_DEFS  += -DPLAYER_REPORT=1
