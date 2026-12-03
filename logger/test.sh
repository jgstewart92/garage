#!/bin/sh
# vbo2dlog checks. `sh test.sh`: build (zero warnings), run every check on the ASan+UBSan build and the release build,
# then run each planted fault's binary and require the checks it targets to FAIL. Exit 0 only if all of that holds.
set -u
cd "$(dirname "$0")" || exit 1
T=build/test
mkdir -p "$T"
CC=${CC:-cc}

if ! timeout 300 make -s all faults >"$T/make.log" 2>&1; then
    echo "FAIL build"
    cat "$T/make.log"
    exit 1
fi
CFLAGS_REL=$(make -s cflags)

# ---- checks: each takes the binary to test; exit 0 = PASS ----

same() { # BIN IN EXPECTED
    "$1" "$2" >"$T/got" 2>"$T/err" && cmp -s "$T/got" "$3"
}
nosubject() { grep -v '^# subject:' "$1"; }

c_basic() { # stdout and the OUT file both match
    same "$1" fixtures/vbo_basic.vbo expected/vbo_basic.dlog.csv || return 1
    rm -f "$T/basic.dlog.csv"
    "$1" fixtures/vbo_basic.vbo "$T/basic.dlog.csv" 2>/dev/null && cmp -s "$T/basic.dlog.csv" expected/vbo_basic.dlog.csv
}
c_crlf() { # CRLF input gives the LF input's output (subject line aside), for VBO and RaceChrono
    "$1" fixtures/vbo_basic_crlf.vbo >"$T/crlf" 2>/dev/null || return 1
    nosubject "$T/crlf" >"$T/a"
    nosubject expected/vbo_basic.dlog.csv >"$T/b"
    cmp -s "$T/a" "$T/b" || return 1
    "$1" fixtures/racechrono_v3_crlf.csv >"$T/crlf" 2>/dev/null || return 1
    nosubject "$T/crlf" >"$T/a"
    nosubject expected/racechrono_v3.dlog.csv >"$T/b"
    cmp -s "$T/a" "$T/b"
}
c_east() { same "$1" fixtures/vbo_east.vbo expected/vbo_east.dlog.csv && grep -q '^0,0,11,-33.44,149.56,' "$T/got"; }
c_rollover() { same "$1" fixtures/vbo_rollover.vbo expected/vbo_rollover.dlog.csv && grep -q '^0.3,' "$T/got"; }
c_unknown() { same "$1" fixtures/vbo_unknown.vbo expected/vbo_unknown.dlog.csv && grep -q '^# note: unmapped: flux' "$T/got"; }
c_trunc() { same "$1" fixtures/vbo_trunc.vbo expected/vbo_trunc.dlog.csv && grep -q 'cut short' "$T/got"; }
c_1hz() { same "$1" fixtures/vbo_1hz.vbo expected/vbo_1hz.dlog.csv && grep -q 'too coarse' "$T/got"; }
c_racechrono() { same "$1" fixtures/racechrono_v3.csv expected/racechrono_v3.dlog.csv; }
c_racebox() { same "$1" fixtures/racebox.csv expected/racebox.dlog.csv; }
c_gpx() { same "$1" fixtures/track_1hz.gpx expected/track_1hz.dlog.csv && grep -q '^# note: GPS rate 1 Hz: too coarse' "$T/got"; }

refuse() { # BIN IN STDERR-PATTERN: exit 1, the message (with its line), and no OUT file left behind
    rm -f "$T/refused.dlog.csv"
    "$1" "$2" "$T/refused.dlog.csv" >/dev/null 2>"$T/err"
    [ $? -eq 1 ] && grep -q -- "$3" "$T/err" && [ ! -e "$T/refused.dlog.csv" ]
}
c_nodata() { refuse "$1" fixtures/vbo_nodata.vbo 'line 24: no data rows'; }
c_backwards() { refuse "$1" fixtures/vbo_backwards.vbo 'line 26: time goes backwards'; }
c_badnum() { refuse "$1" fixtures/vbo_badnum.vbo "line 26: bad number '036.0x0'"; }
c_midshort() { refuse "$1" fixtures/vbo_midshort.vbo 'line 26: 4 columns, expected 10'; }
c_kml() { refuse "$1" fixtures/track.kml 'KML is not read: .*too coarse'; }
c_unknownfmt() { refuse "$1" fixtures/unknown.txt 'unknown format'; }

c_build() { # ARG = fault number or 0: the release flags draw zero warnings
    # shellcheck disable=SC2086
    $CC $CFLAGS_REL -DV2D_FAULT="$1" -c vbo2dlog.c -o "$T/w.o" 2>"$T/w.log" || return 1
    ! grep -q 'warning' "$T/w.log"
}

CHECKS="basic crlf east rollover unknown trunc 1hz racechrono racebox gpx nodata backwards badnum midshort kml unknownfmt"

pass=0
fail=0
row() { # RESULT NAME DETAIL
    printf '%-4s %-12s %s\n' "$1" "$2" "$3"
}

if c_build 0; then pass=$((pass + 1)); row PASS build "zero warnings: $CFLAGS_REL"; else fail=$((fail + 1)); row FAIL build "$(head -3 "$T/w.log")"; fi
for bin in build/vbo2dlog-san build/vbo2dlog; do
    for c in $CHECKS; do
        if "c_$c" "$bin"; then
            pass=$((pass + 1))
            row PASS "$c" "$bin"
        else
            fail=$((fail + 1))
            row FAIL "$c" "$bin: $(head -c 300 "$T/err")"
        fi
    done
done

# ---- planted faults: each must make its target check(s) FAIL ----
# fault:check pairs. Every check above appears at least once.
PLANTED="1:basic 1:east 2:basic 3:rollover 4:unknown 5:trunc 6:crlf 7:racechrono 8:racebox 9:backwards
10:badnum 11:basic 11:gpx 12:1hz 12:gpx 13:nodata 14:midshort 15:kml 16:racechrono 17:build 18:basic 19:unknownfmt"
caught=0
missed=0
for p in $PLANTED; do
    f=${p%%:*}
    c=${p#*:}
    if [ "$c" = build ]; then
        c_build "$f"
        r=$?
    else
        "c_$c" "build/vbo2dlog-f$f" >/dev/null 2>&1
        r=$?
    fi
    if [ $r -ne 0 ]; then
        caught=$((caught + 1))
        row FAIL "$c" "as required on planted fault $f"
    else
        missed=$((missed + 1))
        row PASS "$c" "PROBLEM: planted fault $f was not caught"
    fi
done

echo "vbo2dlog test: $pass PASS, $fail FAIL (build + $(echo $CHECKS | wc -w) checks x 2 builds); planted faults caught $caught of $((caught + missed))"
[ $fail -eq 0 ] && [ $missed -eq 0 ]
