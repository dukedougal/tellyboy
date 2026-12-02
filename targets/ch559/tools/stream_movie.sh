#!/bin/sh
# stream_movie.sh -- turn any clip ffmpeg reads into STREAM.BIN for apps/videofromusbserver, with a preview, and
# (unless SEND=0) send it to the board over the micro-USB.
#
#   tools/stream_movie.sh SOURCE            (run from targets/ch559; the board running videofromusbserver)
#
# Settings, each an environment variable: START, END (the excerpt, default 00:00:10 .. 00:01:10);
# LEVELS, DITHER, ALTERNATE, SHARPEN, GAMMA, QUANTISE (tools/stream_encode.c); SOUND=clean|plain
# (tools/stream_sound.sh, default clean); SEND=0 to make the files only.
# The picture is cropped to 4:3 from the middle and scaled by area to 256 x 192, one frame per board
# field: 150000/2489 a second = 24 MHz / (1520 bits x 262 lines), `make timing`. The sound is made by
# tools/stream_sound.sh.
set -eu
SOURCE=${1:?usage: tools/stream_movie.sh SOURCE}
START=${START:-00:00:10}
END=${END:-00:01:10}
FIELD_RATE=150000/2489
SOUND_RATE=7792
WORK=tmp/videofromusb
mkdir -p "$WORK"
cc -O2 -std=c11 -Wall -Wextra -Werror -Wshadow -Wdouble-promotion -Wconversion -Wsign-conversion -Wcast-qual -Wformat=2 -Iapps/videofromusbserver -I../../shared -o "$WORK/stream_encode" tools/stream_encode.c -lm
ffmpeg -v error -y -ss "$START" -to "$END" -i "$SOURCE" \
   -vf "fps=$FIELD_RATE,crop=ih*4/3:ih,scale=256:192:flags=area,format=gray" -f rawvideo "$WORK/grey.raw"
tools/stream_sound.sh "$SOURCE" "$START" "$END" "$WORK/sound.s16" "${SOUND:-clean}"
"$WORK/stream_encode" "$WORK/grey.raw" "$WORK/sound.s16" "$WORK/MOVIE.BIN" "$WORK/preview.raw"
ffmpeg -v error -y -f rawvideo -pix_fmt gray -s 256x192 -r $FIELD_RATE -i "$WORK/preview.raw" \
   -f s16le -ar $SOUND_RATE -ac 1 -i "$WORK/sound.s16" -vf "scale=768:576:flags=neighbor" -c:v libx264 -crf 18 \
   -pix_fmt yuv420p -c:a aac -shortest "$WORK/movie_preview.mp4"
echo "preview: $WORK/movie_preview.mp4"
if [ "${SEND:-1}" != 0 ]; then
    PYTHON=${CH559_PY:-$HOME/devel/ch559_tv/venv/bin/python3}
    "$PYTHON" tools/stream_send.py "$WORK/MOVIE.BIN"
fi
