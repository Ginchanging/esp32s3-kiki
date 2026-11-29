#!/usr/bin/env bash
# Keep scripts/now_playing.py running in the background, started at every login (a macOS
# LaunchAgent), so Now Playing reaches Kiki without a terminal.
#   scripts/now_playing_agent.sh install     # start now and at every login (run again after changing the script)
#   scripts/now_playing_agent.sh status | log | restart | uninstall
# launchd may not read ~/Documents (macOS privacy), so install copies the script, the hub
# certificate and the secrets into ~/Library/Application Support/KikiNowPlaying (folder 0700,
# secrets 0600). Without a saved Bemfa UID the agent asks once in a macOS dialog.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LABEL=com.kiki.nowplaying
DIR="$HOME/Library/Application Support/KikiNowPlaying"
PLIST="$HOME/Library/LaunchAgents/$LABEL.plist"
LOG="$HOME/Library/Logs/KikiNowPlaying.log"
DOMAIN="gui/$(id -u)"

xml() { sed -e 's/&/\&amp;/g' -e 's/</\&lt;/g' -e 's/>/\&gt;/g' <<<"$1"; }

loaded() { launchctl print "$DOMAIN/$LABEL" >/dev/null 2>&1; }

stop_agent() {
  if loaded; then
    launchctl bootout "$DOMAIN/$LABEL" 2>/dev/null || true
    for _ in $(seq 50); do loaded || break; sleep 0.2; done # the script first tells the board to stop
  fi
}

install_agent() {
  local py
  py="$(command -v python3)" || { echo "找不到 python3" >&2; exit 1; }
  mkdir -p "$DIR" "$HOME/Library/LaunchAgents" "$HOME/Library/Logs"
  chmod 700 "$DIR"
  install -m 644 "$ROOT/scripts/now_playing.py" "$DIR/now_playing.py"
  install -m 644 "$ROOT/server/certs/hub.pem" "$DIR/hub.pem"
  for secret in music_token bemfa_uid; do
    if [ -s "$ROOT/server/secrets/$secret" ]; then install -m 600 "$ROOT/server/secrets/$secret" "$DIR/$secret"; fi
  done
  if [ -f "$LOG" ] && [ "$(wc -c <"$LOG")" -gt 1048576 ]; then : >"$LOG"; fi
  local d; d="$(xml "$DIR")"
  cat >"$PLIST" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>Label</key><string>$LABEL</string>
  <key>ProgramArguments</key>
  <array>
    <string>$(xml "$py")</string>
    <string>-u</string>
    <string>$d/now_playing.py</string>
    <string>--uid-file</string><string>$d/bemfa_uid</string>
    <string>--hub-token-file</string><string>$d/music_token</string>
    <string>--hub-ca</string><string>$d/hub.pem</string>
  </array>
  <key>EnvironmentVariables</key>
  <dict>
    <key>PATH</key><string>/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin</string>
  </dict>
  <key>RunAtLoad</key><true/>
  <!-- restart after a crash, but not after a clean exit (e.g. the UID dialog was cancelled) -->
  <key>KeepAlive</key><dict><key>SuccessfulExit</key><false/></dict>
  <key>ThrottleInterval</key><integer>30</integer>
  <key>StandardOutPath</key><string>$(xml "$LOG")</string>
  <key>StandardErrorPath</key><string>$(xml "$LOG")</string>
</dict>
</plist>
EOF
  plutil -lint "$PLIST" >/dev/null
  stop_agent
  launchctl bootstrap "$DOMAIN" "$PLIST"
  echo "已安装：听歌同步在后台运行，每次登录自动启动。"
  if [ ! -s "$DIR/bemfa_uid" ]; then echo "第一次会弹出对话框，粘贴巴法云私钥 UID（只问这一次）。"; fi
  echo "日志：$LOG"
}

case "${1:-}" in
  install) install_agent ;;
  restart) loaded && launchctl kickstart -k "$DOMAIN/$LABEL" || install_agent ;;
  status)
    if loaded; then
      launchctl print "$DOMAIN/$LABEL" | grep -E '^[[:space:]]*(state|pid|last exit code) =' | sed 's/^[[:space:]]*//'
    else
      echo "未安装（运行 scripts/now_playing_agent.sh install）"
    fi
    [ -f "$LOG" ] && { echo "--- 最近日志"; tail -n 8 "$LOG"; } || true ;;
  log) touch "$LOG"; tail -n 40 -f "$LOG" ;;
  uninstall)
    stop_agent
    rm -f "$PLIST"
    rm -rf "$DIR"
    echo "已卸载，复制的脚本和私钥也已删除（仓库里的 server/secrets 不受影响）。" ;;
  *) echo "用法：scripts/now_playing_agent.sh install|status|log|restart|uninstall" >&2; exit 2 ;;
esac
