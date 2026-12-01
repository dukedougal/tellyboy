#!/usr/bin/env bash
# flash.sh <firmware.bin>
#
# Flashes a CH559 already sitting in its USB bootloader (0x4348:0x55e0).
# Uses ch55xtool, which needs pyusb. System python3 usually lacks pyusb, so we
# search known-good interpreters. Override with:  CH559_PY=/path/to/python ./flash.sh f.bin
set -uo pipefail

BIN="${1:?usage: flash.sh <firmware.bin>}"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

# Candidate interpreters that may have pyusb + ch55xtool, best first.
CANDIDATES=(
  "${CH559_PY:-}"
  "$HERE/.venv/bin/python3"
  "$HERE/../resources/prior_projects/ch559_tv/venv/bin/python3"
  "python3"
)

PY=""
for c in "${CANDIDATES[@]}"; do
  [ -z "$c" ] && continue
  command -v "$c" >/dev/null 2>&1 || [ -x "$c" ] || continue
  if "$c" -c "import usb.core, ch55xtool" >/dev/null 2>&1; then PY="$c"; break; fi
done

if [ -z "$PY" ]; then
  echo "[flash] No python with pyusb+ch55xtool found." >&2
  echo "[flash] Fix: python3 -m venv .venv && .venv/bin/pip install pyusb ch55xtool  (BUILD.md §4.1), or set CH559_PY=..." >&2
  exit 2
fi

echo "[flash] using: $PY"
echo "[flash] writing: $BIN"
# -f auto-erases first; -r resets into the new firmware (and drops USB, which
# makes ch55xtool throw a benign I/O error on the un-ACKed reset — we detect
# the real success line instead of trusting the exit code).
out="$("$PY" -m ch55xtool -f "$BIN" -r 2>&1)"
echo "$out"
if echo "$out" | grep -qiE 'Flashing chip\. *Done'; then
  echo "[flash] ✅ success (chip erased, written, and reset into firmware)"
  exit 0
fi
echo "[flash] ❌ flashing did not report success — is the board in bootloader mode?" >&2
exit 1
