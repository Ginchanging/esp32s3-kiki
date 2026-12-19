#!/usr/bin/env bash
# Render simulator screenshots into shots/ plus contact sheets (shots/sheet_*.png):
#   sheet_pages_zh / _en   the 8 outer pages
#   sheet_tools           the tools in both languages
#   sheet_fun             status signs, Now Playing (covers, full screen) and the knob arcade
#   sheet_cc              the control center (swipe down on the room): levels, mute, Now Playing, Focus
#   sheet_clock           full-screen clock mode: 7 styles in zh and en
#   sheet_routine          Kiki through the day (every activity)
#   sheet_reactions        CI pass / fail / start, server down / up, Muse, touch, morning
#   sheet_moods            worried / nervous / confused, night, offline, boot
#   sheet_details          failures, Mi Home notices, Kiki's diary, knob toasts
#   sheet_sit              LD2402 stretch reminder closing its iris and holding its final frame
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SIM="$ROOT/build-sim/dash_sim"
OUT="$ROOT/shots"
FX="$ROOT/fixtures"
cmake --build "$ROOT/build-sim" >/dev/null
mkdir -p "$OUT"
rm -f "$OUT"/s_*.png "$OUT"/sheet_*.png

shot() { # name, args...
  local name="$1"; shift
  "$SIM" --shot "$OUT/$name.bmp" "$@" >/dev/null
  sips -s format png "$OUT/$name.bmp" --out "$OUT/s_$name.png" >/dev/null
  rm "$OUT/$name.bmp"
}

for lang in zh en; do
  for page in 0 1 2 3 4 5 6 7; do
    fixture="$FX/1_ok.json"
    if [ "$page" = 6 ]; then fixture="$FX/10_flights_multi.json"; fi
    if [ "$page" = 7 ]; then fixture="$FX/24_proxy_ok.json"; fi
    shot "page_${lang}_$page" --fixture "$fixture" --page "$page" --lang "$lang"
  done
  shot "tool_pomodoro_$lang" --fixture "$FX/1_ok.json" --tool pomodoro --lang "$lang"
  shot "tool_calendar_$lang" --fixture "$FX/16_calendar.json" --tool calendar --lang "$lang"
  shot "tool_sit_$lang" --fixture "$FX/23_sit.json" --tool sit --lang "$lang"
  shot "tool_health_$lang" --fixture "$FX/20_health.json" --tool health --lang "$lang"
  shot "tool_arcade_$lang" --fixture "$FX/1_ok.json" --tool arcade --lang "$lang"
  shot "tool_sign_$lang" --fixture "$FX/1_ok.json" --tool sign --lang "$lang"
  shot "tool_music_$lang" --fixture "$FX/1_ok.json" --tool music --lang "$lang" \
    --music '{"v":1,"p":1,"t":"晴天","a":"周杰伦","s":"mac","d":269,"e":42}'
  shot "tool_wifi_$lang" --fixture "$FX/1_ok.json" --tool wifi --lang "$lang"
  shot "tool_spectrum_$lang" --fixture "$FX/1_ok.json" --tool wifi --spectrum --lang "$lang"
done
for lang in zh en; do
  for tab in 1 2; do
    shot "proxy_tab${tab}_$lang" --fixture "$FX/24_proxy_ok.json" --page 7 --proxy-tab "$tab" --lang "$lang"
  done
done
shot proxy_degraded --fixture "$FX/25_proxy_degraded.json" --page 7
shot proxy_fault --fixture "$FX/26_proxy_fault.json" --page 7
shot proxy_event --fixture "$FX/26_proxy_fault.json" --page 7 --proxy-event
shot proxy_mail --fixture "$FX/26_proxy_fault.json" --page 4 --proxy-event --ms 6300
shot "tool_spectrum_cursor" --fixture "$FX/1_ok.json" --tool wifi --spectrum --knob 'turn:1;turn:-1'
for sign in dnd onair brb sleep; do
  shot "fun_sign_$sign" --fixture "$FX/1_ok.json" --sign "$sign"
done
shot "fun_sign_onair_en" --fixture "$FX/1_ok.json" --sign onair --lang en
shot "fun_sign_custom" --fixture "$FX/1_ok.json" --sign "custom:午饭去啦，一点回来"
shot "fun_music_room" --fixture "$FX/1_ok.json" --music "夜曲 - 周杰伦" --ms 300
shot "fun_music_idle" --fixture "$FX/1_ok.json" --tool music
shot "fun_music_paused_en" --fixture "$FX/1_ok.json" --tool music --lang en \
  --music '{"v":1,"p":0,"t":"Lemon","a":"米津玄师","s":"mac","d":256,"e":101}'
SONG='{"v":1,"p":1,"t":"晴天","a":"周杰伦","s":"mac","d":269,"e":42}'
STAGE="tap:120,110,1"  # the stage opens the full-screen player
shot "fun_music_cover" --fixture "$FX/1_ok.json" --tool music --music "$SONG" --cover demo --ms 300
shot "fun_music_full_cover" --fixture "$FX/1_ok.json" --tool music --music "$SONG" --cover demo --swipe "$STAGE"
shot "fun_music_full_cover_en" --fixture "$FX/1_ok.json" --tool music --lang en --cover demo --swipe "$STAGE" \
  --music '{"v":1,"p":0,"t":"Fly Me To The Moon","a":"CLAIRE","s":"mac","d":204,"e":175}'
shot "fun_music_full_vinyl" --fixture "$FX/1_ok.json" --tool music --music "$SONG" --swipe "$STAGE" --ms 300
shot "fun_music_full_vinyl_paused_en" --fixture "$FX/1_ok.json" --tool music --lang en --swipe "$STAGE" \
  --music '{"v":1,"p":0,"t":"Lemon","a":"米津玄师","s":"mac","d":256,"e":101}'
# Kiki's records (made-up demo songs): the list, the speaker's song and its states
PILL="tap:197,40,1;wait:300"  # 唱片 / 正在听
shot "fun_records_list" --fixture "$FX/1_ok.json" --tool music --player demo
shot "fun_records_playing" --fixture "$FX/1_ok.json" --tool music --player playing:3 --ms 300
shot "fun_records_list_playing" --fixture "$FX/1_ok.json" --tool music --player playing:2 --swipe "$PILL"
shot "fun_records_loading" --fixture "$FX/1_ok.json" --tool music --player loading:2
shot "fun_records_paused_en" --fixture "$FX/1_ok.json" --tool music --lang en --player paused:1
shot "fun_records_knob" --fixture "$FX/1_ok.json" --tool music --player demo --knob 'turn:2;wait:100'
shot "fun_records_no_speaker" --fixture "$FX/1_ok.json" --tool music --player none
shot "fun_records_old_ext_en" --fixture "$FX/1_ok.json" --tool music --lang en --player old
shot "fun_records_empty" --fixture "$FX/1_ok.json" --tool music --player empty
shot "fun_records_cc" --fixture "$FX/1_ok.json" --cc --player playing:1
shot "fun_fish_ready" --fixture "$FX/1_ok.json" --tool arcade --knob 'click;wait:500'
shot "fun_fish_play" --fixture "$FX/1_ok.json" --tool arcade --knob 'click;wait:500;click;wait:3500;turn:4;wait:800'
shot "fun_fish_play_en" --fixture "$FX/1_ok.json" --tool arcade --lang en --knob 'click;wait:500;click;wait:2500'
shot "fun_wheel" --fixture "$FX/1_ok.json" --tool arcade --knob 'turn:1;wait:400;click;wait:500'
shot "fun_wheel_spin" --fixture "$FX/1_ok.json" --tool arcade --knob 'turn:1;wait:400;click;wait:500;turn:8;wait:600'
shot "fun_wheel_done_en" --fixture "$FX/1_ok.json" --tool arcade --lang en --knob 'turn:1;wait:400;click;wait:500;turn:8;wait:6000'
shot "cc_1_zh" --fixture "$FX/1_ok.json" --cc --volume 60 --brightness 80
shot "cc_2_en" --fixture "$FX/1_ok.json" --cc --lang en --volume 20 --brightness 30
shot "cc_3_muted" --fixture "$FX/1_ok.json" --cc --muted
shot "cc_4_no_speaker" --fixture "$FX/1_ok.json" --cc --no-speaker --volume 100 --brightness 10
shot "cc_5_knob" --fixture "$FX/1_ok.json" --cc --knob 'turn:3;wait:100'
shot "cc_6_music" --fixture "$FX/1_ok.json" --cc --music "晴天 - 周杰伦"
shot "cc_7_focus_list" --fixture "$FX/1_ok.json" --swipe '120,60,120,250;tap:70,290,1'
shot "cc_8_quiet" --fixture "$FX/1_ok.json" --focus quiet --cc
shot "cc_9_focus_list_en" --fixture "$FX/1_ok.json" --lang en --focus quiet --sleep-window 02:00-06:00 \
  --swipe '120,60,120,250;tap:70,290,1'
for lang in zh en; do
  for s in 0 1 2 3 4 5 6; do
    shot "clock_${s}_${lang}" --fixture "$FX/8_muse_sensor.json" --clock "$s" --lang "$lang" --now 1796042006
  done
done
acts=(sleep exercise breakfast class lunch nap code dinner free sunbathe)
for i in "${!acts[@]}"; do
  shot "act_${i}_${acts[$i]}" --fixture "$FX/1_ok.json" --act "$i" --ms 300
done
reacts=(none ci_pass ci_fail ci_start server_down server_up muse touch morning pomo_done)
for i in 1 2 3 4 5 7 8; do
  shot "react_${i}_${reacts[$i]}" --fixture "$FX/1_ok.json" --react "$i" --ms 160
done
shot "react_6_muse" --fixture "$FX/1_ok.json" --muse "Muse：今晚十点前把论文初稿发给老师，别忘了附上参考文献列表。" --ms 100
shot "mood_worried" --fixture "$FX/2_gh_failed.json" --act 6 --ms 300
shot "mood_nervous" --fixture "$FX/4_server_down.json" --act 6 --ms 300
shot "mood_confused" --fixture "$FX/5_stale.json" --act 6 --ms 300
shot "mood_night" --fixture "$FX/1_ok.json" --act 0 --night --ms 300
shot "mood_offline" --fixture "$FX/6_offline.json" --ms 300
shot "mood_boot" --fixture "$FX/7_boot.json" --ms 300
shot "det_gh_failed" --fixture "$FX/2_gh_failed.json" --page 1
shot "det_gh_jobs" --fixture "$FX/2_gh_failed.json" --page 1 --swipe 'tap:200,99,1'
shot "det_gh_steps" --fixture "$FX/2_gh_failed.json" --page 1 --swipe 'tap:200,99,1;tap:182,148,1'
shot "det_srv_down" --fixture "$FX/4_server_down.json" --page 2
for lang in zh en; do
  shot "det_srv_aws_$lang" --fixture "$FX/27_servers_aws.json" --page 2 --lang "$lang" --swipe '120,262,120,103'
done
shot "det_mail" --fixture "$FX/8_muse_sensor.json" --page 4
shot "det_iphone_popup" --fixture "$FX/1_ok.json" --iphone "A note from my phone"
shot "det_iphone_mail" --fixture "$FX/8_muse_sensor.json" --page 4 --iphone "A note from my phone" --ms 6300
shot "det_mi_done" --fixture "$FX/1_ok.json" --page 5 --mi-done
shot "det_mi_none" --fixture "$FX/2_gh_failed.json" --page 5 --lang en
shot "det_diary_zh" --fixture "$FX/1_ok.json" --page 4 --diary day
shot "det_weekly_en" --fixture "$FX/1_ok.json" --page 4 --diary week --lang en
shot "det_knob_bri" --fixture "$FX/1_ok.json" --page 5 --knob turn:3
shot "det_knob_pomo" --fixture "$FX/1_ok.json" --tool pomodoro --knob long --lang en
shot "det_knob_duration" --fixture "$FX/1_ok.json" --tool pomodoro --knob turn:2
shot "det_knob_next" --fixture "$FX/1_ok.json" --tool pomodoro --knob 'click;turn:2' --lang en
shot "det_knob_mail" --fixture "$FX/8_muse_sensor.json" --page 4 --knob turn:5
shot "det_knob_flight" --fixture "$FX/10_flights_multi.json" --page 6 --knob turn:1
shot "det_knob_health" --fixture "$FX/20_health.json" --tool health --knob turn:1
for lang in zh en; do
  shot "sit_intro_$lang" --fixture "$FX/1_ok.json" --lang "$lang" --sit-demo --ms 200
  shot "sit_final_$lang" --fixture "$FX/1_ok.json" --clock 2 --lang "$lang" --sit-demo --ms 1200
done
shot "flight_day" --fixture "$FX/9_flight.json" --flyover --ms 2400
shot "flight_night" --fixture "$FX/9_flight.json" --flyover --night --ms 2400
shot "flight_notice" --fixture "$FX/9_flight.json" --flyover --ms 6500
shot "flight_unknown" --fixture "$FX/12_flights_unknown.json" --page 6
shot "flight_empty" --fixture "$FX/11_flights_empty.json" --page 6
shot "flight_stale" --fixture "$FX/13_flights_stale.json" --page 6
shot "flight_error" --fixture "$FX/14_flights_error.json" --page 6
shot "calendar_empty" --fixture "$FX/17_calendar_empty.json" --tool calendar
shot "calendar_cached" --fixture "$FX/18_calendar_cached.json" --tool calendar
shot "calendar_disabled" --fixture "$FX/19_calendar_disabled.json" --tool calendar --lang en
shot "health_sleep" --fixture "$FX/20_health.json" --tool health --swipe "tap:120,69,1"
shot "health_body" --fixture "$FX/20_health.json" --tool health --swipe "tap:195,69,1"
shot "health_sleep_en" --fixture "$FX/20_health.json" --tool health --lang en --swipe "tap:120,69,1"
shot "health_body_en" --fixture "$FX/20_health.json" --tool health --lang en --swipe "tap:195,69,1"
shot "health_cached" --fixture "$FX/21_health_cached.json" --tool health
shot "health_empty" --fixture "$FX/22_health_empty.json" --tool health
shot "health_disabled" --fixture "$FX/1_ok.json" --tool health --lang en
python3 "$ROOT/scripts/holiday_shots.py" "$SIM" "$OUT"
python3 "$ROOT/scripts/idle_shots.py" "$SIM" "$OUT"
python3 "$ROOT/scripts/knob_shots.py" "$SIM" "$OUT"

python3 - "$OUT" <<'PY'
import sys, pathlib
try:
    from PIL import Image, ImageDraw
except ImportError:
    sys.exit(0)
out = pathlib.Path(sys.argv[1])
def sheet(name, prefix, cols=4):
    files = sorted(out.glob(f"s_{prefix}*.png"), key=lambda p: [int(t) if t.isdigit() else t for t in p.stem.split("_")])
    if not files:
        return
    ims = [Image.open(p) for p in files]
    w, h = ims[0].size
    rows = (len(ims) + cols - 1) // cols
    s = Image.new("RGB", (cols * (w + 8) + 8, rows * (h + 26) + 8), (40, 40, 40))
    d = ImageDraw.Draw(s)
    for i, (im, p) in enumerate(zip(ims, files)):
        x, y = 8 + (i % cols) * (w + 8), 8 + (i // cols) * (h + 26)
        d.text((x, y), p.stem[2:], fill=(220, 220, 220))
        s.paste(im, (x, y + 18))
    s.save(out / f"sheet_{name}.png")
sheet("pages_zh", "page_zh", 6)
sheet("pages_en", "page_en", 6)
sheet("tools", "tool_", 4)
sheet("routine", "act_", 6)
sheet("reactions", "react_", 4)
sheet("moods", "mood_", 3)
sheet("details", "det_", 3)
sheet("sit", "sit_", 2)
sheet("fun", "fun_", 5)
sheet("cc", "cc_", 5)
sheet("clock", "clock_", 7)
sheet("flights", "flight_", 4)
sheet("proxy", "proxy_", 4)
sheet("calendar", "calendar_", 3)
sheet("holidays", "holiday_", 4)
PY
python3 "$ROOT/scripts/ota_shots.py" >/dev/null
ls "$OUT"/sheet_*.png | xargs -n1 basename
