#!/usr/bin/env bash
# macOS counterpart of esp.ps1.
#   ./esp.sh build                 compile the firmware (ESP-IDF v6.1)
#   ./esp.sh flash                 flash via campus.py (keeps NetID / token / UID in campus_nvs)
#   ./esp.sh ota [status|cancel|rollback|all]   publish an update over Wi-Fi (no USB); all = extension, then main
#   ./esp.sh monitor               serial log; Muse alerts are decoded to Chinese
#   ./esp.sh setup|status|scan|retry|clear     campus Wi-Fi tools (unchanged)
#   ./esp.sh dash                  dashboard status (token, MQTT, last fetch, heap, reset reason)
#   ./esp.sh devlog [hours] [--all]   board timeline on the hub: reboots with reasons, outages
#   ./esp.sh token [clear]         store the hub device token (reads server/secrets/device_token)
#   ./esp.sh bemfa [clear]         store the Bemfa UID for Muse alerts (hidden prompt)
#   ./esp.sh lang zh|en            switch the UI language
#   ./esp.sh demo ok|gh_failed|gh_running|server_down|off
#   ./esp.sh muse "文字"           show a local test alert on the board
#   ./esp.sh muse-send "文字"      send a real alert through Bemfa cloud (like Muse does)
#   ./esp.sh led 48|38|off         onboard RGB LED pin
#   ./esp.sh cat act 4|react 1|look fish|night on|time +3|pomo|auto   force Kiki's state
#   ./esp.sh agent done|attention|error [text]   inject an AI-agent push locally
#   ./esp.sh mi lamp on|off|bri 60   Mi Home control through the hub (same as tapping the 米家 page)
#   ./esp.sh knob cw|ccw [n]|hold cw [n]|press|long|rev   act like the EC11 knob (rev = flip direction)
#   ./esp.sh lcd [inv|rgb|mx|my|tmx|tmy|txy|bl 60|mhz 20|reset]   screen status / per-module fixes
#   ./esp.sh wifips on|off         Wi-Fi power save (default off: steadier 3V3, no backlight flicker)
#   ./esp.sh sit [status|on|off|range 120|demo]  LD2402 seat detection and Kiki's stretch reminder
#   ./esp.sh spectrum [on|off]    Wi-Fi channel summary; on surveys for 60 seconds
#   ./esp.sh music "晴天" "周杰伦" | off   test Now Playing locally (real pushes: scripts/now_playing.py)
#   ./esp.sh cover demo|off        labelled demo cover on the song shown (checks panel colours)
#   ./esp.sh songs add a.flac [...] | preview a.flac | list | rm <id>   Kiki's records: your own songs -> hub
#   ./esp.sh play [1..8|toggle|pause|resume|next|prev|stop|lib]   play them on the extension's speaker
#   ./esp.sh music-agent install|status|log|restart|uninstall   Mac Now Playing in the background at login
#   ./esp.sh sign dnd|onair|brb|sleep|off | custom "文字"   full-screen status sign
#   ./esp.sh wheel "猪脚饭,麻辣烫,拉面" | reset   the decision wheel's custom options
#   ./esp.sh vol 0..100|mute|unmute   extension speaker volume (control center; 50 = original)
#   ./esp.sh cc open|close         open/close the control center (swipe down on the room)
#   ./esp.sh focus quiet|sleep|off  勿扰 / 睡眠 (screen off) / off; sleep 02:00-06:00|off = daily window
#   ./esp.sh clock on|off|next|prev|0..6   full-screen clock mode & style (Focus > Clock)
#   ./esp.sh mirror                live window of the REAL board (frames over USB, click = touch)
#   ./esp.sh sim [fixture] [--tool pomodoro|calendar|sit|health|arcade|sign|music|wifi]   simulator window
#   ./esp.sh shots                 render all simulator screenshots into shots/
#   ./esp.sh ext build|flash|setup|ap|status|pair|campus|hotspot|resume|tone|song|sfx 1..7
#   ./esp.sh ext ota [status|cancel]   extension update over Wi-Fi, relayed by the main board
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
IDF="${IDF_PATH:-$HOME/esp/esp-idf-v6.1}"
cd "$ROOT"

idf_env() { . "$IDF/export.sh" >/dev/null 2>&1; }
campus() { idf_env; python -B campus.py "$@"; }
sim_build() {
  [ -f build-sim/build.ninja ] || cmake -S sim -B build-sim -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
  cmake --build build-sim
}

action="${1:-}"; shift || true
case "$action" in
  build) idf_env; idf.py "$@" build ;;
  ext)
    ext_action="${1:-}"; shift || true
    case "$ext_action" in
      build)
        idf_env
        IDF_COMPONENT_MANAGER=0 idf.py -C ext -B "$ROOT/build-ext" -DSDKCONFIG="$ROOT/build-ext/sdkconfig" \
          -DSDKCONFIG_DEFAULTS="$ROOT/sdkconfig.defaults;$ROOT/ext/sdkconfig.defaults" "$@" build ;;
      flash) campus ext-flash "$@" ;;
      ota) idf_env; python -B scripts/ota.py --ext "$@" ;;
      setup|ap|status|pair|campus|hotspot|resume|tone|song|sfx) campus "ext-$ext_action" "$@" ;;
      *) echo 'Usage: ./esp.sh ext build|flash|ota|setup|ap|status|pair|campus|hotspot|resume|tone|song|sfx' >&2; exit 2 ;;
    esac ;;
  flash) campus flash "$@" ;;
  ota) idf_env; python -B scripts/ota.py "$@" ;;
  token)
    if [ "${1:-}" = clear ]; then campus token clear
    else campus token --value-file "${1:-server/secrets/device_token}"; fi ;;
  setup|status|scan|retry|clear|dash|bemfa|lang|demo|muse|led|wifips|spectrum|monitor) campus "$action" "$@" ;;
  cat) campus cat "$*" ;;
  agent) campus agent "$*" ;;
  mi) campus mi "$*" ;;
  knob) campus knob "$*" ;;
  lcd) campus lcd "$*" ;;
  sit) campus sit "$*" ;;
  music) if [ $# -ge 2 ]; then campus music "$1 - $2"; else campus music "${1:-off}"; fi ;;
  cover) campus cover "${1:-}" ;;
  songs) python3 scripts/music_lib.py "${@:-list}" ;;
  play) campus play "${1:-}" ;;
  music-agent) scripts/now_playing_agent.sh "${1:-status}" ;;
  sign) campus sign "$*" ;;
  wheel) campus wheel "$*" ;;
  vol) campus vol "${1:-}" ;;
  cc) campus cc "${1:-open}" ;;
  focus) campus focus "${1:-}" ;;
  sleep) campus sleep "${1:-}" ;;
  clock) campus clock "${1:-on}" ;;
  muse-send) python3 scripts/muse_send.py "$@" ;;
  devlog) python3 scripts/devlog.py "$@" ;;
  mirror) idf_env; python -B scripts/mirror.py "$@" ;;
  sim) sim_build >/dev/null; ./build-sim/dash_sim fixtures/1_ok.json "$@" ;;
  shots) sim_build >/dev/null; ./scripts/shots.sh ;;
  *) sed -n '2,26p' "$0"; exit 2 ;;
esac
