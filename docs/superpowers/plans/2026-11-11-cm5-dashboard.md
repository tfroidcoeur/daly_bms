# CM5 Dashboard and Node Link Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A CM5 dashboard (LVGL on Linux) built from two cooling gauges, one on
each edge, around a redesigned BMS view in the middle. It talks to the three
nodes over the serial link protocol. The same protocol drives host simulators
of the nodes, which are used for development and tests.

**Architecture:** The link protocol is newline-delimited JSON at 115200 baud.
It lives in a platform-free `lib/link`, with one codec per app: `cooler_link`
in `apps/cooler/core` and `bms_link` in `apps/bms/core`.

- Nodes only write JSON and read flat JSON objects. No JSON library is needed
  on an ESP32.
- The CM5 side, `apps/dash`, also decodes the nested BMS snapshot with cJSON.
- The dashboard runs the existing `alarm_state` itself, so alarms and their
  acknowledgement live on the screen only.
- Host node simulators run the real cores on vcan and speak the link over a
  pty. The dashboard opens a pty and a real UART the same way.

**Tech Stack:** C99, CMake, LVGL 9.5 (SDL on the host, DRM/KMS plus evdev on
the CM5), cJSON 1.7.18 (CM5 side only, FetchContent), POSIX pty/termios,
SocketCAN vcan with tools/sevcon_sim.py and tools/daly_sim.py, and
lib/test/check.h.

**Spec:** docs/architecture.md, sections "CM5 links", "Link protocol
(proposal)", "Fail-safe rules" and "What changes in the code".

## Global Constraints

- The CM5 is optional. No node ever waits for the CM5 or behaves differently
  without it. Node-side link code is fire-and-forget and never blocks the
  control loop.
- Settings live on the node. The CM5 only displays them and changes them
  through commands.
- Every override the CM5 sends expires on the node (`override_ms`, default
  600000). The link adds no "hold" mechanism.
- Alarms show on the CM5 only, and are acknowledged there.
- Link: 115200 8N1, one JSON object per line ending in `\n` (a trailing `\r`
  is ignored). A line that does not parse is dropped, and commands are never
  retried automatically.
- One link per node: CM5 UART0 (GPIO14/15) to BMS, UART2 (GPIO4/5) to
  cooling L, UART4 (GPIO12/13) to cooling R. On a node it is UART1, TX GPIO12
  and RX GPIO13.
- Build directories go under `~/tmp/lier-builds/`, never `/tmp`, which is a
  small tmpfs.
- Keep `apps/*/core` free of LVGL, cJSON and POSIX. The existing `sim`,
  `sim_cooler` and ESP32 builds must keep building and look identical.
- Commits end with:
  `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>` and
  `Claude-Session: https://claude.ai/code/session_013ozj5sDueV8H8J8tcSNWQv`.

**Assumed display: 1920 × 720 landscape**, a 12.3" bar panel. Each 720 × 720
gauge then runs at its designed size, and the BMS column is 480 × 720. The
layout comes from the runtime resolution (`--res WxH`), so a different panel
only changes the arithmetic in `dash_layout`.

## Protocol v1 (the contract, written to docs/dash/link-protocol.md in Task 1)

| Dir | `t` | Fields | When |
|---|---|---|---|
| node→CM5 | `hello` | `v`:1, `node`:`"cool"`/`"bms"`, `side`:`"L"`/`"R"`/`""`, `fw` | at boot, then every 5000 ms |
| node→CM5 | `cfg` | every `cooler_cfg_foreach` key as a string value | after each `hello`, and right after a change |
| node→CM5 | `cool` | `seq`, `src`, `band`, `grace`, `valid`, `motor`, `hs_ok`, `hs`, `pump`, `fan`, `pump_ovr`, `fan_ovr`, `age`, `vage`, `min`, `max`, `n` | every 250 ms |
| node→CM5 | `bms` | `seq`, `s`: the snapshot_json object, unchanged | every 1000 ms |
| node→CM5 | `rep` | `id`, `rc`, `text` (output lines joined with `\n`) | reply to `cmd` |
| CM5→node | `hb` | `seq` | every 1000 ms |
| CM5→node | `cmd` | `id`, `line` (a console command, e.g. `out pump on`) | on demand |

How the fields are written:

- Enum fields are lower-case names: `src` ok/waiting/stale/fault/bus_off/cfg_invalid,
  `band` cool/normal/hot/too_hot, `*_ovr` auto/on/off.
- Booleans are 0 or 1. Ages that `cooler_status_t` holds as `UINT32_MAX` are
  written as -1.
- Field order is fixed, as above, so tests can compare whole lines.

Limits and timeouts:

- `LINK_LINE_MAX` = `SNAPSHOT_JSON_MAX + 64` = 8256 bytes.
- `LINK_LOST_MS` 3000: no line from a node for this long and the CM5 counts
  it as gone.
- `LINK_CMD_TIMEOUT_MS` 2000.
- If `hello.v` is not 1, the dashboard ignores everything else from that link
  and shows "LINK VERSION".

## File Structure

```
lib/link/link_line.[ch]       byte stream → lines (bounded, drops overlong)
lib/link/link_json.[ch]       flat JSON writer + flat-object reader (no deps)
lib/link/link_node.[ch]       node-side session: hb tracking, cmd → cmd_dispatch → rep, hello timing
lib/link/link_proto.h         constants above
lib/host/link_tty.[ch]        open a tty raw at 115200, create a pty with a symlink
lib/tests/test_link.c
apps/cooler/core/cooler_link.[ch]   encode/decode cool + cfg messages
apps/cooler/tests/test_link.c
apps/bms/core/bms_link.[ch]         wrap snapshot in a bms message (encode only)
apps/cooler/port/sim/main_node.c    sim_cooler_node: real cooler core on vcan, link on a pty
apps/bms/port/sim/main_node.c       sim_bms_node: real poller/model on vcan, link on a pty
apps/cooler/ui/*                    refactored to instances (cooler_ui_t)
apps/dash/core/dash_state.[ch]      per-link state, cooling view with link ageing, BMS view selection, input
apps/dash/core/dash_layout.[ch]     zones from resolution
apps/dash/core/bms_decode.[ch]      cJSON snapshot → system_model_t
apps/dash/ui/dash_ui.[ch]           screen: left gauge, BMS centre, right gauge, zone events
apps/dash/ui/bms_centre.c           redesigned colour BMS view (main graph + detail)
apps/dash/port/sim/main_dash.c      sim_dash on SDL
apps/dash/port/linux/main_dash.c    lier-dash on DRM/evdev + lier-dash.service
apps/dash/tests/test_dash.c, test_bms_decode.c, test_dash_ui.c
tools/run-dash-sim.sh               start vcan sims + 3 node sims + sim_dash
docs/dash/link-protocol.md, docs/dash/README.md
```

## Review Focus

1. **A partial line or noise when a link opens.** The tty already holds half a
   line, or a cable is plugged in live. That fragment is dropped and the next
   whole line parses. Tested in Task 1 by `test_line_resync`.
2. **A node is unplugged or reboots while running.** The gauge reaches NO DATA
   within `LINK_LOST_MS`. When the node comes back, its `cfg` (sent with
   `hello`) relayouts the bands. Tested in Task 6 by `test_cool_link_lost`
   and `test_cool_reconnect_cfg`.
3. **A snapshot with packs offline, or all offline.** The tap cycle still goes
   through all four views, an offline pack shows OFFLINE, and nothing reads
   stale numbers. Tested in Task 6 by `test_cycle_with_offline` and in Task 4
   by the round trip of `all-offline.json`.
4. **A tap on a gauge while its alarm is unacknowledged.** It acknowledges the
   alarm and does not open the detail page; a long press on a gauge does
   nothing. Tested in Task 6 by `test_gauge_tap_acks_first`.
5. **The worst-case BMS line.** Three packs of 48 cells with every fault set
   fits in `LINK_LINE_MAX`, and the assembler passes it through whole. Tested
   in Task 4 by `test_bms_worst_case_fits`.

---

### Task 1: Line assembler, protocol constants and the protocol doc

**Files:**
- Create: `lib/link/link_line.h`, `lib/link/link_line.c`, `lib/link/link_proto.h`, `docs/dash/link-protocol.md`
- Create: `lib/tests/test_link.c`
- Modify: `CMakeLists.txt`: add `lib/link/*.c` to `lier_common` with include dir `lib/link`, and add `test_link`
- Modify: `docs/architecture.md`: the "Link protocol (proposal)" section becomes a short summary that links to docs/dash/link-protocol.md

**Interfaces:**
- Produces:
  - `link_proto.h`: `LINK_PROTO_VERSION 1`, `LINK_BAUD 115200`, `LINK_LINE_MAX 8256`, `LINK_COOL_PERIOD_MS 250`, `LINK_BMS_PERIOD_MS 1000`, `LINK_HELLO_PERIOD_MS 5000`, `LINK_HB_PERIOD_MS 1000`, `LINK_LOST_MS 3000`, `LINK_CMD_TIMEOUT_MS 2000`.
  - `typedef struct { char *buf; size_t cap, len; bool overflow; uint32_t dropped; } link_line_t;`
  - `void link_line_init(link_line_t *l, char *buf, size_t cap);`
  - `const char *link_line_feed(link_line_t *l, const uint8_t *data, size_t n, size_t *used);` returns a NUL-terminated line, without its `\r\n`, once one is complete. `*used` says how many bytes were consumed, and the caller loops until `used == n`.
  - `void link_line_reset(link_line_t *l);` drops the partial line, to be called when a link opens.

- [ ] **Step 1: Write the protocol doc.** Put the Protocol v1 table, the encoding rules and the timing from this plan in `docs/dash/link-protocol.md`, with one example line per message type. Run `tools/check-links.py` and expect it to pass.
- [ ] **Step 2: Write the failing tests.**
  - `test_line_basic`: `"a\nb\r\n"` gives `"a"`, then `"b"`.
  - `test_line_split`: `"{\"t\":"` fed first and `"\"hb\"}\n"` second gives one complete line.
  - `test_line_overflow`: `LINK_LINE_MAX + 10` bytes of `x` followed by `\n` gives no line and `dropped == 1`; the next `"ok\n"` gives `"ok"`.
  - `test_line_resync`: after `link_line_reset`, `"lf\"}\n{\"t\":\"hb\"}\n"` gives the fragment line first, which the caller would drop as invalid, then `{"t":"hb"}`.
  - `test_line_empty`: a lone `"\n"` gives no line.
- [ ] **Step 3: Run the tests and see them fail.** `cmake -S . -B ~/tmp/lier-builds/host && cmake --build ~/tmp/lier-builds/host && ctest --test-dir ~/tmp/lier-builds/host -R link` should FAIL to compile, because the link_line symbols do not exist yet.
- [ ] **Step 4: Implement `link_line.c`.**
- [ ] **Step 5: Run the tests and see them pass.** `ctest -R link` should PASS, and so should the whole `ctest`.
- [ ] **Step 6: Commit.** Message: "Add link line assembler and protocol v1 doc".

### Task 2: Flat JSON writer and reader

**Files:**
- Create: `lib/link/link_json.h`, `lib/link/link_json.c`
- Test: `lib/tests/test_link.c` (add to it)

**Interfaces:**
- Produces:
  - `typedef struct { char *buf; size_t cap, len; bool ok; bool first; } lj_writer_t;`
  - `void lj_begin(lj_writer_t *w, char *buf, size_t cap, const char *type);` writes `{"t":"<type>"`.
  - `void lj_int(lj_writer_t *w, const char *key, long long v);`
  - `void lj_str(lj_writer_t *w, const char *key, const char *v);` escapes `"`, `\` and `\n`, and writes any other control character as a space.
  - `void lj_raw(lj_writer_t *w, const char *key, const char *json);` copies `json` verbatim and is used for the snapshot.
  - `size_t lj_end(lj_writer_t *w);` appends `}\n`. It returns the length, or 0 if anything overflowed (`ok == false`).
  - `bool lj_get_str(const char *line, const char *key, char *out, size_t n);` and `bool lj_get_int(const char *line, const char *key, long long *v);` look up top-level keys only. A key that appears inside a nested value is not found at the top level. Both return false on malformed JSON, on a missing key and on the wrong type.
  - `bool lj_type_is(const char *line, const char *type);`

- [ ] **Step 1: Write the failing tests.**
  - `test_lj_roundtrip`: write `t=cmd`, `id=7` and `line="out \"x\"\n"`, then read back `id == 7` and the same string.
  - `test_lj_overflow`: with `cap` 10, `lj_end` returns 0.
  - `test_lj_nested_ignored`: in `{"t":"bms","s":{"seq":5},"seq":9}`, the int `seq` is 9.
  - `test_lj_malformed`: `{"t":"hb"`, `garbage` and `{"t":hb}` all make `lj_type_is(..., "hb")` false.
  - `test_lj_negative`: `age=-1` reads back as -1.
- [ ] **Step 2: Run the tests and see them fail.** `ctest -R link` should FAIL.
- [ ] **Step 3: Implement `link_json.c`.** The reader is a single-pass scanner over the top-level object. It skips nested `{}` and `[]` while respecting strings.
- [ ] **Step 4: Run the tests and see them pass.** `ctest -R link` should PASS.
- [ ] **Step 5: Commit.** Message: "Add flat JSON writer and reader for the link".

### Task 3: Cooling codec and node session

**Files:**
- Create: `apps/cooler/core/cooler_link.h`, `apps/cooler/core/cooler_link.c`, `lib/link/link_node.h`, `lib/link/link_node.c`
- Create: `apps/cooler/tests/test_link.c`. Add it to `test_cooler` in CMakeLists.txt and link `lier_common`.

**Interfaces:**
- Consumes: `lj_*` and `link_proto.h` from Tasks 1–2; `cooler_status_t`, `cooler_cfg_foreach`/`cooler_cfg_put`/`cooler_cfg_validate`; `cooler_cmd_bind`; `cmd_dispatch`.
- Produces:
  - `size_t cooler_link_encode_status(const cooler_status_t *st, uint32_t seq, char *buf, size_t cap);`
  - `size_t cooler_link_encode_cfg(const cooler_cfg_t *cfg, char *buf, size_t cap);`
  - `bool cooler_link_decode_status(const char *line, cooler_status_t *st, uint32_t *seq);` fills every field of the `cool` message. `pump_changed_ms` and `fan_changed_ms` are left at 0.
  - `bool cooler_link_decode_cfg(const char *line, cooler_cfg_t *cfg);` starts from defaults, applies each key with `cooler_cfg_put`, and fails if `cooler_cfg_validate` fails. `cfg` is unchanged on failure.
  - `typedef struct { const cmd_t *cmds; size_t ncmds; const char *node, *side, *fw; uint32_t last_hb_ms, last_hello_ms; bool cm5_seen; void (*write)(void *user, const char *buf, size_t n); void *user; } link_node_t;`
  - `void link_node_init(link_node_t *n, uint32_t now_ms);`
  - `void link_node_on_line(link_node_t *n, const char *line, uint32_t now_ms);` handles `hb`, and handles `cmd` by dispatching `line` and replying with a `rep` that carries the captured print output. Anything else is ignored.
  - `bool link_node_hello_due(link_node_t *n, uint32_t now_ms);` is true on the first call and then every `LINK_HELLO_PERIOD_MS`. It writes the `hello`; the caller then sends its own `cfg`.
  - `bool link_node_cm5_up(const link_node_t *n, uint32_t now_ms);` means an `hb` arrived within `LINK_LOST_MS`. It is for status output only.
  - Command output is captured through a `link_node_print(void *user, const char *s)` that the node passes as `cooler_cmd_ctx_t.print` while a `cmd` runs.

- [ ] **Step 1: Write the failing tests.**
  - `test_status_roundtrip`: a status with `motor_c 63`, `heatsink 45`, `pump_on`, `fan_ovr OVR_ON`, `band BAND_NORMAL` and `valid_age UINT32_MAX` encodes, decodes back to equal fields, and has `"vage":-1` in the line.
  - `test_status_golden`: the encoded line equals a literal string in the fixed field order.
  - `test_cfg_roundtrip`: non-default `fan_on 70` and `cob_id 0x282` survive encode and decode.
  - `test_cfg_invalid_rejected`: a line with `pump_on` below `pump_off` returns false and leaves `cfg` unchanged.
  - `test_node_cmd_reply`: `{"t":"cmd","id":4,"line":"out pump on"}` leads to one `write` of `rep` with `id` 4 and `rc` 0, and the bound cooler's pump override is `OVR_ON`.
  - `test_node_unknown_cmd`: `rc == CMD_UNKNOWN`.
  - `test_node_hello_timing`: `hello_due` is true at t=0, false at 4999 and true at 5000.
  - `test_node_garbage_ignored`: the line `xx` makes no write and no crash.
- [ ] **Step 2: Run the tests and see them fail.** `ctest -R cooler` should FAIL.
- [ ] **Step 3: Implement `cooler_link.c` and `link_node.c`.** Name tables for the enums are static arrays indexed by enum value.
- [ ] **Step 4: Run the tests and see them pass.** `ctest` should PASS for everything.
- [ ] **Step 5: Commit.** Message: "Add cooling link codec and node link session".

### Task 4: BMS message and the CM5 snapshot decoder

**Files:**
- Create: `apps/bms/core/bms_link.h`, `apps/bms/core/bms_link.c`, which go in `BMS_CORE_SOURCES`
- Create: `apps/dash/core/bms_decode.h`, `apps/dash/core/bms_decode.c`, `apps/dash/tests/test_bms_decode.c`
- Modify: `CMakeLists.txt`. FetchContent cJSON `v1.7.18` (`ENABLE_CJSON_TEST OFF`, `BUILD_SHARED_LIBS OFF`). Add library `dash_core` (bms_decode, plus dash_state from Task 6) linked to `bms_core` and `cjson`, and add test `dash_bms_decode` with `FIXTURE_DIR` as in `test_snapshot`.

**Interfaces:**
- Produces:
  - `size_t bms_link_encode(const system_model_t *m, const warning_set_t *w, const snapshot_meta_t *meta, uint32_t seq, char *buf, size_t cap);` writes `{"t":"bms","seq":N,"s":<snapshot>}\n` through `lj_raw`.
  - `bool bms_decode_snapshot(const char *json, system_model_t *m, uint32_t *uptime_s);` takes the bare snapshot object.
  - `bool bms_decode_line(const char *line, system_model_t *m, uint32_t *seq);` takes a whole `bms` message.
  - On success both reset `m` with `bms_model_init` and then fill it. Offline packs get `online = false` and nothing else. `last_seen_ms` is left at 0, because the CM5 tracks freshness per link.

- [ ] **Step 1: Write the failing tests.**
  - `test_fixture_roundtrip_<name>` for normal, offline, weak-cell and all-offline: decode the fixture, run `warnings_evaluate` on the decoded model, and re-encode with the same meta (`req` and `fw` taken from the fixture). The result must equal the fixture byte for byte. If one fails because a warning needs a field the snapshot does not carry, decode `warnings[]` into the `warning_set_t` instead, and note that in bms_decode.h.
  - `test_bms_line`: `bms_link_encode` followed by `bms_decode_line` gives back `seq` and the pack 2 `cell_mv[5]`.
  - `test_bms_worst_case_fits`: three online packs of 48 cells and 16 temperatures, with every alarm byte `0xFF` and all warnings, give `bms_link_encode` > 0 and ≤ `LINK_LINE_MAX`. That line, fed through `link_line_feed` in 100-byte pieces, comes out whole.
  - `test_decode_rejects`: truncated JSON, and `schema` 2, both return false and leave `m` untouched.
- [ ] **Step 2: Run the tests and see them fail.** `ctest -R dash_bms_decode` should FAIL.
- [ ] **Step 3: Implement.** Put `alarms[]` back from the `faults` `pos` values so that `put_faults` emits the same list.
- [ ] **Step 4: Run the tests and see them pass.** `ctest` should PASS.
- [ ] **Step 5: Commit.** Message: "Add BMS link message and CM5 snapshot decoder".

### Task 5: Node simulators on a pty

**Files:**
- Create: `lib/host/link_tty.h`, `lib/host/link_tty.c`
- Create: `apps/cooler/port/sim/main_node.c`, `apps/bms/port/sim/main_node.c`
- Modify: `CMakeLists.txt`, adding `link_tty.c` to `lier_host` and targets `sim_cooler_node` and `sim_bms_node`. These do not need SDL.
- Test: add `test_pty_line` to `lib/tests/test_link.c`

**Interfaces:**
- Produces:
  - `int link_tty_open(const char *path);` opens with `O_RDWR|O_NOCTTY|O_NONBLOCK`, in raw mode at 115200 8N1. It returns an fd or -1.
  - `int link_pty_create(const char *symlink_path);` returns the master fd, raw and non-blocking, and points `symlink_path` at the slave. It replaces a stale symlink but refuses a regular file.
  - `sim_cooler_node <ifname> --link <path> [--side L|R] [--cob-id 0x282]` runs the same loop as `sim_cooler` (cooler core, CAN, stdin console), without LVGL. Every 250 ms it writes `cool`. It writes `hello`+`cfg` when due and also after any console `cfg set`, and feeds received lines to `link_node_on_line`.
  - `sim_bms_node <ifname> --link <path>` runs the poller and model as `sim_headless` does, and writes `bms` every 1000 ms with `req` NULL.
  - Both keep running when nothing is attached to the pty. A failed write (`EAGAIN` or `EIO`) drops that line silently.

- [ ] **Step 1: Write the failing test.** `test_pty_line`: `link_pty_create` at a path under `$XDG_RUNTIME_DIR` (or the build dir), then `link_tty_open` on the symlink. A write of `{"t":"hb","seq":1}\n` to the master can be read on the tty fd and assembled into exactly that line.
- [ ] **Step 2: Run the test and see it fail.** `ctest -R lib` should FAIL.
- [ ] **Step 3: Implement `link_tty.c`.** Use `posix_openpt`, `grantpt`, `unlockpt`, `ptsname` and `cfmakeraw`.
- [ ] **Step 4: Run the test and see it pass.** `ctest -R lib` should PASS.
- [ ] **Step 5: Implement the two `main_node.c` programs**, reusing what the existing sim mains do for the console and the poller loop.
- [ ] **Step 6: Check by hand.** Start a node: `tools/setup-vcan.sh; python3 tools/sevcon_sim.py ... & ~/tmp/lier-builds/host/sim_cooler_node vcan0 --link $XDG_RUNTIME_DIR/lier-cool-l &`. Then `cat $XDG_RUNTIME_DIR/lier-cool-l` shows a `hello`, a `cfg`, and then `cool` lines at 4 Hz. `printf '{"t":"cmd","id":1,"line":"status"}\n' > $XDG_RUNTIME_DIR/lier-cool-l` gives a `rep` with `id` 1. Do the same for `sim_bms_node` with `daly_sim.py`, which gives one `bms` line a second.
- [ ] **Step 7: Commit.** Message: "Add pty link and node simulators for cooling and BMS".

### Task 6: Dashboard state, layout and input (pure C)

**Files:**
- Create: `apps/dash/core/dash_state.h`, `apps/dash/core/dash_state.c`, `apps/dash/core/dash_layout.h`, `apps/dash/core/dash_layout.c`, `apps/dash/tests/test_dash.c`
- Modify: `CMakeLists.txt`, adding the sources to `dash_core` (which also links `cooler_core`) and the test `dash`

**Interfaces:**
- Consumes: `cooler_link_decode_*`, `bms_decode_line`, `lj_type_is`/`lj_get_*`, `alarm_state_*`, `bms_model_summary`.
- Produces:
  - `typedef enum { DASH_LINK_BMS, DASH_LINK_COOL_L, DASH_LINK_COOL_R, DASH_LINK_COUNT } dash_link_id_t;`
  - `typedef enum { DASH_VIEW_BANK, DASH_VIEW_PACK1, DASH_VIEW_PACK2, DASH_VIEW_PACK3, DASH_VIEW_COUNT } dash_view_t;`
  - `typedef enum { DASH_IN_TAP_LEFT, DASH_IN_TAP_RIGHT, DASH_IN_TAP_CENTRE, DASH_IN_LONG_CENTRE } dash_input_t;`
  - `typedef struct { bool up; bool bad_version; uint32_t last_rx_ms; uint32_t lines, dropped; } dash_link_t;`
  - `typedef struct { cooler_cfg_t cfg; bool have_cfg; cooler_status_t st; uint32_t st_rx_ms; alarm_state_t alarm; bool detail; } dash_cool_t;`
  - `typedef struct { dash_link_t link[DASH_LINK_COUNT]; dash_cool_t cool[2]; system_model_t bms; bool have_bms; uint32_t bms_rx_ms; dash_view_t view; bool bms_detail; uint32_t last_input_ms; uint32_t next_cmd_id; } dash_state_t;`
  - `void dash_init(dash_state_t *d, uint32_t now_ms);`
  - `void dash_on_line(dash_state_t *d, dash_link_id_t from, const char *line, uint32_t now_ms);` A `hello` with `v != 1` sets `bad_version`, and while it is set every other message is ignored. A `cool` from a side's link fills that side.
  - `void dash_tick(dash_state_t *d, uint32_t now_ms);` handles link loss. It also builds each side's display status: when the link is lost or the status is older than `cfg.stale_ms`, `src` becomes `SRC_STALE` and `sample_age_ms` grows by the time since receipt. That status goes into `alarm_state_update`. It closes detail views after `DASH_DETAIL_TIMEOUT_MS` (60000) without input.
  - `void dash_input(dash_state_t *d, dash_input_t in, uint32_t now_ms);` handles each input this way:
    - Tap on the centre: the view goes to the next one, BANK→P1→P2→P3→BANK, offline packs included. The detail flag is kept.
    - Long press on the centre: the BMS detail is toggled.
    - Tap on a side: if that side's alarm is up and unacknowledged, `alarm_state_ack`; otherwise that side's detail is toggled.
  - `const cooler_status_t *dash_cool_status(const dash_state_t *d, int side);` returns the aged status that the UI reads.
  - `size_t dash_hb_line(dash_state_t *d, char *buf, size_t cap);` and `size_t dash_cmd_line(dash_state_t *d, const char *cmd, char *buf, size_t cap, uint32_t *id);`
  - `typedef struct { int32_t x, y, w, h; } dash_rect_t;` and `typedef struct { dash_rect_t left, centre, right; } dash_layout_t;`. These are plain ints with no LVGL types, so `dash_core` stays LVGL-free.
  - `dash_layout_t dash_layout(int32_t w, int32_t h);` The gauge side is `min(h, w * 3 / 8)`, the gauges sit flush with the left and right edges, and the centre takes the rest. If the centre would come out under 320 px wide, the gauges shrink until it is 320.

- [ ] **Step 1: Write the failing tests.**
  - `test_layout_1920x720`: left {0,0,720,720}, centre {720,0,480,720}, right {1200,0,720,720}.
  - `test_layout_1280x480`: centre width 320, with the gauges at 480.
  - `test_cycle_views`: four centre taps go BANK→P1→P2→P3→BANK.
  - `test_cycle_with_offline`: with a snapshot where pack 2 is offline, the cycle still visits P2.
  - `test_long_press_detail`: the first long press opens the detail and a second one closes it. A centre tap with the detail open goes to the next pack and keeps the detail open.
  - `test_detail_timeout`: the detail closes at `last_input + 60000`.
  - `test_gauge_tap_acks_first`: with the left side at TOO_HOT and unacknowledged, a tap acknowledges and `detail` stays false; a second tap sets `detail` to true.
  - `test_cool_link_lost`: with no line for 3001 ms, `link[COOL_L].up` is false and the alarm kind is `ALARM_NO_DATA`.
  - `test_cool_reconnect_cfg`: after a loss, `hello` and then `cfg` with `gauge_max 150` give `cool[0].cfg.gauge_max == 150`.
  - `test_bad_version`: `hello` with `v` 2 sets `bad_version`, and a later `cool` is ignored.
  - `test_cmd_ids`: two `dash_cmd_line` calls give ids 1 and 2, and the line parses with `lj_get_str(line,"line")`.
- [ ] **Step 2: Run the tests and see them fail.** `ctest -R dash` should FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run the tests and see them pass.** `ctest` should PASS.
- [ ] **Step 5: Commit.** Message: "Add dashboard state, layout and touch input logic".

### Task 7: Cooler UI as instances in a parent box

**Files:**
- Modify: `apps/cooler/ui/ui_cooler.h`, `ui_cooler.c`, `ui_parts.h`, `gauge.c`, `status_row.c`, `page_detail.c`, `alarm_ui.c`
- Modify: `apps/cooler/port/sim/main_sim.c`, `apps/cooler/port/esp32p4/main/main.c` (call sites only)
- Create: `apps/cooler/tests/test_ui_two.c`, with a CMake target `test_cooler_ui` that is built only when LVGL is available and uses a dummy display with no flush

**Interfaces:**
- Produces:
  - `typedef struct cooler_ui cooler_ui_t;` is opaque and declared in `ui_parts.h`. It holds the state the four parts now keep in file statics, as one struct per part.
  - `cooler_ui_t *ui_cooler_create(lv_obj_t *parent, const cooler_cfg_t *cfg, const char *side_label);` The geometry comes from `lv_obj_get_content_width/height(parent)` and no longer from the display. `side_label` is `"L"`, `"R"` or `NULL` and shows in the status row.
  - `void ui_cooler_update(cooler_ui_t *ui, const ui_model_t *m);`, `ui_tap_t ui_cooler_tap(cooler_ui_t *ui, const ui_model_t *m);`, `bool ui_cooler_detail_shown(const cooler_ui_t *ui);`, `void ui_cooler_show_detail(cooler_ui_t *ui, bool on);` (the dash owns the detail flag).
  - `const char *ui_cooler_value_text(const cooler_ui_t *ui);` returns the big number's current text, for tests.
  - Every part function takes `cooler_ui_t *` as its first argument.

- [ ] **Step 1: Take reference screenshots.** Before any change, run `tools/make-screenshots.sh` (or `SIM_SCRIPT`/`SIM_SHOT_DIR` on `sim_cooler`) and save the PPMs to `~/tmp/lier-builds/shots-before/`.
- [ ] **Step 2: Write the failing test.** `test_two_instances_independent`: two instances on 720×720 children of one 1440×720 dummy display, updated with `motor_c` 63 and 41, give `ui_cooler_value_text` of `"63"` and `"41"`. Tapping A toggles A's detail and leaves B's alone.
- [ ] **Step 3: Run the test and see it fail.** `ctest -R cooler_ui` should FAIL, because `ui_cooler_create` is undefined.
- [ ] **Step 4: Refactor.** Move each file static into its part struct, and replace the display-size reads in `gauge.c:447-449` and the other parts with the parent's content size. The breathing timer gets the instance as its `user_data`.
- [ ] **Step 5: Run the test and see it pass.** `ctest` should PASS.
- [ ] **Step 6: Check for regressions.** The same script into `shots-after/`, compared with `cmp shots-before/*.ppm shots-after/*.ppm`, should match byte for byte. Then `idf.py build` in `apps/cooler/port/esp32p4` should succeed.
- [ ] **Step 7: Commit.** Message: "Make the cooler UI instance-based and parent-sized".

### Task 8: Redesigned BMS centre inside a battery, and the dashboard screen

**Files:**
- Create: `apps/dash/ui/dash_ui.h`, `apps/dash/ui/dash_ui.c`, `apps/dash/ui/bms_battery.h`, `apps/dash/ui/bms_battery.c`, `apps/dash/ui/bms_centre.c`, `apps/dash/tests/test_dash_ui.c`
- Create: `apps/bms/ui/ui_fmt.c`, which takes over `ui_fmt_volts`/`ui_fmt_amps`/`ui_fmt_soc`/`ui_fmt_watts` so they build without the 1-bit pages
- Modify: `CMakeLists.txt` (`dash_ui` library, LVGL only)

**Design.** All of the BMS information sits inside one graphic of an upright battery. It is drawn in colour in the cooler's neon theme (`apps/cooler/ui/ui_theme.h`) and sized to the centre rect. It does not reuse the 1-bit 400×300 pages.

- **The container (`bms_battery.c`):** the battery fills the centre rect, with margins.
  - The body is a rounded rectangle with a thick outline.
  - A terminal cap sits centred on top of the body. It is 30 % of the body width and 4 % of the body height.
  - The whole battery is the centre touch zone.
- **The fill is the SoC:** a translucent fill rises from the bottom of the body to the SoC of the bank or of the selected pack. There is no separate SoC bar.
  - Colour: red below 20 %, amber below 40 %, green otherwise.
  - While charging, the top edge of the fill pulses. It uses the same breathing timer as the gauges.

**Inside the body,** from top to bottom:

- **Title:** "BANK" or "PACK n", plus four dots for the view position.
- **Big SoC % figure.**
- **270° current arc:** it runs from 0 to `UI_GAUGE_MAX_A`, cyan while charging and amber while discharging, with the amps figure in its centre.
- **V and W.**
- **Warnings band** at the bottom of the body: two lines of `warnings_evaluate` output, worst first. It turns red for an alarm.
- **Pack view only:** cell Δ, temperature min/max and MOS state are also shown.

**Offline pack or lost BMS link:** the outline goes dim and dashed, the fill is empty, and the body shows "OFFLINE" or "NO BMS DATA". No stale numbers are shown.

**Detail view (long press),** drawn inside the same battery outline:

- **Pack view:** one vertical bar per cell, `cell_count` of them, scaled with `UI_CELL_MIN_MV`/`UI_CELL_MAX_MV`. The minimum and maximum cells are marked, balancing cells get a dot, and the temperatures go in a row underneath.
- **Bank view:** horizontal lines split the body into three stacked "cells", one per pack. Each has its own SoC fill and shows SoC, V, A, cell Δ and its online state.

**Interfaces:**
- Consumes: `dash_state_t`, `dash_layout`, `dash_cool_status`, `cooler_ui_t` (Task 7).
- Produces:
  - `void dash_ui_create(lv_obj_t *screen, dash_state_t *d, void (*on_input)(dash_input_t in, void *ctx), void *ctx);` builds three full-height zone objects from `dash_layout`. The centre zone sends `LV_EVENT_SHORT_CLICKED` as `TAP_CENTRE` and `LV_EVENT_LONG_PRESSED` as `LONG_CENTRE`; each side zone sends `LV_EVENT_SHORT_CLICKED` as a tap. The indev long-press time is `DASH_LONG_PRESS_MS` (600).
  - `void dash_ui_update(const dash_state_t *d, uint32_t now_ms);` builds a `ui_model_t` for each side from `dash_cool_status`, using `src_label` `"LINK L"`/`"LINK R"` and the bitrate from cfg, and calls `ui_cooler_show_detail` to match `d->cool[i].detail`. A side with `bad_version` set shows "LINK VERSION" in its status row.
  - `const char *dash_ui_centre_title(void);` for tests.
  - `bms_battery_t *bms_battery_create(lv_obj_t *parent);`, `void bms_battery_set_soc(bms_battery_t *b, int soc_x10, bool charging, bool online);`, `lv_obj_t *bms_battery_body(bms_battery_t *b);` (the content area inside the outline) and `int32_t bms_battery_fill_px(const bms_battery_t *b);` (for tests).

- [ ] **Step 1: Write the failing test.** `test_centre_title_follows_view`: on a 1920×720 dummy display, `dash_input(TAP_CENTRE)` followed by `dash_ui_update` makes the title `"PACK 1"`. `test_zone_events`: sending `LV_EVENT_SHORT_CLICKED` to the centre zone object calls `on_input` with `TAP_CENTRE`, and `LV_EVENT_LONG_PRESSED` calls it with `LONG_CENTRE`. `test_battery_fill_tracks_soc`: `soc_x10` 500 fills half the body's content height (±1 px), 0 fills 0 px and 1000 fills all of it. `test_battery_offline_empty`: with `online` false the fill is 0 and the body shows "OFFLINE".
- [ ] **Step 2: Run the test and see it fail.** `ctest -R dash_ui` should FAIL.
- [ ] **Step 3: Implement** `bms_battery.c`, `bms_centre.c` and `dash_ui.c`, and move the `ui_fmt_*` functions into `ui_fmt.c`, adding it to the `sim` target.
- [ ] **Step 4: Run the tests and see them pass.** `ctest` should PASS, and the `sim` screenshots should be unchanged (same `cmp` method as in Task 7).
- [ ] **Step 5: Commit.** Message: "Add dashboard screen with the BMS centre in a battery".

### Task 9: sim_dash, the one-command demo and a scripted end-to-end check

**Files:**
- Create: `apps/dash/port/sim/main_dash.c`, `tools/run-dash-sim.sh`, `docs/dash/README.md`
- Modify: `lib/host/sdl_display.[ch]`: add `lv_indev_t *sim_display_add_pointer(void);`, an LVGL pointer indev fed from SDL mouse button and motion events. The existing click callback is unchanged.
- Modify: `CMakeLists.txt` (target `sim_dash`)

**Interfaces:**
- Consumes: Tasks 5, 6 and 8.
- Produces:
  - `sim_dash [--res 1920x720] [--zoom N] --bms PATH --cool-l PATH --cool-r PATH`. A missing path means that link stays down, which is a legal state.
  - The main loop reads every link fd non-blocking into its `link_line_t`, then calls `dash_on_line`, `dash_tick` and `dash_ui_update`, and writes `dash_hb_line` every 1000 ms.
  - On a read error or `EIO` it reopens the link every 1000 ms.
  - Keys for `SIM_SCRIPT`: `l`/`r` tap left or right, `c` tap centre, `C` long press on the centre. They go straight to `dash_input`.
  - Stdin console: `l <cmd>`, `r <cmd>` and `b <cmd>` send `dash_cmd_line` to that node and print the matching `rep` when it arrives, or "timeout" after `LINK_CMD_TIMEOUT_MS`.
  - `tools/run-dash-sim.sh` sets up vcan if needed and starts:
    - `daly_sim.py`;
    - `sevcon_sim.py` for nodes 1 and 2;
    - `sim_bms_node`;
    - `sim_cooler_node --side L --cob-id 0x281` and `--side R --cob-id 0x282`, with links at `$XDG_RUNTIME_DIR/lier-{bms,cool-l,cool-r}`;
    - `sim_dash`.

    It cleans up all of them on exit. With `SHOTS=dir` it runs `SIM_SCRIPT="4000:c,1500:c,1500:C,1500:C,1500:l"` and `SIM_QUIT_MS=12000`.

- [ ] **Step 1: Add the pointer indev and `sim_dash`.**
- [ ] **Step 2: Run the scripted check.** `SHOTS=~/tmp/lier-builds/dash-shots tools/run-dash-sim.sh` should exit 0. The script writes PPMs, and in them:
  1. Both gauges show live temperatures and the centre says BANK.
  2. The centre says PACK 1.
  3. The centre says PACK 2.
  4. The PACK 2 cell bars are showing.
  5. The detail is closed.
  6. The left gauge's detail page is open.
- [ ] **Step 3: Test failure by hand.** Kill `sim_cooler_node --side L` while the dashboard runs. Within 3 s the left gauge shows NO DATA and the right one is unaffected. Start the node again and the gauge recovers. Then type `l out pump on` into `sim_dash`. A `rep` with rc 0 comes back, and the left status row shows the pump forced on.
- [ ] **Step 4: Commit.** Message: "Add sim_dash and an end-to-end dashboard simulation script".

### Task 10: CM5 Linux port (DRM/KMS + evdev)

**Files:**
- Create: `apps/dash/port/linux/main_dash.c`, `apps/dash/port/linux/lier-dash.service`, `apps/dash/port/linux/lier-dash.conf.example`
- Modify: `tools/lv_conf.h`: add `#ifdef LIER_LV_LINUX` blocks that set `LV_USE_LINUX_DRM 1` and `LV_USE_EVDEV 1`, leaving the defaults alone otherwise. Also `CMakeLists.txt`: `option(DASH_LINUX ...)` builds `lier-dash` and adds `LIER_LV_LINUX` to `lvgl`, which needs `libdrm-dev`.

**Interfaces:**
- Produces: `lier-dash --drm /dev/dri/card1 --touch /dev/input/by-id/<usb-touch> --bms /dev/ttyAMA0 --cool-l /dev/ttyAMA2 --cool-r /dev/ttyAMA4`. It has the same main loop as `sim_dash`; move that loop into `apps/dash/port/dash_loop.c`, which both ports call. The resolution comes from the DRM mode. The systemd unit has `Restart=always`.

- [ ] **Step 1: Move the main loop into `dash_loop.c`** and check that `sim_dash` still passes the Task 9 script.
- [ ] **Step 2: Add the Linux port.** `cmake -S . -B ~/tmp/lier-builds/dash-linux -DDASH_LINUX=ON && cmake --build ~/tmp/lier-builds/dash-linux` should succeed on the host.
- [ ] **Step 3: Check on the CM5,** by hand, on the bench. Enable UART0, UART2 and UART4 in `config.txt`, which goes in docs/dash/README.md. Connect a USB-serial adapter to the host as the node and run `sim_cooler_node --link /dev/ttyUSB0` there. The gauge shows live data, tap and long press work on the touch panel, and pulling the cable gives NO DATA within 3 s.
- [ ] **Step 4: Commit.** Message: "Add the CM5 DRM/evdev dashboard port".

### Task 11: BMS ESP32 node writes the link

**Files:**
- Modify: `apps/bms/port/esp32/main/main.c`. Add a UART1 link task on GPIO12 (TX) and GPIO13 (RX), behind `CONFIG_LIER_CM5_LINK` (default y).
- Modify: `apps/bms/port/esp32/main/Kconfig.projbuild`

**Interfaces:**
- Consumes: `bms_link_encode`, `link_node_*` (no command table yet: `ncmds` 0, so every `cmd` gets a `CMD_UNKNOWN` `rep`).
- Produces: one `bms` line a second, plus `hello`, written by its own low-priority task with a non-blocking `uart_write_bytes` (TX ring buffer 16 kB). If the buffer is full the line is dropped, and the poller never waits.

- [ ] **Step 1: Implement and build.** `idf.py build` should succeed.
- [ ] **Step 2: Check on the bench.** Connect the S3's GPIO12 to the RX of a USB-serial adapter. `sim_dash --bms /dev/ttyUSB0` then shows the real bank. With the adapter unplugged, the screen and the Victron frames carry on unchanged.
- [ ] **Step 3: Commit.** Message: "BMS node: send snapshots on the CM5 link".

The headless `apps/cooler/port/esp32s3` is not in this plan; it gets a plan of its own. It will reuse `cooler_link` and `link_node` exactly as `sim_cooler_node` does.

## Verification (whole plan)

- `cmake -S . -B ~/tmp/lier-builds/host && cmake --build ~/tmp/lier-builds/host && ctest --test-dir ~/tmp/lier-builds/host` passes everything: the old tests plus link, cooler link, dash_bms_decode, dash, cooler_ui and dash_ui.
- The `sim` and `sim_cooler` screenshots are byte-identical to before.
- `idf.py build` succeeds for `apps/bms/port/esp32` and `apps/cooler/port/esp32p4`.
- `SHOTS=... tools/run-dash-sim.sh` passes, and the failure checks by hand from Task 9 behave as written.
