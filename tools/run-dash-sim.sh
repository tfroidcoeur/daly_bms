#!/usr/bin/env bash
#
# One-command CM5 dashboard demo: the Daly and Sevcon simulators on vcan0, the
# BMS and two cooler node simulators on ptys, and sim_dash on top.
#
#   tools/run-dash-sim.sh                    interactive window; stdin is the console
#   SHOTS=dir tools/run-dash-sim.sh          scripted screenshots into dir, then exit
#   FAILTEST=dir tools/run-dash-sim.sh       scripted node-loss / recovery / command check
#
# BUILD is the build directory (default ~/tmp/lier-builds/dash-sim); build it with
#   cmake -S . -B $BUILD && cmake --build $BUILD --target sim_dash sim_bms_node sim_cooler_node
# vcan0 is created with tools/setup-vcan.sh only if it is missing (that needs sudo).
# Everything started here is stopped on exit, Ctrl-C or error.
set -uo pipefail

cd "$(dirname "$0")/.."
ROOT=$PWD
BUILD=${BUILD:-$HOME/tmp/lier-builds/dash-sim}
RT=${XDG_RUNTIME_DIR:-/tmp}
LBMS=$RT/lier-bms LL=$RT/lier-cool-l LR=$RT/lier-cool-r
PY=$ROOT/.venv/bin/python
[ -x "$PY" ] || PY=python3

for b in sim_dash sim_bms_node sim_cooler_node; do
    [ -x "$BUILD/$b" ] || { echo "missing $BUILD/$b (set BUILD, see header)" >&2; exit 2; }
done
ip link show vcan0 >/dev/null 2>&1 || "$ROOT/tools/setup-vcan.sh" vcan0 || exit 2

PIDS=()
WORK=$(mktemp -d "${TMPDIR:-$HOME/tmp}/dash-sim.XXXXXX" 2>/dev/null || mktemp -d)
cleanup() {
    trap - EXIT INT TERM
    local p
    for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null; done
    for p in "${PIDS[@]}"; do wait "$p" 2>/dev/null; done
    rm -f "$LBMS" "$LL" "$LR"
    rm -rf "$WORK"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

bg() { "$@" </dev/null >>"$WORK/nodes.log" 2>&1 & PIDS+=($!); LASTPID=$!; }
start_cooler() {   # side link cob
    "$BUILD/sim_cooler_node" vcan0 --link "$2" --side "$1" --cob-id "$3" </dev/null \
        >>"$WORK/nodes.log" 2>&1 &
    PIDS+=($!); LASTPID=$!
}

bg "$PY" tools/daly_sim.py -i vcan0
bg "$PY" tools/sevcon_sim.py -i vcan0 --node both
bg "$BUILD/sim_bms_node" vcan0 --link "$LBMS"
start_cooler L "$LL" 0x281; PL=$LASTPID
start_cooler R "$LR" 0x282
for ((i = 0; i < 100; i++)); do
    [ -e "$LBMS" ] && [ -e "$LL" ] && [ -e "$LR" ] && break
    sleep 0.05
done
[ -e "$LBMS" ] && [ -e "$LL" ] && [ -e "$LR" ] || { echo "node links did not appear" >&2; exit 1; }
DASH=("$BUILD/sim_dash" --bms "$LBMS" --cool-l "$LL" --cool-r "$LR")

if [ -n "${SHOTS:-}" ]; then
    mkdir -p "$SHOTS" && rm -f "$SHOTS"/*.ppm
    SIM_SCRIPT="4000:c,1500:c,1500:C,1500:C,1500:l" SIM_SHOT_DIR=$SHOTS SIM_QUIT_MS=12000 \
        "${DASH[@]}" </dev/null &
    DP=$!; PIDS+=($DP)
    wait "$DP"          # waiting in the background keeps the traps responsive
    rc=$?
    [ $rc -eq 0 ] || { echo "sim_dash exited with $rc" >&2; exit $rc; }
    n=$(ls "$SHOTS"/*.ppm 2>/dev/null | wc -l)
    [ "$n" -eq 6 ] || { echo "expected 6 screenshots, found $n" >&2; exit 1; }
    exit 0
fi

if [ -n "${FAILTEST:-}" ]; then
    D=$FAILTEST
    mkdir -p "$D" && rm -f "$D"/*.ppm
    mkfifo "$WORK/in"
    exec 3<>"$WORK/in"      # keeps the console open without EOF
    # steps (each timed from the previous): baseline, 2.5 s after the kill,
    # after the restart, after the pump command; then the final shot.
    SIM_SCRIPT="5000:x,2500:x,6000:x,2500:x" SIM_SHOT_DIR=$D SIM_QUIT_MS=60000 \
        "${DASH[@]}" <&3 >"$WORK/dash.out" 2>&1 &
    DP=$!; PIDS+=($DP)
    waitfor() { # pattern timeout_s
        local i
        for ((i = 0; i < $2 * 20; i++)); do
            grep -q "$1" "$WORK/dash.out" && return 0
            kill -0 "$DP" 2>/dev/null || return 1
            sleep 0.05
        done
        return 1
    }
    fail() { echo "FAIL: $1" >&2; cat "$WORK/dash.out" >&2; exit 1; }

    waitfor '00-bank.ppm' 15 || fail "no baseline shot"
    kill -KILL "$PL"; wait "$PL" 2>/dev/null
    echo "killed cooler L"
    waitfor '01-bank.ppm' 6 || fail "no shot after kill"
    start_cooler L "$LL" 0x281; PL=$LASTPID
    echo "restarted cooler L"
    waitfor '02-bank.ppm' 12 || fail "no shot after restart"
    echo "l out pump on" >&3
    waitfor '^rc=' 5 || fail "no rep for 'l out pump on'"
    grep '^rc=' "$WORK/dash.out"
    grep -q '^rc=0 ' "$WORK/dash.out" || fail "rc is not 0"
    waitfor '03-bank.ppm' 8 || fail "no shot after command"
    kill -INT "$DP"; wait "$DP" 2>/dev/null
    cat "$WORK/dash.out"
    n=$(ls "$D"/*.ppm 2>/dev/null | wc -l)
    [ "$n" -eq 4 ] || fail "expected 4 screenshots, found $n"
    echo "shots in $D"
    exit 0
fi

echo "console: l|r|b <cmd>   e.g. 'l out pump on'; Ctrl-C quits"
"${DASH[@]}" <&0 &
DP=$!; PIDS+=($DP)
wait "$DP"
