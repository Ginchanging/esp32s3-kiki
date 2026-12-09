# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

Firmware for an ESP32-S3 N16R8 desk dashboard on the SYSU campus Wi-Fi (WPA2-Enterprise PEAP), starring **Kiki**, an original pixel cat. The seven outer LVGL pages are Kiki's room, GitHub Actions, servers, Tools, mailbox, Mi Home (米家), and overhead flights. Tools is a non-scrolling 2x4 grid: pomodoro, iCloud agenda, LD2402 desk time, Apple Health, arcade, status sign, music (Now Playing) and Wi-Fi. The Wi-Fi tool has a Spectrum subview. A swipe down on the room opens an iPhone-style control center (Now Playing, screen brightness, extension speaker volume, global mute, Focus: quiet / sleep / status sign). The UI is bilingual (zh/en).

The 2.8" ILI9341V + FT6336G screen is wired and driven by `main/app_lcd.c`:
- `./esp.sh mirror` still streams the same frames to a Mac window; clicks there become touches alongside the real touch panel.
- `sim/` runs the same UI code on macOS with fixture data.

Also in this repo:
- `server/` holds the hub/agent backend running on three servers.
- `README.md` (Chinese) is the user-facing manual and has the wiring table for the screen.

## Commands

Everything goes through `./esp.sh`. ESP-IDF v6.1 must be at `~/esp/esp-idf-v6.1`; the script sources `export.sh` itself.

```sh
./esp.sh build                  # firmware (idf.py build); check size with: idf.py size (two 6 MiB OTA slots)
./esp.sh flash                  # ALWAYS this, never `idf.py flash` (see invariants)
./esp.sh ota [status|cancel|rollback]  # build/publish via esp-hub SSH; device pulls over pinned HTTPS
./esp.sh status | dash          # campus Wi-Fi status / dashboard status (heap, MQTT, last fetch, reset reason)
./esp.sh devlog [hours] [--all] # hub-side board timeline: boots with reset reasons, outages (device_log.jsonl)
./esp.sh monitor                # serial log; decodes @sysu muse/agent lines
./esp.sh mirror [--shot f.ppm --wait 4 --cmd "CAT react 1"]   # real-board frames (window or one-shot capture)
./esp.sh cat act 4|react 1|look fish|night on|time 3|pomo|auto  # force Kiki's state on the board
./esp.sh agent done|attention|error [text]   # inject an AI-agent push locally
./esp.sh lang zh|en · demo gh_failed|off · muse "文字" · led 48|38|off · mi lamp on|off|bri 60
./esp.sh knob cw|ccw [n]|hold cw [n]|press|long|rev   # EC11 knob stand-in (same queue as the real knob)
./esp.sh lcd [inv|rgb|mx|my|tmx|tmy|txy|bl N|mhz N|reset]   # screen status / per-module fixes (NVS dash/lcd_*)
./esp.sh wifips on|off          # Wi-Fi modem-sleep; default off because its current pulses flickered the backlight when the screen ran on 3V3
./esp.sh spectrum [on|off]      # latest passive survey; on surveys for 60 s
./esp.sh sit [status|on|off|range 120|demo]   # LD2402 desk presence and Kiki's stretch reminder
./esp.sh cat diary [week]       # write Kiki's diary / weekly report now
./esp.sh sign dnd|onair|brb|sleep|off|custom "文字" · wheel "a,b,c"|reset · music "歌名" "歌手"|off · cover demo|off · ext sfx 1..7
./esp.sh vol 0..100|mute|unmute · cc open|close   # speaker volume (50 = original) / control center
./esp.sh focus quiet|sleep|off · sleep 02:00-06:00|off   # 勿扰 / 睡眠 (screen off) and the daily sleep window
./esp.sh clock on|off|next|prev|0..6                     # full-screen clock mode (Focus > Clock, 7 styles)
python3 scripts/now_playing.py [--once] [--dry-run] [--no-cover] [--save-cover c.rgb565]   # Mac Now Playing -> Bemfa kikimusic (+ covers via the hub); UID remembered in server/secrets/bemfa_uid
./esp.sh music-agent install|status|log|restart|uninstall   # the same as a LaunchAgent at login (copies into ~/Library/Application Support/KikiNowPlaying; UID via a macOS dialog)
./esp.sh songs add|preview|list|rm   # import FLAC tags and embedded art, convert, and manage the private hub library
./esp.sh play [1..8|toggle|pause|resume|next|prev|stop|lib]   # records on the extension speaker

./esp.sh sim [fixtures/x.json]  # simulator window (keys listed at top of sim/main.c)
./esp.sh sim fixtures/23_sit.json --tool sit   # radar view with synthetic readings
./esp.sh sim --spectrum         # Wi-Fi spectrum with a synthetic campus scene
./esp.sh shots                  # all simulator screenshots + shots/sheet_*.png contact sheets
./build-sim/dash_sim --shot out.bmp --fixture fixtures/1_ok.json --page 2 --lang en \
    [--act N] [--react N] [--agent done] [--night] [--muse "…"] [--ms 300] [--tool arcade|sign|music] \
    [--music "歌名 - 歌手"|JSON] [--cover demo|c.rgb565] [--sign dnd|onair|brb|sleep|custom:<text>] \
    [--player demo|playing:N|paused:N|loading:N|empty|none|old] \
    [--diary day|week] [--knob click|long|turn:N|hold:N] [--swipe "x0,y0,x1,y1;tap:x,y,n"] \
    [--cc] [--volume N] [--muted] [--brightness N] [--no-speaker] \
    [--focus quiet|sleep] [--sleep-window HH:MM-HH:MM] [--clock 0..6]   # one screenshot (BMP; `sips -s format png` it)
cmake -S sim -B build-sim -G Ninja && cmake --build build-sim                # first sim build

./scripts/gen_fonts.sh          # REQUIRED after adding any Chinese text (see Fonts)
python3 scripts/cat_art.py --sheet shots/cat_sheet.png && python3 scripts/gen_sprites.py   # after editing Kiki's art
cd server && ./deploy.sh hub|gcp|codex|all|ha   # backend (SSH aliases esp-hub, gcp-isbf, aliyun-codex); ha = Home Assistant
hardware/carrier/build.sh       # carrier PCB for both boards (KiCad 10): place, route, DRC, JLCPCB Gerbers in hardware/carrier/out/
```

Flight tests: `python3 -m unittest discover -s server -p 'test_*.py'` and `ctest --test-dir build-sim --output-on-failure` after a simulator build. To verify UI changes:
- Run `./esp.sh shots` and look at the PNG sheets.
- On hardware, flash, then check with `./esp.sh mirror --shot` and `./esp.sh dash`.

## Architecture

**Shared UI and model, two targets.**
- `components/dash_model` (pure C plus cJSON) and `components/dash_ui` (pure LVGL) compile unchanged into both the firmware and `sim/`. Never include ESP-IDF headers in them.
- Both builds use the vendored LVGL 9.6.0 (`third_party/lvgl`) and one config, `third_party/lv_conf.h`:
  - The firmware build defines `LV_KCONFIG_IGNORE`, so LVGL's Kconfig is never used.
  - `DASH_LV_SIM` switches SDL on only for the simulator.
  - `app_ui.c` `#error`s if the wrong lv_conf is picked up.
- Each component's CMakeLists has an `if(ESP_PLATFORM) idf_component_register … else() add_library …` split.
- `set(COMPONENTS main)` trims the build, so `main` must list every component it needs.

**Firmware tasks (`main/`).**

| Task | Where | Job |
|---|---|---|
| campus | `components/campus_net` (derived from the original `campus.c`) | PEAP connect, backoff retry, SNTP, the `@sysu` USB-serial command protocol. Extra commands go through the `on_command` hook into `main/app_cmd.c` |
| ui | `app_ui.c` + `app_lcd.c` | The **only** task that touches LVGL and the panel. ILI9341 over SPI2 (40 MHz DMA, byte-swapped in place; the DMA-done ISR only gives a semaphore that `flush_wait_cb` takes), FT6336 polled over I2C, LEDC backlight on GPIO7. Also mirror streaming (`@F` RLE+base64 lines over USB) and a touch queue fed by `TOUCH`. Falls back to headless if SPI init fails |
| fetch | `app_fetch.c` | Every 30 s, HTTPS GET of the hub's `/api/device/status`, with the hub cert pinned (`main/certs/hub.pem`). Also sends Mi Home taps (`app_request_mi`) as `POST /api/device/mi`, and downloads the Now Playing cover the song names (`fetch_cover`). All small hub requests (`app_hub_json`) share one kept-alive TLS connection; only a reused connection that fails before any reply byte is retried, once. `app_fetch_wake()` ends the 500 ms idle wait for Mi taps, agenda days, Actions jobs and records. Status and flight replies are parsed into a PSRAM copy outside the state mutex; `dash_model_commit_hub()` then copies the hub fields in |
| (mqtt) | `app_muse.c` | Not a task of ours: the fetch loop calls `app_muse_poll()` on every online pass, which starts the esp-mqtt client once storage is ready and restarts it when the UID changes; the client reconnects in its own task. Bemfa MQTT over TLS 9503. Topics `musealert` (Muse), `iPhone` (plain-text phone notifications), and `agentalert` (AI-agent pushes from github.com/Ginchanging/agent-bemfa-notify), plus `kikimusic` (Now Playing, state only). Per-topic replay dedupe, because Bemfa resends the last message on subscribe |
| led | `app_led.c` | Onboard WS2812 via RMT + common-cathode KY-016 (R/G/B = GPIO4/5/6) via LEDC timer 1, channels 1/2/3; backlight keeps timer/channel 0. Rules are shared: `dash_led_pattern()` / `dash_led_color_ex()` in dash_model. The pattern is decided under the state mutex without copying the state; the task runs at priority 5, above the UI on core 1, so a render cannot stretch that hold |
| knob | `app_knob.c` | EC11 on GPIO 1/2/42: PCNT quadrature + polled button → `app_knob_push()` queue (the `KNOB` command feeds the same queue) → UI task → `dash_ui_knob()`. A single click acts at once on the room, control center, clock and arcade (`knob_click_immediate()`, user's choice); elsewhere it waits 350 ms because three clicks go home |
| sensor | `app_sensor.c` + `sht3x.c` | SHT3x single-shot read every 5 s on its own I2C controller, SDA GPIO13 / SCL GPIO14 (user-confirmed 2026-11-16), VCC 3V3. Touch stays on GPIO15/16. Probe 0x44/0x45; validate both CRCs; invalidate after 3 failed samples and retry. Updates existing `sensor_valid` / `temp_c` / `humidity` under the state mutex, never LVGL |
| sit | `app_sit.c` + `dash_sit.c` | HLK-LD2402 J2 `T` to GPIO21 (UART1 RX only). Auto-probes 115200/921600 text reports. The local monotonic desk timer starts within `sit_range` and then accepts readings up to 4/3 of it (`dash_sit_hold_cm`), because the radar's distance for a still person drifts outwards. It counts from the first in-range report to the latest seated one. Ten seconds without a seated reading shows away (display only). A stay ends only after 60 s (`DASH_SIT_LEAVE_MS`) without one, whatever the cause: left, OFF, a silent radar or link. Relayed sample gaps and extension restarts never reset it, and `EXT STATUS` counts them as `radar_gaps`. Only `dash/sit_en` and `dash/sit_range` live in NVS. After one hour, the UI consumes the once-per-stay reminder on an in-range report when higher-priority notices are clear. `SIT demo` / `--sit-demo` play the labelled A stretch without changing the session |

- Performance counters (`app_perf.c`): hub requests, new TLS connections, stale-connection retries, request times and the longest state-mutex hold with its task. The UI task prints a one-minute `dash: perf` line beside `dash: ui`; `./esp.sh dash` shows the totals. The 2026-12-08 baseline (per-request connections) is in `shots/perf/`.
- Boot history (`app_boot.c`): each boot's reset reason is counted in NVS `dash/boot_stats` once storage is ready (the fetch loop calls it even offline) and sent as `X-Dash-Boot` on status polls. The hub's `DeviceLog` appends boots, offline (no poll for 120 s)/online transitions and 10-minute samples to `/var/lib/esp-dash/device_log.jsonl` (0600, trimmed at 1 MiB); `./esp.sh devlog` prints it. Added after the 2026-12 main board died with no record of why.
- State lives in `app_state.c`: one `dash_state_t` behind a mutex (`app_lock`/`app_unlock`). The state and the fetch task's HTTPS response buffer prefer PSRAM, with an internal-heap fallback. If both heaps fail to provide the buffer, fetch retries allocation every 30 s while online.
- Other tasks request UI work through flags the UI task polls (lang, `CAT`, mirror, dirty). They never call LVGL.
- The UI writes night/pomodoro status back into the state so the LED task can follow it.
- The Tools tile has eight child views and one shared back button; desk time, Wi-Fi, arcade, sign and music are created only while open (`lazy_tools` in `dash_ui.c`). In the arcade the back button first leaves a game for the arcade menu (`dash_arcade_ui_back()`). The desk-time view allocates its readout while open. The UI task reads its radar snapshot under the same mutex as the serial diagnostics. Simulator desk-time snapshots live in fixture _sim.sit.
- SHT3x temperature/humidity appears in the existing home-page environment label. The main-board sensor runs on either Wi-Fi route. A valid local reading takes precedence over fresh extension readings. `./esp.sh dash` includes sensor source, freshness, errors and KY-016 PWM diagnostics. `LED 48|38|off` still configures only the onboard WS2812; the external KY-016 follows the same shared light rules independently.
- Hardware validation 2026-11-16: OTA completed with boot verification; the user confirmed live temperature/humidity numbers on the home page and normal touch. KY-016 physical colours have not yet been visually verified.

**Data.**
- The hub answers the board's device-token requests over HTTP/1.1 keep-alive (65 s idle); every other client, and any request whose body was not read, gets `Connection: close`. `ota.py` rewrites its state on a check only when something besides `seen` changed or `seen` is 10 minutes old.
- `dash_model_parse()` reads the hub JSON. The schema and the server side are in `server/dashd.py`:
  - `hub` mode on 8.138.182.186 polls GitHub and its contributions page, and aggregates `cpu_hist`.
  - `agent` mode on the other two servers pushes metrics to the hub.
- The `fixtures/*.json` files serve three purposes:
  - simulator input, plus an optional `_sim` section for device-side state;
  - firmware demo data, embedded via `EMBED_TXTFILES` and used by the `DEMO` command;
  - test cases for `shots.sh`.
- Mailbox messages (`dash_muse_msg_t`) carry a source (iPhone / Muse / Claude / Codex / Mi Home / Kiki) and a kind (info / done / attention / error).
- **Kiki's diary.** At 23:00 (`dash_diary_due()`, weekly on Sundays) the UI task composes `dash_ui_diary_msg()` and pushes it to the mailbox.
  - Inputs: the hub's `days` (7 days of ci_ok/ci_fail/wash/down/commits) and the device's pomodoro ring.
  - The hub keeps `days` in `Ledger` (`/var/lib/esp-dash/ledger.json`, systemd `StateDirectory`), counting from `add_event()`.
  - The device keeps the pomodoro ring in NVS `dash/pomo_wk` (blob), plus `dash/diary_day`.

**Mi Home (米家).**
- Mi Home has no personal API. The only official route is Xiaomi's Home Assistant integration, so the hub runs HA in Docker on `127.0.0.1:8123` only (`server/homeassistant/`, deployed with `./deploy.sh ha`, image and integration versions pinned).
- First-install HA bootstrap uses bridge networking with only a loopback port publication. Host networking is enabled only after the admin API confirms a stable loopback HTTP configuration; failed setup retains the isolated bootstrap.
- `dashd.py` (`MiHome` class) polls the entities listed in `server/mihome.json` through HA's REST API, using the long-lived token in `/etc/esp-dash/ha_token` (written by `server/set_ha_token.sh`). It stays stdlib-only.
- The hub JSON gains a `mihome` section. The washer card shows an expected finish time (`eta`, epoch s), not a countdown: the washer reports its time left only now and then, so the hub dates the last report (HA `last_changed`) and adds the minutes. A washer going from running to done becomes a hub event `mi_done` (subject = device id). The UI task turns that event into a mailbox message via `dash_ui_mi_event_msg()`.
- Lamp taps flow `dash_ui_set_mi_cb` → `app_request_mi` → fetch task POST. The reply's `mihome` object is parsed with `dash_model_parse_mihome()`.
- `gen_fonts.sh` also scans `server/mihome.json`, so the Chinese device names get into zh12/zh20.
- Kinds: lamp, switch, washer, dispenser (state/temp/tds/filters), scale.
- **The scale never sends its weight to the device.** The S400 only exposes event entities. `MiHome.track_weighing()` stores absolute kg in `/var/lib/esp-dash/scale.json`, and the hub JSON carries relative values only (`d_last`, `d_30`, `hist`, in 0.1 kg). Never log weights.

**Kiki** (`components/dash_ui/dash_cat.c`).
- **Art workflow (user preference):** always look up online pose/animation references before drawing art. Produce viewable drafts with actual clickable PNG/GIF file links, wait for the user's selection, then integrate. Tool-internal image output alone has repeatedly been invisible in this client. The pet (knob/touch) reaction is a seated head-tilt smile with a floating heart (`body_pet_*`, `prop_heart_up`); the user rejected lying-down belly-rub versions (the noisy native side-flop grids and a chibi flop) and kept the bubble text. Tilted heads move each facial feature but keep eye/mouth pixel patterns upright.
- Layer priority: reaction > mood > pomodoro > routine.
  - Reactions come from hub events and agent pushes.
  - Moods come from system health.
  - The routine is a schedule table in `components/dash_model/dash_schedule.c`, in UTC+8.
- Looks are layer stacks composited at 4× into a 128×128 ARGB buffer shown by an `lv_image` (`dash_pix.c`). `dash_pix_commit_changed()` compares each frame with a PSRAM shadow copy and redraws only the bounding box of the changed pixels.
- Art source of truth: `scripts/cat_art.py`, which writes `assets/cat/*.txt` and the `LOOKS` table. `components/dash_ui/sprites/dash_sprites.c` is **generated**; don't edit it.
- The user rejected a white muzzle patch, so `MUZZLE="none"` stays.
- Coding/pomodoro-focus looks use `side_*` layers: Kiki in 3/4 view turned toward a laptop whose screen faces Kiki (the user rejected a laptop seen from behind, and a strict profile looked ugly). The face is baked into `side_body`, so mood faces don't swap there; `compose()` shifts mood props left for these looks. The Muse sign is held at the chest by both paws.
- Lying looks (rest, nap/sleep, sunbathe) are a big-head loaf: the unchanged seated head at `LOAF` = seated + (-4, +5), so `compose()` shifts mood faces and props by exactly that. The user rejected the earlier small-head, long-body lying poses as clashing with Kiki's style. The idle play-bow stretch was removed at the user's request; the desk-break stretch (`break stretch`) is separate and stays. The paw-licking groom pose (it read as tail-licking) was removed too (2026-12-08): no 22:50 wash-up slot (free time runs to 23:30 sleep) and no groom gesture; its idle slots stay quiet so the rest of the timeline is unchanged.
- The window rear view's tail leaves the base of the spine, lies on the floor toward the viewer and curls up on the left; the flick frame only lifts its tip. The user rejected a front-view tail curling up beside the body.

**Overhead flights.** `FlightRadar` in `server/dashd.py` polls adsb.fi at 10 s and enriches
reference routes on a separate worker via adsbdb. `/api/device/flights` uses the existing device
token and stays below 8 KiB. The optional `flights.json` credential comes from ignored
`server/secrets/flights.json`; coordinates explicitly declare WGS84/GCJ02/BD09. Upstream `now`
is milliseconds; the shared model uses UTC seconds/metres and separate freshness/failure state.
`dash_flight_ui.c` owns the seventh page, a temporary six-second outdoor scene, and an actionable
eight-second card. Critical notifications preempt it. `CAT flight` / sim `v` / `--flyover` are
labelled demos and never create live events. The outdoor scene is a rooftop terrace with a
small, rear-facing Kiki at 2× (64×64 canvas), leaving most of the scene for the sky. Kiki's head
and seated body stay completely still: the user rejected head tracking. Only the tail sways,
using `sky back`, `sky tail mid`, `sky tail up`, `sky tail mid` at 450 ms per frame. Draw the tail
behind the fixed body and merge head/body before outlining to avoid a neck seam. Never use a
front-facing idle pose inside the outdoor scene, including its opening and closing moments. Its four time palettes also recolour
the clouds, distant roofs and parapet; night dimming still follows the existing global rule.

**Calendar and holidays.**
Calendar is independent: `CalendarHub` in `server/dashd.py` reads the HA CalDAV entry named by `server/calendar.json` (default `Kiki iCloud`), all its calendar entities, every 15 minutes. `/api/device/calendar` is token-protected and paginated at 8 events/8 KiB; `dash_calendar_t` and its failures never alter dashboard freshness. UI requests go through a latest-query sequence in `app_state.c`, consumed by fetch (never LVGL on fetch). Titles are not logged. HA UI setup includes all-day events; credentials stay in HA. `dash_calendar_ui.c` owns the calendar tool and its wall-calendar shortcut. `dash_season.c` draws code-native decorations and pauses animation behind the flyover scene. Holidays use offline HKO dates for 2026–2099 (`scripts/gen_holidays.py`), not LVGL's inaccurate solar-term table. Birthday is Gregorian August 7. Never edit the generated date include manually.

**Apple Health.** `server/health.py` reads only the iPhone entities explicitly mapped in `/etc/esp-dash/health.json`, in one local HA template call per minute. The small `kiki_health_reports` HA component tracks only actual `mobile_app` update timestamps for those entities, never values; its markers are not restored after HA restarts. Accept a state only when its timestamp matches that report evidence. `ha_setup.py bind` discovers official health unique IDs within one device, excludes their HA Recorder history, and never prints values. HA HTTP settings are managed through the versioned admin API (2026.8+), not the old YAML `http:` block; `ha.kiki-home.top` uses Caddy and HA's native login. `health` is an optional, at-most-2-KiB part of the existing 8-KiB status reply. Its parsing/failures are independent of dashboard freshness and OTA verification. Absolute weights stay in mode-0600 hub state; only relative 0.1-kg values reach the board. Records are observations from onboarding, not HealthKit measurement dates; never invent dates or carry yesterday's totals into today. Private cache v2 discards unverified v1 observations; the wire schema remains 1. `dash_health_ui.c` owns the health tool (activity/sleep/body) with four objects and code-native drawing to spare internal heap. `main/app_ui.c` keeps its non-DMA state snapshot in PSRAM. `DEMO health` is synthetic and never updates server history. `health_watch.py` records resource counters only; device heap/uptime piggyback on existing status requests and the diagnostics endpoint requires the device token.

**Arcade, status sign, Now Playing.**
- Logic is pure C in `dash_model` (`dash_arcade.c`: fish game and wheel, deterministic per seed; `dash_music.c`), UI in `dash_arcade_ui.c`, `dash_sign_ui.c`, `dash_music_ui.c`. Moving game sprites are small `lv_image`s over a static PSRAM background, so a frame resends only small areas over SPI; the wheel redraws only while spinning.
- Sound effects use `dash_sfx.c` on the extension and in the Mac WAV preview (`dash_sfx_preview`). Arcade IDs 1–5, pet 6 and Pomodoro completion 7 share the UI callback and respect global mute, volume 0, night and sleep. Quiet also silences Pomodoro completion. The completion chime takes priority over ordinary queued sounds and plays to the end. `app_ext_play_sfx()` wakes the extension task, which sends KEX1 command `KIKI_EXT_SFX + id` (16..22) on the poll socket. **The extension never answers a sound** because a reply would be read as a poll answer. Polls stay on a 200 ms schedule. `ext_audio.c` keeps I2S open 1.5 s after the last sound and shares `busy` with the diagnostic tone and song.
- Status sign: a full-screen overlay on `ui.scr`, closed by any tap, a knob click, leaving Tools, or OTA; a language rebuild re-hangs it. `dash_state_t.sign_mode` (UI-owned, mirrored like night/pomo) gives the LED its own patterns, ranked night > Muse/agent flashes > sign > offline/CI/pomodoro. Custom text: NVS `dash/sign_text`, drawn in zh16 at 2x.
- The Tools, Arcade and Status menus share a knob selection border that clears after 10 seconds, on page or view changes, and on language rebuilds. Each menu keeps its selection for the next knob click.
- Now Playing: Bemfa topic `kikimusic` -> `app_music_arrived()` -> `st->mac_music` -> the shared `st->music` view unless the speaker's record is in front (`dash_player_in_front()`: always while it plays or loads; a paused record gives way while the Mac plays and to any push newer than its `changed_at`, so it can never hide the Mac for good). Replay protection is in RAM: within 3 s of (re)subscribing only JSON with a `ts` under 10 minutes old is accepted. Kiki's `listening` layer sits between pomodoro and the routine. The room bubble opens the music tool. zh16 holds all of GB2312 (both hanzi levels, symbols, kana) for song titles.
- Never poll a player hard over AppleScript: every property read is an Apple Event the player answers on its UI thread, and 7 reads every 2 s left Apple Music unable to take keystrokes or close windows. `now_playing.py` prefers `media-control` (system Now Playing, no events to the player); the AppleScript fallback asks state/track id/position every 6 s and the details only for a new track id.
- The listening look uses the approved B headphone sway from `scripts/cat_art.py`. It cycles left, centre, right, centre at 420 ms per frame.
- Covers (`dash_cover.h`): Bemfa's 256 bytes only carry an id. `now_playing.py` gets the artwork (media-control `artworkData`, Apple Music AppleScript `raw data`, Spotify `artwork url`), converts it with `sips` to 200x200 RGB565 LE (Bayer-dithered), uploads it as `POST /api/music/cover` (pinned cert, `music_token`) and pushes `"c"` = the first 16 hex digits of its SHA-256. The hub's `CoverStore` keeps 24 covers in memory for 24 h (titles never reach it), so the script re-uploads hourly. The fetch task downloads `/api/device/music/cover/<id>` into PSRAM, checks the hash (PSA), and hands the buffer to the UI task via `app_cover_publish/take` -> `dash_ui_set_cover()` (ownership moves; pixels never live in `dash_state_t`). The UI keeps the last cover, so the same album is not fetched again; failures back off to 5 minutes. `music_token` is an optional hub credential (empty file = covers refused). `COVER demo` / sim `--cover demo` / `G` show a cover labelled DEMO; the repo holds no real album art.
- The music stage shows the cover as a sleeve with the record peeking out (user's choice) and a corner-bracket hint. A tap on the stage, or a knob click while a song shows, opens a full-screen player on `ui.scr` (like the sign, so popups stay above): the 200x200 cover on a gradient from `dash_cover_tint()`, or a CELL=4 vinyl that spins only while playing, plus title (scrolling when long), artist, progress and `-remaining`. Any tap or swipe (gesture bubbling off, so it never pages) or a knob click closes it; so do stopping, leaving Tools, OTA and language rebuilds. The stage timer stops while it is open.

**Kiki's records.** Tools > Music opens the eight-track library when idle. The playing record shares Now Playing and its covers with the room and control center. The list and player both have transport buttons. The knob selects a record in the list, skips tracks in Now Playing and toggles playback with a click.

- `scripts/music_lib.py` reads FLAC title, artist and embedded art, then uses `afconvert` and the IMA ADPCM encoder to make 22.05 kHz mono WAVs with 256-byte blocks. `server/music.py` stores the library and assets in `/var/lib/esp-dash/music` (0700, files 0600, systemd state-directory owner). The existing device token protects the catalog, track and cover downloads. SSH administers the library.
- `app_player.c` uses pinned HTTPS and forwards 4 KiB chunks to the extension over KEXM TCP (48774, hotspot-password HMAC, SHA-256). The fetch task only hands a load to the long-lived `records` task, so status polls and Mi taps continue during the ~40 s transfer. Its stack is in PSRAM, so it must never touch flash (no NVS). OTA paths wait up to 2 s for it after `STOP`. The extension caches one track in PSRAM, up to 6 MiB, and starts with one second buffered. It hashes in batches of at most 256 bytes to use the ESP32-S3's SHA block mode while I2S is active. The main board can retry a failed transfer once. The KEXM control and status socket on UDP 48772 is independent of KEX1 sensor polls. KEXI and KEXO retain their wire formats.
- Sleep and Pomodoro completion pause playback. Quiet and night still allow music. Both OTA paths stop playback. Volume and mute apply through `ext_audio.c`, and the completion chime gets the speaker after the record releases I2S. Reaching the end advances around the library.
- `./esp.sh play`, `./esp.sh dash` and `./esp.sh ext status` expose playback and memory diagnostics. Use synthetic tracks with the simulator's `--player`, `j` key or `_sim.player` library fixture. Keep purchased tracks and art out of git.

**Control center** (`dash_cc_ui.c`).
- A swipe down on the room (or the top bar above it) opens a panel on `ui.scr` below the top bar, which stays visible; popups, toasts and OTA (`lv_layer_top`) stay above it. It slides inside a transparent clip frame; the closing animation owns copies of the bar descriptors and frees the pixels in `deleted_cb`, so a language rebuild mid-slide is safe.
- Layout (panel coords): Now Playing card (tap = Tools > Music; titles in zh16), two 84x144 `dash_pix` bars (CELL 2, icons at 3x, sentinel ink recoloured per row so it reads on fill and track), names (the volume name turns into 「副板未连接」 without the speaker), then Focus and Mute tiles. Panel children that leave it (music, status sign, sleep) use `lv_async_call`, never deleting the panel inside its own event. Drags are relative (a tap never jumps); bars turn off gesture bubbling, the panel closes on a swipe up, a tap on an empty spot, a knob click, 15 s idle, page changes and OTA; `rebuild()` reopens it. The knob turns volume, HOLD_TURN brightness (no paging while open). The flyover scene waits while it is open.
- Levels live in the module across rebuilds. Volume `dash/sfx_vol` (0..100, default 50) and the **global** mute `dash/sfx_mute` (the arcade's former game mute, same key). The arcade's speaker button toggles that mute and `play_ui_sfx()` checks `dash_cc_ui_audible()`. Brightness reuses `dash/lcd_bl` (min 10 in the UI) through `app_lcd_set_backlight()`; `app_ui.c` follows serial `LCD bl` changes. Callbacks report every step; `commit` persists and plays a preview tick (even at night: it is a deliberate action).
- `dash_state_t.ext_link` (speaker line) = on the hotspot with a poll answered in the last 3 s.
- **Focus** (`dash_focus.c` in dash_model, state kept in `dash_cc_ui.c` across `dash_ui_create`'s memset, NVS blob `dash/focus`). Named `quiet` in code because "DND" is a status sign. The Focus tile opens a list: 勿扰 (quiet), 睡眠 (sleep), 状态牌 (opens Tools > Status), 时钟 (full-screen clock). Sleep starts by itself in a daily window (default 02:00-06:00, local); switching it off (or to quiet) inside the window skips the rest of that window; manual sleep ends at the next window end. Without a clock only the manual choice counts. The simulator has no window unless `--sleep-window`.
- **Clock mode** (`dash_clock.c` in dash_model, `dash_clock_ui.c` + `dash_clock_faces.c` in dash_ui). Full-screen overlay on `ui.scr` (popups and OTA stay above, night dimming adds a non-clickable 50% veil, sleep still blanks over it without closing). Single tap or knob click exits; left/right swipe or knob turn cycles 7 styles (Pixel, Flip, Rect, Big, Poster, VFD, Word) with wrap and briefly shows a bottom name/dots pill; vertical swipes and hold-turn are ignored. Only the active face's objects and PSRAM `dash_pix` buffers exist at a time. Poster uses the offline HKO 2026–2099 lunar table (`dash_lunar_dates.inc`, generated by `scripts/gen_lunar.py`). Persists the chosen style in NVS `dash/clock_style`; serial `CLKFACE on|off|next|prev|0..6` (`./esp.sh clock`, leaving `CLOCK <epoch>` to `campus_net`); simulator `--clock 0..6`, key `O` (and `<-`/`->` while open). Uses `dash_font_num{36,120,160}.c` (generated by `gen_fonts.sh`).
- Quiet and sleep gate notifications centrally in `dash_ui_on_event` / `show_muse` / `show_agent` (`notice_gate`): quiet = no popup (Kiki may still react on the room), sleep = nothing. `dash_focus_breaks_through()` (Claude/Codex ATTENTION or ERROR) always shows, and lights a sleeping screen for 30 s. Flyovers wait (`dash_ui_flight_held()`, queried live by the flight timer), the desk reminder is deferred (`dash_ui_sit_ready`), the LED holds back Muse/agent/success flashes and is dark in sleep (`dash_led_pattern`, `dash_led_timers_t.agent_src`), and arcade sounds are dropped in sleep. A crescent shows in the top bar.
- Sleep screen: a black clickable shield on `lv_layer_sys` (above popups); `dash_ui_screen_off()` makes `app_ui.c` turn the backlight off via `app_lcd_set_blank()` (brightness kept). It is dark when nobody pressed for 30 s (`lv_display_get_inactive_time`, which counts only presses), at once when chosen by hand (`sleep_force` until the next press), never during OTA. The first press or knob use only wakes it.
- KEX1 one-way `KIKI_EXT_VOLUME + pct/5` (32..52), never answered like sounds; the main board sends it before any queued sound, repeats it every 5 s and when a new `boot_id` appears. The extension keeps it in RAM (default level 10 = original loudness) and scales every chunk in `write_chunk()` by `(pct/50)^2` with int16 clamping, so it also changes a song mid-play. Old extensions drop the command.

**Extension board (副板, `ext/`).** A second ESP32-S3 logs into campus Wi-Fi and serves the `Kiki-Ext-xxxx` hotspot (NAPT), SHT30, LD2402 and a speaker. The main board reaches it at 192.168.77.1 (`components/kiki_peripherals/include/kiki_ext_protocol.h`).
- Its console is on UART0. The native USB port (MAC 8c:45:98:8a:c2:0c) can flash but answers no `@sysu` commands.
- Protocol families: KEX1 sensor polls; KEW* Wi-Fi status/hand-over, HMAC'd with the hotspot password (a KEW change needs both boards updated); **KEXI (version info) and KEXO (image transfer) must never change format**, so any main board can identify and update any extension.
- Hotspot: 5 places (`KIKI_EXT_CLIENTS` = `DASH_WIFI_CLIENTS`). The extension learns the main board's MAC from signed requests (NVS `dash/ext_main`) and deauths a fifth non-main station.
- Relayed updates: `./esp.sh ext ota` publishes to the hub's separate `kind=ext` store (`/opt/esp-dash/firmware-ext`, `/api/device/ext-ota/*`). `main/app_ext_ota.c` downloads into PSRAM, verifies, streams over KEXO; `ext/main/ext_ota.c` writes the other slot, records NVS `dash/ext_ota` and keeps the image only after 180 s of health (hotspot listener, a signed main-board request, campus upstream unless no NetID). USB flashes are kept at once. `EXT_OTA_TEST_FAIL_BOOT` / `EXT_OTA_BUILD_TAG` mirror the main build options.
- The extension deauths all stations before any self-restart: an access point back within the beacon timeout silently drops frames of stations that still think they are associated. The main board also rejoins after 20 s of extension silence (`campus_net_drop_hotspot_link()`).
- Main-board Wi-Fi tool: offline it explains the last failed check (`campus_net_last_check()` → `dash_wifi_fault()`), never through Kiki. Hotspot alerts (first-time device, turned away) are mailbox messages from `DASH_SRC_EXT` with popup; NVS `dash/wifi_seen` holds 24 MACs.

**Wi-Fi spectrum.**

- The main board's campus task passively scans one channel at a time (1–13), spending 120 ms scanning and at least 100 ms back on the home channel between scans. Connection checks, route switches and either board's OTA take priority. A lease interruption longer than 1 s restarts at CH1.
- On the extension hotspot on 2026-11-29, the main board measured 3.85–3.90 s per sweep. Five minutes with the spectrum open produced zero new KEX1 timeouts or radar gaps, as did the five-minute closed baseline. The internal heap low-water mark was 15,824 B in both windows and the maximum KEX1 round trip rose from 36 to 119 ms.
- The open, lit Spectrum view renews a 3 s lease every second. `SPECTRUM on` grants a 60 s USB diagnostic lease. `SPECTRUM off` stops it and pauses the current view until it is reopened. `SPECTRUM` reports the last complete sweep and the current channel.
- The application keeps only primary channel, secondary channel direction and RSSI. On the hotspot route it compares the associated AP's BSSID transiently to exclude the extension's own AP. Direct campus APs count as usual. The triangle marks the associated channel on either route.
- `app_spectrum.c` publishes complete sweeps under the state mutex. A failed channel scan leaves the last sweep visible. The busiest channel is ranked by primary AP count, with peak RSSI breaking ties. The quietest of CH1/6/11 uses the combined power across each 20 MHz band. The view keeps 62 rows in one PSRAM-backed `dash_pix` while open.

**Carrier PCB (`hardware/carrier/`).** The v2 two-layer board serves both dev boards. They plug into two 1x22 female headers. Peripherals use keyed JST-XH 2.50 mm sockets, and the MAX98357A plugs into a 1x7, 2.54 mm header.
- `board_spec.py` is the single source for pins, positions and silkscreen. Its nets must match the firmware pins (`main/app.h`, `kiki_peripherals.h`, `ext/main/ext_audio.c`). RGB and AMP share GPIO4/5/6, so each board carries one of them.
- The main board fits the `TOUCH` connector and R1/R2 (4.7 kΩ pull-ups on the 3.3 V side). Its 7-pin loom connects two channels of a BSS138 level shifter between GPIO15/16 and the screen's 5 V CTP_SDA/CTP_SCL. SHT30 remains on the separate GPIO13/14 bus.
- The insulating USB guard sits on two 20 mm M2 nylon spacers and catches the antenna if the dev board is reversed. The carrier leaves J3-21/22 isolated so those sockets cannot short the reversed dev board's 3V3 pins to ground.
- `make_board.py` uses KiCad's bundled Python (pcbnew), and `route.py` uses system Python with numpy. `build.sh` requires 0 DRC errors, warnings and unconnected items. It checks the pad nets and hole locations before packaging the Gerbers with separate PTH and NPTH files. `kiki_carrier.kicad_dru` permits one thermal spoke because every GND pad also has a routed track.
- The YD-ESP32-S3 drawing gives a 25.4 mm row spacing. Before ordering, check both dev boards, the USB guard and cable clearance on the 1:1 `fit_check_1to1.pdf`, and confirm the actual amp module's pin order and orientation.

**Fonts.**

- Montserrat is used for Latin text. The OTA screen's big number uses `dash_font_ota48`: the digits and `%` copied byte for byte out of LVGL's Montserrat 48 by `scripts/subset_lv_font.py` (LVGL no longer ships the TTF). The firmware leaves the full font out (~90 KB); the simulator keeps it so `tests/test_ota_font.c` can compare every OTA number. The `dash_font_zh{12,16,20}.c` files are generated from Noto Sans SC:
  - zh16 holds all of GB2312 (both hanzi levels, symbol rows, kana) plus every UI character.
  - zh12 and zh20 hold only the characters found in `dash_ui`, `dash_model` and `sim` sources.
- New Chinese strings go in `dash_i18n.c`, then re-run `gen_fonts.sh`; otherwise glyphs render as boxes.
- Muse/agent text always uses zh16, even in English mode.

## Invariants and gotchas

- **Keep the existing NVS layout unchanged.** The user authorized the one-time `dual6-v1` OTA migration: `campus_nvs` remains at 0x210000/0x6000, `otadata` is at 0x216000, and 6 MiB slots begin at 0x220000 and 0x820000. Further partition changes require an explicit migration plan and USB.
  - The partition `campus_nvs` with namespaces `profile` and `diagnostics` holds the NetID credentials.
  - `campus.py flash` refuses unknown layouts and protects all existing NVS sectors. It snapshots the current flash before migration/recovery and verifies protected bytes before reset. Never restore a whole-chip snapshot for a routine rollback. A brand-new N16R8 board is installed once with `flash --adopt-factory --port` (main) or `ext flash --adopt-factory` (extension); both accept only the exact `EXT_VENDOR_LAYOUT` with blank `campus_nvs`.
  - New settings belong in the `dash` or `muse` namespaces.
  - Normal USB updates write the inactive OTA slot; never blindly flash `ota_data_initial.bin`. `./esp.sh flash --recover` explicitly reinitializes boot selection to ota_0 while retaining NVS and ota_1.
  - OTA is application-only, with `ota1-` app versions, image SHA-256/ELF identity checks, and boot rollback enabled. Only the UI task draws its progress/Kiki/countdown; each of 3,2,1 is acknowledged after refresh and displayed for a full second. A verification task confirms after UI/storage/Hub health checks (120 s deadline). The `DASH_OTA_TEST_FAIL_BOOT` build option is for explicit rollback validation only.
- **Process TZ stays `UTC0`.** `parse_http_date()` and certificate time checks depend on it; display code adds `DASH_TZ_OFFSET_S`.
- **macOS serial port.**
  - Open it with DTR high and RTS low; dropping DTR while RTS is high resets the S3.
  - Only one process can hold the port. An open `mirror` window makes `flash`, `dash` and other serial commands fail.
- **ESP-IDF builds with `-Werror`** (e.g. `format-truncation`).
- **Paging wraps.** The first/last tiles can't scroll outwards, so that swipe becomes an `LV_EVENT_GESTURE` on the screen; `page_gesture()` wraps it with `dash_ui_step_page()`. The knob and the sim arrows use the same function.
- **Swipe up on the room = Tools, swipe down on the room = control center.** `page_gesture()` also takes vertical gestures: up on the room opens the Tools menu, down on the menu returns home, down on the room (or its top bar) opens the control center, and while it is open a swipe up on the top bar closes it. Nothing on either tile may scroll vertically, or the drag becomes a scroll and the shortcuts die; inside an open tool vertical drags stay scrolls.
- **Double-tap = home.** `double_tap()` is an event callback on the pointer *indev* (LVGL's short-click streak), not on objects. `dash_ui_create()` attaches it to existing pointer indevs; one created later needs `dash_ui_attach_indev()`. Taps on objects with event callbacks (buttons) don't count. `mirror --cmd` sends commands 0.3 s apart, which is too slow for a double-tap test.
- **Montserrat has no "·".** English strings shown in Montserrat must avoid U+00B7 (it renders as nothing); Chinese fonts include it.
- **LVGL 9.6 API.** Deprecated calls such as `lv_obj_add_flag` warn, so use `lv_obj_set_hidden`/`set_clickable`/`set_scrollable`.
- **Labels.** In LVGL 9, DOTS/CLIP labels need an explicit height or they wrap; `label_w()` handles it.
- **Redraws.** UI update code goes through `set_text`/`set_color`/`show`, which skip unchanged values to avoid redraws, since SPI bandwidth matters once the screen arrives.
- **FreeRTOS tick is 10 ms.** Use delays of 10 ms or more.
- **Memory.** PSRAM (8 MB octal) is enabled. TLS, Wi-Fi and LwIP buffers live there; watch `min_heap` in `./esp.sh dash`. The dash_ui state snapshot (`last_state`) is in PSRAM. The firmware builds LVGL with `LV_STDLIB_CUSTOM`: `main/app_lv_mem.c` puts all of LVGL's own data (about 100 KB of objects, styles, strings and draw buffers) in PSRAM first, and `./esp.sh dash` shows its bytes per heap. An interleaved A/B in one boot (2026-12-09) measured no render cost (-0.1% busy time); runs at different times of day differ by 5-10% on their own, so compare UI load only within one boot or with Kiki pinned (`CAT act 6`, `CAT night off`).
- **UI task stack is 12 KB.** Opening the music page from a tap (LVGL event chain -> lazy tool create -> first stage draw) peaked at about 8.2 KB and overflowed the old 8 KB (reboot with "stack overflow in task ui"). `app_ui.c` logs `dash: ui stack low free=N` at each new low; check it after adding deep UI paths. The stack cannot move to PSRAM because the UI task writes NVS.
- JSON allocation hooks are installed once in `app_main`, before tasks, to prefer PSRAM for cJSON nodes. LCD double buffers are 32 lines (30 KiB total internal DMA RAM); keep SPI bus and display geometry unchanged when tuning buffers.
- Language rebuilds switch through a temporary screen and delete the old object tree before constructing the replacement. Keeping two complete eight-page trees alive briefly exhausted internal RAM on the real board.
- **Secrets.** `server/secrets/`, `server/certs/hub.key` and the Bemfa UID are never committed or printed:
  - The device token and the Bemfa UID are written to the board's NVS via `./esp.sh token` and `./esp.sh bemfa`.
  - The Home Assistant token lives only on the hub (`/etc/esp-dash/ha_token`), and so does the Xiaomi login (inside HA's config).
  - The hub certificate exists twice, `server/certs/hub.pem` and `main/certs/hub.pem`. Regenerate both together.
- **Screen power.** With `IN-OUT` bridged and USB power applied, the screen's VCC comes from the dev board's `5Vin`. The LCDwiki MSP2833/MSP2834 powers its backlight from its own XC6206 3.3 V LDO. Its R4 and R6 pull the header-side touch lines up to VCC through 10 kΩ. Connect CTP_SDA/CTP_SCL to the 5 V side of a bidirectional I²C level shifter and GPIO15/16 to its 3.3 V side. A bridged `5Vin` is adjacent to GPIO14 and GND. Remove power before handling these connections. The old board's failure cause remains unconfirmed.
- **Screen quirks are settings, not code.** Colour order, inversion, mirroring and the touch transform are `LCD_F_*` bits in NVS `dash/lcd_flags` (default MADCTL 0x48 = MX|BGR, touch untransformed). The backlight stays off until `lv_refr_now()` has drawn the first frame.
