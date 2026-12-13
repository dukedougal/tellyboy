#!/bin/sh
# stream_ab.sh -- one scene encoded several ways, joined with a second of black between, sent to the board
# so the versions can be compared on the TV in one run (apps/videofromusbserver running).
#
#   tools/stream_ab.sh SOURCE "NAME:SETTINGS" "NAME:SETTINGS" ...     (run from targets/ch559)
#
# SETTINGS are tools/stream_encode.c's environment variables, space-separated, and SOUND=clean|plain
# (tools/stream_sound.sh, default clean), e.g.
#   tools/stream_ab.sh ada.mp4 "bayer:DITHER=bayer4" "blue:DITHER=blue ALTERNATE=1"
# Each version's sound count carries on from the one before (FIRST_FIELD), so the reel's sound has no
# gap at a join.
# Each version shows its number in the top-left corner (stream_encode LABEL).
# START and END pick the scene (default 00:00:20 .. 00:00:35); SEND=0 makes the files only.
# FORMAT=2: a TBSTRM02 reel for videofromusbserver (320 x 200, 8,000 Hz; tools/stream_movie.sh says how), in
# tmp/videofromusb/ab320/.
set -eu
SOURCE=${1:?usage: tools/stream_ab.sh SOURCE NAME:SETTINGS ...}
shift
START=${START:-00:00:20}
END=${END:-00:00:35}
FIELD_RATE=$(python3 tools/ch559_timing.py --field-rate NTSC)   # 150000/2489, derived by the build
GAP_FIELDS=60                   # about a second of black between versions
FORMAT=${FORMAT:-2}
export FORMAT                   # tools/stream_sound.sh reads it
case "$FORMAT" in
2) WIDTH=320 HEIGHT=200 WORK=tmp/videofromusb/ab320 ;;
*) echo "stream_ab.sh: FORMAT is 2 (TBSTRM02; TBSTRM01 was retired 2026-12-09)" >&2; exit 2 ;;
esac
FIELD_PIXELS=$((WIDTH * HEIGHT))
mkdir -p "$WORK"
cc -O2 -std=c11 -Wall -Wextra -Werror -Wshadow -Wdouble-promotion -Wconversion -Wsign-conversion -Wcast-qual -Wformat=2 -Iapps/videofromusbserver -I../../shared -o "$WORK/stream_encode" tools/stream_encode.c -lm
ffmpeg -v error -y -ss "$START" -to "$END" -i "$SOURCE" \
   -vf "fps=$FIELD_RATE,crop=ih*4/3:ih,scale=$WIDTH:$HEIGHT:flags=area,format=gray" -f rawvideo "$WORK/grey.raw"
tools/stream_sound.sh "$SOURCE" "$START" "$END" "$WORK/sound-clean.s16" clean
tools/stream_sound.sh "$SOURCE" "$START" "$END" "$WORK/sound-plain.s16" plain
SCENE_FIELDS=$(( $(wc -c < "$WORK/grey.raw") / FIELD_PIXELS ))
# the gap: black, silent
head -c $((GAP_FIELDS * FIELD_PIXELS)) /dev/zero > "$WORK/gap.raw"
: > "$WORK/gap.s16"
PARTS=""
ORDER=1
FIRST=0
for VERSION in "$@"; do
    NAME=${VERSION%%:*}
    SETTINGS=${VERSION#*:}
    SOUND=clean
    for SETTING in $SETTINGS; do case $SETTING in SOUND=*) SOUND=${SETTING#SOUND=} ;; esac; done
    env LABEL=$ORDER $SETTINGS FIRST_FIELD=$FIRST "$WORK/stream_encode" "$WORK/grey.raw" "$WORK/sound-$SOUND.s16" "$WORK/$NAME.bin" "$WORK/$NAME.raw" > /dev/null
    FIRST=$((FIRST + SCENE_FIELDS))
    LEVELS=fixed DITHER=none FIRST_FIELD=$FIRST "$WORK/stream_encode" "$WORK/gap.raw" "$WORK/gap.s16" "$WORK/gap$ORDER.bin" > /dev/null
    FIRST=$((FIRST + GAP_FIELDS))
    echo "$ORDER: $NAME ($SETTINGS)"
    PARTS="$PARTS $WORK/$NAME.bin $WORK/gap$ORDER.bin"
    ORDER=$((ORDER + 1))
done
python3 tools/stream_join.py "$WORK/AB.BIN" $PARTS
if [ "${SEND:-1}" != 0 ]; then
    PYTHON=${CH559_PY:-$HOME/devel/ch559_tv/venv/bin/python3}
    "$PYTHON" tools/stream_send.py "$WORK/AB.BIN"
fi
