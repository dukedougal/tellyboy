#!/bin/sh
# stream_sound.sh -- a clip's sound, ready for tools/stream_encode.c: mono, signed 16-bit, at the board's
# rate. Used by tools/stream_movie.sh and tools/stream_ab.sh.
#
#   tools/stream_sound.sh SOURCE START END OUTPUT.s16 [clean|plain]
#
# clean (the default), in order:
#   highpass 80 Hz      the TV's speaker gives nothing below; removing it leaves the 8 bits for what it does
#   loudnorm            EBU R128 to -16 LUFS, true peak -1.5 dB: every clip as loud, using the 8 bits fully
#   aresample           to 7792 Hz with a long Kaiser low-pass (beta 12, 64 taps) cutting at 0.92 of the
#                       new Nyquist (3.58 kHz): nothing above 3.9 kHz is left to fold back as a whistle
#   alimiter            0.9 of full scale: the peaks loudnorm's estimate misses are held, not clipped
#                       (level=disabled: by default it turns its output back up to full scale)
# plain: ffmpeg's default resample to 7792 Hz and nothing else (what the encoder used before 2026-12-02).
# 7792 Hz is ffmpeg's nearest whole rate to the board's 600000/77 (core/ch559_audio_sd.h).
# FORMAT=2 (the environment, as stream_movie.sh passes it): the TBSTRM02 films' 8,000 Hz, the 57.6 MHz plan's rate
# exactly (600000/75), so the cut-off above is 0.92 of 4 kHz (3.68 kHz).
set -eu
SOURCE=$1 START=$2 END=$3 OUTPUT=$4 MODE=${5:-clean}
case "${FORMAT:-2}" in
2) SOUND_RATE=8000 ;;
*) echo "stream_sound.sh: FORMAT is 2 (TBSTRM02; TBSTRM01 was retired 2026-12-09)" >&2; exit 2 ;;
esac
if [ "$MODE" = clean ]; then
    FILTER="highpass=f=80,loudnorm=I=-16:TP=-1.5:LRA=11,aresample=$SOUND_RATE:filter_type=kaiser:kaiser_beta=12:filter_size=64:cutoff=0.92,alimiter=limit=0.9:level=disabled"
else
    FILTER="aresample=$SOUND_RATE"
fi
ffmpeg -v error -y -ss "$START" -to "$END" -i "$SOURCE" -vn -ac 1 -af "$FILTER" -ar $SOUND_RATE -f s16le "$OUTPUT"
