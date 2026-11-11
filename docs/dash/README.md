# CM5 dashboard simulation

`sim_dash` is the desktop build of the CM5 dashboard. It reads the node
simulators over ptys, so the same link code runs as on the CM5.

Build (large builds go under `~/tmp/lier-builds`, never `/tmp`):

    cmake -S . -B ~/tmp/lier-builds/dash-sim
    cmake --build ~/tmp/lier-builds/dash-sim -j8

Run everything with one command (needs `vcan0`; `tools/setup-vcan.sh` creates it):

    tools/run-dash-sim.sh                       # window; the terminal is the console
    SHOTS=dir tools/run-dash-sim.sh             # scripted run, PPM screenshots in dir
    FAILTEST=dir tools/run-dash-sim.sh          # kill cooler L, restart it, send a command

`BUILD=<dir>` selects another build directory. The script starts `daly_sim.py`,
`sevcon_sim.py --node both`, `sim_bms_node` and two `sim_cooler_node`s with their
links at `$XDG_RUNTIME_DIR/lier-{bms,cool-l,cool-r}`, and stops all of them on exit.

`sim_dash [--res 1920x720] [--zoom N] --bms PATH --cool-l PATH --cool-r PATH`
A link without a path stays down; a link that disappears is reopened every second.
The mouse is the touch screen: tap a gauge or the centre, long-press the centre.

Console on stdin: `l <cmd>`, `r <cmd>`, `b <cmd>` send a command to cooling L,
cooling R or the BMS node, and print `rc=<n> <text>` when the reply arrives, or
`timeout` after 2 s. For example `l out pump on`. The BMS node has no commands,
so `b <cmd>` answers with an unknown-command code.

`SIM_SCRIPT` keys: `l` / `r` tap left / right, `c` tap centre, `C` long press on the centre.
`SIM_SHOT_DIR` and `SIM_QUIT_MS` work as in the other simulators.
