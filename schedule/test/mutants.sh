#!/bin/sh
# Each mutant breaks one promise; the check must fail on it.
set -eu
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
cd "$root"
mkdir -p build
work=$(mktemp -d "$root/build/mutants.XXXXXX")
trap 'rm -rf -- "$work"' EXIT
flags="-std=c23 -D_GNU_SOURCE -O1 -ffp-contract=off -Wall -Wextra -I. -I${CTG:-../viewer} -I${UI:-../viewer} $(pkg-config --cflags sdl3 freetype2 fontconfig)"
libs="$(pkg-config --libs sdl3 freetype2 fontconfig) -lm"
for m in weekday allday validday reload clamp; do
    case $m in
        weekday) sed 's/return ((z % 7) + 7 + 3) % 7;/return ((z % 7) + 7 + 4) % 7;/' schedule.c > "$work/s.c"; want='weekdays' ;;
        allday) sed 's/h < 0 ? -1 : h \* 60 + mi/h < 0 ? 0 : h * 60 + mi/' schedule.c > "$work/s.c"; want='all-day' ;;
        validday) sed 's/        d > days_in_month(y, m) || !\*field\[2\]/        !*field[2]/' schedule.c > "$work/s.c"; want='bad lines' ;;
        reload) sed 's/if (exists \&\& st.st_mtim.tv_sec == file_time.tv_sec/if (exists \&\& file_size >= 0) return;\n    if (exists \&\& st.st_mtim.tv_sec == file_time.tv_sec/' schedule.c > "$work/s.c"; want='read again' ;;
        clamp) sed 's/SDL_min(d, days_in_month(y, m))/d/' schedule.c > "$work/s.c"; want='short months' ;;
    esac
    if cmp -s schedule.c "$work/s.c"; then echo "mutant $m changed nothing" >&2; exit 1; fi
    ${CC:-cc} $flags -DSCHEDULE_SOURCE="\"$work/s.c\"" test/schedule_test.c "${CTG:-../viewer}/view.c" $libs -o "$work/test"
    if SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software "$work/test" > "$work/log" 2>&1; then echo "mutant $m survived" >&2; exit 1; fi
    grep -q "schedule FAIL.*$want" "$work/log" || { cat "$work/log"; exit 1; }
    echo "caught $m: $(grep 'schedule FAIL' "$work/log")"
done
# The shared pages' checks in headless Firefox, each with its mutants: autocross (cone penalty, heat cycles, change list, psi), and
# the GPS-logger import (the WebAssembly reader against the same source built for this computer, refusals, CAN offset, run export).
python3 -B ../test/autocross_check.py --mutants
make -s -C ../logger build/vbo2dlog
python3 -B ../test/logger_check.py --mutants
# Tables at a phone's 360 px and the palette: no cell past the screen or its table's box, no colour outside the palette, on the
# files and on each planted fault.
python3 -B web/test/browser_check.py --mutants
