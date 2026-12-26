#!/usr/bin/env bash
# Scripted run: tools/dev/run.sh SCRIPT.txt DUMPDIR [host args]. Kills itself after MQ_LIMIT seconds (50).
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; . "$ROOT/tools/dev/env.sh"
B="${MQ3_BUILD:-/c/Users/$USERNAME/AppData/Local/mq3-build}"
SC="$(cygpath -m "$(realpath "$1")")"; mkdir -p "$2"; DD="$(cygpath -m "$(realpath "$2")")"; shift 2
cd "$B" && SNESRECOMP_DUMP_DIR="$DD" SDL_AUDIODRIVER=dummy timeout "${MQ_LIMIT:-50}" ./MagicalQuest3SNESRecomp.exe --no-launcher \
  --rom "$(cygpath -m "$ROOT/Mickey to Donald - Magical Adventure 3 (Japan).sfc")" --script "$SC" "$@"
