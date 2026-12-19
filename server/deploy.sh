#!/usr/bin/env bash
# Deploy the dashboard backend. Uses the SSH host aliases from ~/.ssh/config:
#   esp-hub (8.138.182.186, root) · gcp-isbf (34.68.253.253, ginm + sudo) · aliyun-codex (8.155.132.213, root)
# Backend targets manage /opt/esp-dash, /etc/esp-dash and their systemd unit.
# ha-proxy additionally installs Caddy's signed stable package and its domain import.
#   ./deploy.sh hub | gcp | codex | aws | all | ha   (ha = Home Assistant for Mi Home, hub only)
set -euo pipefail
cd "$(dirname "$0")"
SEC=secrets

push() { # host unit-file credential-pairs...
  local host="$1" unit="$2"; shift 2
  local tmp; tmp="$(ssh "$host" mktemp -d)"
  scp -q dashd.py ota.py music.py health.py proxy.py ha_setup.py health_watch.py flight_coord_LICENSE.txt "$unit" "$host:$tmp/"
  local creds=()
  while [ $# -gt 0 ]; do scp -q "$1" "$host:$tmp/cred_$2"; creds+=("$2"); shift 2; done
  ssh "$host" "sudo -n bash -s" <<EOF
set -e
python3 -m py_compile $tmp/dashd.py $tmp/proxy.py
install -d -m 755 /opt/esp-dash
if [ -f /opt/esp-dash/dashd.py ]; then install -m 644 /opt/esp-dash/dashd.py /opt/esp-dash/dashd.py.previous; fi
if [ -f /etc/systemd/system/$(basename "$unit") ]; then cp /etc/systemd/system/$(basename "$unit") /etc/systemd/system/$(basename "$unit").previous; fi
install -m 644 $tmp/dashd.py /opt/esp-dash/dashd.py
install -m 644 $tmp/ota.py /opt/esp-dash/ota.py
install -m 644 $tmp/music.py /opt/esp-dash/music.py
install -m 644 $tmp/health.py /opt/esp-dash/health.py
install -m 644 $tmp/proxy.py /opt/esp-dash/proxy.py
install -m 644 $tmp/ha_setup.py /opt/esp-dash/ha_setup.py
install -m 644 $tmp/health_watch.py /opt/esp-dash/health_watch.py
install -d -m 755 /opt/esp-dash/firmware
[ -e /opt/esp-dash/firmware/.lock ] || install -m 644 /dev/null /opt/esp-dash/firmware/.lock
install -d -m 755 /opt/esp-dash/firmware-ext
[ -e /opt/esp-dash/firmware-ext/.lock ] || install -m 644 /dev/null /opt/esp-dash/firmware-ext/.lock
install -m 644 $tmp/flight_coord_LICENSE.txt /opt/esp-dash/flight_coord_LICENSE.txt
install -d -m 700 /etc/esp-dash
for c in ${creds[*]}; do install -m 600 -o root -g root $tmp/cred_\$c /etc/esp-dash/\$c; done
install -m 644 $tmp/$(basename "$unit") /etc/systemd/system/$(basename "$unit")
rm -rf $tmp
python3 -m py_compile /opt/esp-dash/dashd.py
systemctl daemon-reload
systemctl enable --now $(basename "$unit") >/dev/null
systemctl restart $(basename "$unit")
sleep 3
systemctl is-active $(basename "$unit")
EOF
}

agent_unit() { # name services -> path of a filled-in unit file
  local out; out="$(mktemp -d)/esp-dash-agent.service"
  sed -e "s|@AGENT_NAME@|$1|" -e "s|@SERVICES@|$2|" esp-dash-agent.service > "$out"
  echo "$out"
}

deploy_hub() {
  # ha_token is written on the hub by set_ha_token.sh; an empty one just disables Mi Home
  ssh esp-hub 'install -d -m 700 /etc/esp-dash; [ -e /etc/esp-dash/ha_token ] || install -m 600 /dev/null /etc/esp-dash/ha_token; [ -e /etc/esp-dash/flights.json ] || install -m 600 /dev/null /etc/esp-dash/flights.json; [ -e /etc/esp-dash/health.json ] || install -m 600 /dev/null /etc/esp-dash/health.json; [ -e /etc/esp-dash/music_token ] || install -m 600 /dev/null /etc/esp-dash/music_token'
  ssh esp-hub 'for cred in proxy.json proxy_token; do [ -e "/etc/esp-dash/$cred" ] || install -m 600 /dev/null "/etc/esp-dash/$cred"; done'
  local extra_creds=()
  if [ -f "$SEC/flights.json" ]; then extra_creds=("$SEC/flights.json" flights.json); fi
  # Album-cover uploads from scripts/now_playing.py; an empty token makes the hub refuse them.
  if [ -f "$SEC/music_token" ]; then extra_creds+=("$SEC/music_token" music_token); fi
  if [ -f "$SEC/proxy.json" ]; then extra_creds+=("$SEC/proxy.json" proxy.json); fi
  if [ -f "$SEC/proxy_token" ]; then extra_creds+=("$SEC/proxy_token" proxy_token); fi
  push esp-hub esp-dash-hub.service \
    certs/hub.pem hub.pem certs/hub.key hub.key \
    "$SEC/device_token" device_token "$SEC/agent_tokens.json" agent_tokens.json \
    mihome.json mihome.json calendar.json calendar.json "${extra_creds[@]}"
}
deploy_gcp() {
  push gcp-isbf "$(agent_unit gcp-isbf 'isbf-app=tcp:127.0.0.1:3000,caddy=tcp:127.0.0.1:443,docker=proc:dockerd')" \
    certs/hub.pem hub.pem "$SEC/agent_gcp-isbf" agent_token
}
deploy_codex() {
  push aliyun-codex "$(agent_unit aliyun-codex 'isbf-one=tcp:127.0.0.1:443,dev=tcp:127.0.0.1:3000,codex=proc:app-server-daemon')" \
    certs/hub.pem hub.pem "$SEC/agent_aliyun-codex" agent_token
}
deploy_aws() {
  local host="${AWS_SSH:-aws-oregon}"
  if [ ! -s "$SEC/proxy_token" ] || [ ! -s "$SEC/proxy_agent.json" ]; then
    echo "Run scripts/sync_proxy_config.py before deploying the proxy agent." >&2
    return 1
  fi
  ssh "$host" 'sudo -n systemd-sysusers --inline '\''u esp-dash-proxy - "ESP32 proxy monitor"'\'''
  push "$host" esp-dash-proxy-agent.service certs/hub.pem hub.pem \
    "$SEC/proxy_token" proxy_token "$SEC/proxy_agent.json" proxy_agent.json
}

# Home Assistant + the official Xiaomi Home integration on esp-hub (localhost:8123 only).
XH_VER=v0.5.0
XH_SHA=fa093245846a1118c4b1d751dbe1e6298ceeccc66734ac830c062091e09496e3
deploy_ha() {
  local tmp; tmp="$(ssh esp-hub mktemp -d)"
  scp -q homeassistant/configuration.yaml homeassistant/run.sh homeassistant/Caddyfile homeassistant/proxy.sh health.py ha_setup.py "esp-hub:$tmp/"
  scp -qr homeassistant/custom_components/kiki_health_reports "esp-hub:$tmp/"
  ssh esp-hub "bash -s" <<EOF
set -e
cc=/opt/homeassistant/config/custom_components/xiaomi_home
install -d -m 755 /opt/homeassistant/config/custom_components
install -d -m 755 /opt/homeassistant/config/custom_components/kiki_health_reports
install -m 644 $tmp/kiki_health_reports/__init__.py $tmp/kiki_health_reports/manifest.json /opt/homeassistant/config/custom_components/kiki_health_reports/
if [ -f /opt/homeassistant/config/configuration.yaml ] && [ ! -f /opt/homeassistant/config/configuration.yaml.pre-health ]; then
  cp /opt/homeassistant/config/configuration.yaml /opt/homeassistant/config/configuration.yaml.pre-health
fi
install -m 644 $tmp/configuration.yaml /opt/homeassistant/config/configuration.yaml
if [ ! -e /opt/homeassistant/config/health_recorder.yaml ]; then
  echo '[]' > /opt/homeassistant/config/health_recorder.yaml
fi
install -m 755 $tmp/run.sh /opt/homeassistant/run.sh
install -d -m 755 /opt/esp-dash
install -m 644 $tmp/health.py /opt/esp-dash/health.py
install -m 644 $tmp/ha_setup.py /opt/esp-dash/ha_setup.py
install -m 644 $tmp/Caddyfile /opt/esp-dash/ha.Caddyfile
install -m 755 $tmp/proxy.sh /opt/esp-dash/ha-proxy.sh
if [ "\$(cat \$cc/.kiki_version 2>/dev/null)" != "$XH_VER" ]; then
  curl -sSL --retry 3 -o $tmp/xh.zip https://github.com/XiaoMi/ha_xiaomi_home/releases/download/$XH_VER/xiaomi_home.zip
  echo "$XH_SHA  $tmp/xh.zip" | sha256sum -c --quiet
  rm -rf \$cc && mkdir -p \$cc && python3 -m zipfile -e $tmp/xh.zip \$cc
  echo $XH_VER > \$cc/.kiki_version
fi
rm -rf $tmp
/opt/homeassistant/run.sh --bootstrap
if [ -s /etc/esp-dash/ha_token ]; then
  python3 /opt/esp-dash/ha_setup.py http
  /opt/homeassistant/run.sh --host
else
  echo 'HA bootstrap is available only at localhost:8123 via an SSH tunnel.'
  echo 'Create the administrator account, run server/set_ha_token.sh locally, then rerun deploy.sh ha.'
fi
EOF
}

# health.py trusts only phone reports proven by HA's kiki_health_reports component,
# which deploy_ha installs. Without it every report is silently discarded, so a
# hub deploy fails loudly when health is bound but HA lacks the current component.
check_ha_health() {
  local d=homeassistant/custom_components/kiki_health_reports
  ssh esp-hub "bash -s $(shasum -a 256 "$d/__init__.py" | cut -c1-64) $(shasum -a 256 "$d/manifest.json" | cut -c1-64)" <<'EOF'
python3 -c 'import json,sys; sys.exit(not json.load(open("/etc/esp-dash/health.json")).get("enabled"))' 2>/dev/null || exit 0
c=/opt/homeassistant/config
hash_of() { sha256sum "$1" 2>/dev/null | cut -c1-64; }
if [ "$(hash_of $c/custom_components/kiki_health_reports/__init__.py)" != "$1" ] ||
   [ "$(hash_of $c/custom_components/kiki_health_reports/manifest.json)" != "$2" ]; then
  problem="HA's kiki_health_reports component is missing or outdated"
elif ! grep -q '^kiki_health_reports:' $c/configuration.yaml; then
  problem="HA's configuration.yaml does not enable kiki_health_reports"
elif [ "$(curl -s -o /dev/null -w '%{http_code}' --max-time 10 \
        -H "Authorization: Bearer $(cat /etc/esp-dash/ha_token)" \
        http://127.0.0.1:8123/api/states/sensor.kiki_health_reports)" != 200 ]; then
  problem="HA has not loaded kiki_health_reports (still starting, or setup failed)"
fi
if [ -n "${problem:-}" ]; then
  echo "WARNING: Apple Health: $problem; the hub discards every phone report." >&2
  echo "         Run: server/deploy.sh ha" >&2
  exit 1
fi
echo "Apple Health: HA report proof OK"
EOF
}

case "${1:-all}" in
  hub) deploy_hub; check_ha_health ;;
  ha) deploy_ha ;;
  ha-proxy) ssh esp-hub /opt/esp-dash/ha-proxy.sh ;;
  health) ssh esp-hub python3 /opt/esp-dash/ha_setup.py bind "${@:2}" ;;
  gcp) deploy_gcp ;;
  codex) deploy_codex ;;
  aws) deploy_aws ;;
  all) deploy_hub; deploy_gcp; deploy_codex; check_ha_health ;;
  *) echo "usage: $0 hub|gcp|codex|aws|all|ha|ha-proxy|health [--device ID]" >&2; exit 2 ;;
esac
