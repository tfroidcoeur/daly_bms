# Dashboard serial link, protocol v1

Link between the CM5 dashboard and each ESP32-S3 node. 115200 8N1, one JSON
object per line ending in `\n` (a trailing `\r` is ignored). A line that does
not parse is dropped, and commands are never retried automatically.

One link per node: CM5 UART0 (GPIO14/15) to BMS, UART2 (GPIO4/5) to cooling L,
UART4 (GPIO12/13) to cooling R. On a node it is UART1: cooling nodes TX GPIO12 / RX GPIO13; BMS firmware TX GPIO2 /
RX GPIO1 (Kconfig `LIER_CM5_LINK_TX_GPIO` / `LIER_CM5_LINK_RX_GPIO`), with RX -1
(TX-only) when `BMS_VICTRON_SEPARATE_BUS=y`.

Constants live in `lib/link/link_proto.h`; the line assembler is
`lib/link/link_line.c`.

## Messages

| Dir | `t` | Fields | When |
|---|---|---|---|
| node to CM5 | `hello` | `v`:1, `node`:`"cool"`/`"bms"`, `side`:`"L"`/`"R"`/`""`, `fw` | at boot, then every 5000 ms |
| node to CM5 | `cfg` | every `cooler_cfg_foreach` key as a string value | after each `hello`, and right after a change |
| node to CM5 | `cool` | `seq`, `src`, `band`, `grace`, `valid`, `motor`, `hs_ok`, `hs`, `pump`, `fan`, `pump_ovr`, `fan_ovr`, `age`, `vage`, `min`, `max`, `n` | every 250 ms |
| node to CM5 | `bms` | `seq`, `s`: the snapshot_json object, unchanged | every 1000 ms |
| node to CM5 | `rep` | `id`, `rc`, `text` (output lines joined with `\n`) | reply to `cmd` |
| CM5 to node | `hb` | `seq` | every 1000 ms |
| CM5 to node | `cmd` | `id`, `line` (a console command, e.g. `out pump on`) | on demand |

## Encoding rules

- Enum fields are lower-case names: `src` ok/waiting/stale/fault/bus_off/cfg_invalid,
  `band` cool/normal/hot/too_hot, `*_ovr` auto/on/off.
- Booleans are 0 or 1. Ages that `cooler_status_t` holds as `UINT32_MAX` are
  written as -1.
- Field order is fixed, as in the table, so tests can compare whole lines.
- Senders never split a line; a line that does not fit behind a pending one is dropped whole.

## Limits and timeouts

- `LINK_LINE_MAX` = `SNAPSHOT_JSON_MAX + 64` = 8256 bytes. A longer line is
  discarded and counted in `link_line_t.dropped`.
- The `bms` line is bounded by listing at most `SNAPSHOT_FAULTS_MAX` (24) faults
  per pack; the rest are counted in the pack's `faults_dropped`. The worst-case
  line (3 packs of 48 cells and 16 temperatures, all fault bits, all warnings)
  is about 7443 bytes (measured), about 646 ms at 115200 baud (10 bits per byte).
- `LINK_LOST_MS` 3000: no line from a node for this long and the CM5 counts
  it as gone.
- `LINK_CMD_TIMEOUT_MS` 2000: a `cmd` without its `rep` is reported as failed.
- Periods: `cool` 250 ms, `bms` 1000 ms, `hello` 5000 ms, `hb` 1000 ms.
- If `hello.v` is not 1, the dashboard ignores everything else from that link
  and shows "LINK VERSION".

## Examples

```
{"t":"hello","v":1,"node":"cool","side":"L","fw":"0.1.0"}
{"t":"cfg","pump_on":"45","fan_on":"60"}
{"t":"cool","seq":42,"src":"ok","band":"normal","grace":0,"valid":1,"motor":55,"hs_ok":1,"hs":48,"pump":1,"fan":0,"pump_ovr":"auto","fan_ovr":"auto","age":120,"vage":-1,"min":20,"max":61,"n":812}
{"t":"bms","seq":7,"s":{"...":"snapshot_json object, see bms/remote-protocol.md"}}
{"t":"rep","id":3,"rc":0,"text":"pump on\nok"}
{"t":"hb","seq":19}
{"t":"cmd","id":3,"line":"out pump on"}
```
