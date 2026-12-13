#!/bin/sh
# stream_movie.sh -- turn any clip ffmpeg reads into STREAM.BIN for apps/videofromusbserver, with a preview, and
# (unless SEND=0) send it to the board over the micro-USB.
#
#   tools/stream_movie.sh SOURCE            (run from targets/ch559; the board running videofromusbserver)
#
# Settings, each an environment variable: START, END (the excerpt, default 00:00:10 .. 00:01:10);
# LEVELS, DITHER, ALTERNATE, SHARPEN, GAMMA, QUANTISE (tools/stream_encode.c); SOUND=clean|plain
# (tools/stream_sound.sh, default clean); SEND=0 to make the files only; CHECK_STICK=diskN (with
# CHECK_NAME, default STREAM1.BIN) to check, after the encode, whether that film on that FAT32 stick is in
# one piece: tools/stick_clip_check.py, through sudo, reading the raw disk only (the stick is never written),
# warns when it is fragmented.
# The picture is cropped to 4:3 from the middle and scaled by area to 320 x 200 (at the 57.6 MHz plan's 28.8 MHz pixel
# pairs a 320 x 200 picture shows at about 4:3 on the set), one frame per board field: 150000/2489 a second, the
# derived NTSC field (tools/ch559_timing.py). The sound is made by tools/stream_sound.sh, at 8,000 Hz. The film is
# TBSTRM02 (stream_format.h), for videofromusbserver and videofromusbstick; its files are MOVIE.BIN and
# movie_preview.mp4 in tmp/videofromusb/320/. FORMAT is 2, the only version (TBSTRM01 was retired 2026-12-09).
set -eu
SOURCE=${1:?usage: tools/stream_movie.sh SOURCE}
START=${START:-00:00:10}
END=${END:-00:01:10}
FIELD_RATE=$(python3 tools/ch559_timing.py --field-rate NTSC)   # 150000/2489, derived by the build
FORMAT=${FORMAT:-2}
export FORMAT                     # tools/stream_sound.sh reads it
case "$FORMAT" in
2) SIZE=320x200 SOUND_RATE=8000 WORK=tmp/videofromusb/320 ;;
*) echo "stream_movie.sh: FORMAT is 2 (TBSTRM02; TBSTRM01 was retired 2026-12-09)" >&2; exit 2 ;;
esac
mkdir -p "$WORK"
cc -O2 -std=c11 -Wall -Wextra -Werror -Wshadow -Wdouble-promotion -Wconversion -Wsign-conversion -Wcast-qual -Wformat=2 -Iapps/videofromusbserver -I../../shared -o "$WORK/stream_encode" tools/stream_encode.c -lm
ffmpeg -v error -y -ss "$START" -to "$END" -i "$SOURCE" \
   -vf "fps=$FIELD_RATE,crop=ih*4/3:ih,scale=${SIZE%x*}:${SIZE#*x}:flags=area,format=gray" -f rawvideo "$WORK/grey.raw"
tools/stream_sound.sh "$SOURCE" "$START" "$END" "$WORK/sound.s16" "${SOUND:-clean}"
"$WORK/stream_encode" "$WORK/grey.raw" "$WORK/sound.s16" "$WORK/MOVIE.BIN" "$WORK/preview.raw"
ffmpeg -v error -y -f rawvideo -pix_fmt gray -s "$SIZE" -r $FIELD_RATE -i "$WORK/preview.raw" \
   -f s16le -ar $SOUND_RATE -ac 1 -i "$WORK/sound.s16" -vf "scale=768:576:flags=neighbor" -c:v libx264 -crf 18 \
   -pix_fmt yuv420p -c:a aac -shortest "$WORK/movie_preview.mp4"
echo "preview: $WORK/movie_preview.mp4"
if [ "${SEND:-1}" != 0 ]; then
    PYTHON=${CH559_PY:-$HOME/devel/ch559_tv/venv/bin/python3}
    "$PYTHON" tools/stream_send.py "$WORK/MOVIE.BIN"
fi
if [ -n "${CHECK_STICK:-}" ]; then
    # the film on the stick, checked for pieces: a warning, never a failure of this script
    sudo python3 tools/stick_clip_check.py "$CHECK_STICK" "${CHECK_NAME:-STREAM1.BIN}" || \
        echo "stream_movie.sh: the stick check reported a problem with ${CHECK_NAME:-STREAM1.BIN} on $CHECK_STICK (above)"
fi
