#!/bin/sh
# Build the player on Linux (or WSL): build.sh <SameBoy source> <where to build>
#
# Get SameBoy first and add the hook that the player needs:
#     git clone --depth 1 --branch v1.0.5 https://github.com/LIJI32/SameBoy
#     git -C SameBoy apply <here>/sameboy.patch
set -e
here=$(cd "$(dirname "$0")" && pwd)
sameboy=$(cd "$1" && pwd)
mkdir -p "$2" && cd "$2"
flags="-O2 -std=gnu11 -D_GNU_SOURCE -D_USE_MATH_DEFINES -DGB_INTERNAL -DGB_VERSION=\"1.0.5\" -DGB_COPYRIGHT_YEAR=\"2025\"
       -DGB_DISABLE_DEBUGGER -DGB_DISABLE_REWIND -DGB_DISABLE_CHEATS -DGB_DISABLE_CHEAT_SEARCH -DGB_DISABLE_TIMEKEEPING -I$sameboy -w"
for f in "$sameboy"/Core/*.c; do
    case $(basename "$f") in
        rewind.c|debugger.c|sm83_disassembler.c|symbol_hash.c|cheats.c|cheat_search.c) continue ;;
    esac
    gcc $flags -c "$f" -o "$(basename "$f" .c).o" &
done
gcc -O2 -std=gnu11 -Wall -Wextra -DGB_DISABLE_DEBUGGER -DGB_DISABLE_REWIND -DGB_DISABLE_CHEATS -DGB_DISABLE_CHEAT_SEARCH \
    -DGB_DISABLE_TIMEKEEPING -isystem "$sameboy" -c "$here/machine.c" -o machine.o &
g++ -O2 -std=c++20 -Wall -Wextra -c "$here/play.cpp" -o play.o &
wait
g++ -o play ./*.o -lm
