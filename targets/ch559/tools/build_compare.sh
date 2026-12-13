#!/bin/sh
# build_compare.sh -- has a change altered any program's binary? The guard for tidying: a rename, a
# comment, a moved definition or a removed dead option must leave every main.bin byte for byte as it was.
#
#   tools/build_compare.sh save      build every program and keep its main.bin (in tmp/build-compare/)
#   tools/build_compare.sh check     build every program again and name each one that fails or differs
#
# Run from targets/ch559. check exits 0 only if every program built and none changed. A program that is
# meant to change is the one to look at on a television; the rest are proved untouched.
set -u
MODE=${1:-}
KEEP=tmp/build-compare
PROGRAMS="$(ls apps)"   # hello is one of them since 2026-12-05 (docs/API.md Part IV)
case "$MODE" in
save)
    rm -rf "$KEEP"; mkdir -p "$KEEP"
    for program in $PROGRAMS; do
        make APP="$program" > "$KEEP/$program.log" 2>&1 || { echo "FAILED $program (see $KEEP/$program.log)"; exit 1; }
        cp "build/$program/main.bin" "$KEEP/$program.bin"; rm -f "$KEEP/$program.log"
    done
    echo "saved $(echo "$PROGRAMS" | wc -w | tr -d ' ') programs" ;;
check)
    [ -d "$KEEP" ] || { echo "nothing saved: run '$0 save' before the change"; exit 2; }
    status=0
    for program in $PROGRAMS; do
        if ! make APP="$program" > "$KEEP/$program.log" 2>&1; then
            echo "FAILED  $program (see $KEEP/$program.log)"; status=1; continue
        fi
        rm -f "$KEEP/$program.log"
        if [ ! -f "$KEEP/$program.bin" ]; then echo "NEW     $program"; status=1
        elif ! cmp -s "build/$program/main.bin" "$KEEP/$program.bin"; then
            echo "CHANGED $program ($(cmp -l "build/$program/main.bin" "$KEEP/$program.bin" 2>/dev/null | wc -l | tr -d ' ') bytes differ)"; status=1
        fi
    done
    [ $status = 0 ] && echo "every program is byte-identical"
    exit $status ;;
*)  echo "usage: $0 save | check"; exit 2 ;;
esac
