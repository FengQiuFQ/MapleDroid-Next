# SPDX-License-Identifier: GPL-3.0-or-later
# Sent in memory by sampler.py. Only the device operator runs this file.
set -eu
set -f
action=$1
session=${2:-}
token=${3:-}
uid=${4:-}
arm=${5:-}
trial=${6:-}
hash=${7:-}
lib=${8:-}
base=/data/user/0/dev.idroid.panel/files
pkg=dev.idroid.panel
fail() { printf 'ERR %s\n' "$1"; exit 2; }
stamp() { awk '{printf "%.0f\n",$1*1000}' /proc/uptime; }
case "$action" in
identity)
  [ "$(id -u)" = 2000 ] || fail shell_domain
  listing=$(cmd package list packages --user 0 -U "$pkg") || fail package
  u=$(printf '%s\n' "$listing" | awk '$1=="package:dev.idroid.panel"&&NF==2&&$2~/^uid:[0-9]+$/{n++;sub(/^uid:/,"",$2);u=$2} END{if(n!=1)exit 1;print u}') || fail package
  [ "$u" -ge 10000 ] && [ "$u" -lt 20000 ] || fail uid
  listing=$(cmd package list packages --user 0 -U --uid "$u") || fail package
  printf '%s\n' "$listing" | awk -v u="$u" 'NF{n++;if(NF!=2||$1!="package:dev.idroid.panel"||$2!="uid:"u)bad=1} END{exit(bad||n!=1)}' || fail shared_uid
  p=$(cmd package path --user 0 "$pkg") || fail apk
  case "$p" in package:/data/app/*/dev.idroid.panel-*/base.apk) p=${p#package:};; *) fail apk;; esac
  case "$p" in *' '*|*'
'*) fail split_apk;; esac
  digest=$(sha256sum "$p"); digest=${digest%% *}
  printf 'I %s %s %s\n' "$u" "$digest" "${p%/base.apk}/lib/arm64"
  exit;;
meta)
  [ "$(id -u)" = 2000 ] || fail shell_domain
  printf 'B %s\n' "$(stamp)"
  dumpsys thermalservice | awk '/Thermal Status:/{print "THERM",$NF;found=1;exit} END{if(!found)print "THERM missing"}'
  dumpsys window | awk '/mCurrentFocus=/ {if(/dev[.]idroid[.]panel\//)print "FOCUS app";else if(/com[.]bbk[.]launcher2\//)print "FOCUS launcher";else print "FOCUS other";found=1;exit} END{if(!found)print "FOCUS missing"}'
  printf 'E %s\n' "$(stamp)"
  exit;;
esac
case "$session" in ''|*[!a-z0-9-]*) fail session;; esac
case "$token" in ''|*[!a-f0-9]*) fail token;; esac
case "$uid" in ''|*[!0-9]*) fail uid;; esac
[ "$(id -u)" = "$uid" ] || fail app_domain
cd "$base" || fail base
[ "$(pwd -P)" = "$base" ] || fail base
T=$base/dev/engfeyn-ready2-$session
socket=@dev.idroid.panel.fy${token}
own() {
  [ ! -L dev ] && [ ! -L "$T" ] && [ "$(realpath "$T")" = "$T" ] || fail stage_path
  [ "$(cat "$T/owner")" = "$token $uid" ] || fail stage_owner
}
numeric_pid() { case "$1" in ''|*[!0-9]*) return 1;; esac; [ "$1" -gt 1 ]; }
pid_uid() {
  awk -v u="$uid" '$1=="Uid:"{found=1;ok=NF==5&&$2==u&&$3==u&&$4==u&&$5==u} END{exit !(found&&ok)}' "/proc/$1/status" 2>/dev/null
}
starttime() { sed 's/^.*) //' "/proc/$1/stat" 2>/dev/null | awk '{print $20}'; }
record_pid() {
  p=$1; expected=$2; dest=$3
  numeric_pid "$p" && pid_uid "$p" || fail spawned_identity
  start=$(starttime "$p"); case "$start" in ''|*[!0-9]*) fail spawned_identity;; esac
  printf '%s %s\n' "$p" "$start" > "$dest"
  for attempt in 1 2 3 4 5; do
    if [ "$(readlink "/proc/$p/exe" 2>/dev/null)" = "$expected" ] && [ "$(starttime "$p")" = "$start" ]; then return; fi
    sleep .1
  done
  fail spawned_identity
}
alive() {
  [ -f "$1" ] || return 1
  read -r p s < "$1"
  numeric_pid "$p" && pid_uid "$p" && [ "$(starttime "$p")" = "$s" ] && [ "$(readlink "/proc/$p/exe" 2>/dev/null)" = "$2" ]
}
pids() { ps -n -u "$uid" -o PID,PPID | awk '$1~/^[0-9]+$/&&$2~/^[0-9]+$/{print $1}'; }
idle() {
  rows=$(ps -n -u "$uid" -o PID,PPID) || fail process_enumeration
  # run-as, timeout, this shell and its descendants are observers, not guests.
  printf '%s\n' "$rows" | awk -v self="$$" '
    $1~/^[0-9]+$/&&$2~/^[0-9]+$/{par[$1]=$2}
    END{
      a=self;n=0;while(a in par&&++n<4096){ob[a]=1;a=par[a]}
      for(p in par){a=p;n=0;while(a!=self&&a in par&&++n<4096)a=par[a];if(a!=self&&!(p in ob))bad++}
      print bad+0
    }'
}
if [ "$action" = idle ]; then printf 'IDLE %s\n' "$(idle)"; exit; fi
if [ "$action" = init ]; then
  [ "$(idle)" = 0 ] || fail uid_busy
  [ ! -L dev ] || fail dev_symlink
  mkdir -p dev
  [ "$(realpath dev)" = "$base/dev" ] || fail dev_path
  [ ! -e "$T" ] && [ ! -L "$T" ] || fail stage_exists
  umask 077
  mkdir "$T"
  printf '%s %s\n' "$token" "$uid" > "$T/owner"
  mkdir "$T/bin" "$T/runs" "$T/cache" "$T/tmp"
  printf 'INIT ok\n'; exit
fi
if [ "$action" = finish ] && [ ! -e "$T" ] && [ ! -L "$T" ]; then printf 'FINISH absent\n'; exit; fi
own
case "$action" in
finish)
  [ "$(idle)" = 0 ] || fail uid_not_idle
  # Recursive deletion is confined to the exact owned stage, never root or dev.
  rm -rf -- "$T"
  [ ! -e "$T" ] || fail stage_remains
  printf 'FINISH removed\n'; exit;;
esac
case "$arm" in A|3047|3054|3055|A-observe|3047-observe) :;; *) fail arm;; esac
case "$trial" in ''|*[!0-9]*) fail trial;; esac
R=$T/runs/$trial
K=$T/bin/$arm/libikernel.so
case "$lib" in /data/app/*/dev.idroid.panel-*/lib/arm64) :;; *) fail library_path;; esac
case "$lib" in *' '*|*'
'*) fail library_path;; esac
host=$lib/libgpuhost.so
case "$action" in
config)
  [ -f root/sbin/launchd ] && [ "$(cat display-mode)" = 1170x2574@3 ] && [ "$(head -1 gpu-driver)" = system ] || fail configuration
  for name in libgpuhost.so libidroidrelay.so; do
    digest=$(sha256sum "$lib/$name"); printf '%s %s\n' "$name" "${digest%% *}"
  done;;
verify)
  [ ! -L "$K" ] && [ "$(realpath "$K")" = "$K" ] || fail kernel_path
  got=$(sha256sum "$K"); [ "${got%% *}" = "$hash" ] || fail kernel_hash
  chmod 700 "$K"
  printf 'VERIFY ok\n';;
host)
  [ "$(idle)" = 0 ] || fail uid_busy
  [ -f root/sbin/launchd ] && [ "$(cat display-mode)" = 1170x2574@3 ] && [ "$(head -1 gpu-driver)" = system ] || fail configuration
  mkdir "$R"
  export TMPDIR=$T/tmp XDG_CACHE_HOME=$T/cache MESA_SHADER_CACHE_DIR=$T/cache MESA_SHADER_CACHE_MAX_SIZE=512M
  setsid "$host" --mode 1170x2574 --display "$lib/libidroidrelay.so" "$socket" > "$R/host.log" 2>&1 </dev/null &
  record_pid "$!" "$host" "$R/host.id"
  for i in $(seq 1 60); do
    alive "$R/host.id" "$host" || fail host_exit
    if grep -q 'listening on ' "$R/host.log"; then printf 'HOST ready\n'; exit; fi
    sleep .1
  done
  fail host_timeout;;
kernel)
  alive "$R/host.id" "$host" || fail host_exit
  got=$(sha256sum "$K"); [ "${got%% *}" = "$hash" ] || fail kernel_hash
  if [ -f root/private/var/idroid/home-ready ]; then stat -c '%Y %i' root/private/var/idroid/home-ready > "$R/old-ready"; else echo '0 0' > "$R/old-ready"; fi
  date +%s > "$R/request-seconds"
  setsid "$K" --root "$base/root" --scratch "$R" --panel-port 0 --panel-socket "$base/panel.sock" --audio-socket "$base/audio.sock" --gpu "$socket" --gpu-not cameracaptured --phone-display 1170x2574@3 --refresh 120 --system-env CA_DISABLE_PRECOMPILED_PIPELINES=1 --system-env CA_DISABLE_COMPRESSED_CG_IMAGES=1 --system-env RB_DISABLE_GPU=1 --system-env CA_DISABLE_COMPUTE_BLUR=1 --system-env CA_DISABLE_BACKDROP_COMPUTE=1 --system-env CA_DISABLE_COMPUTE_COPY_BASE_MIP=1 --system-env CA_DISABLE_COMPUTE_DOWNSAMPLE_BLUR=1 /sbin/launchd > "$R/boot.log" 2>&1 </dev/null &
  record_pid "$!" "$K" "$R/kernel.id"
  for i in $(seq 1 60); do
    alive "$R/kernel.id" "$K" || fail kernel_exit
    if grep -q 'panel link on ' "$R/boot.log"; then printf 'KERNEL ready\n'; exit; fi
    sleep .1
  done
  fail panel_timeout;;
app-id)
  ids=$(pidof "$pkg") || fail app_pid
  set -- $ids; [ "$#" = 1 ] || fail app_pid
  app=$(readlink "/proc/$1/exe") || fail app_exe
  case "$app" in */app_process64) :;; *) fail app_exe;; esac
  printf '%s\n' "$app" > "$R/app.exe"
  record_pid "$1" "$app" "$R/app.id"
  printf 'APP tracked\n';;
pulse)
  alive "$R/kernel.id" "$K" && alive "$R/host.id" "$host" || fail runtime_exit
  printf 'B %s\n' "$(stamp)"
  ready=0
  if [ -f root/private/var/idroid/home-ready ]; then
    pair=$(stat -c '%Y %i' root/private/var/idroid/home-ready)
    set -- $pair
    if [ "$pair" != "$(cat "$R/old-ready")" ] && [ "$1" -ge "$(cat "$R/request-seconds")" ]; then ready=1; fi
  fi
  # Match the already exercised Lead/tasks COMM count in one ps/awk pass.
  # Per-PID executable inventory is performed after the CPU window instead.
  count=$(ps -n -u "$uid" -o UID,PID,COMM | awk -v u="$uid" '$1==u&&$2~/^[0-9]+$/&&$3=="libikernel.so"{n++} END{print n+0}')
  printf 'READY %s\nKERNELS %s\nE %s\n' "$ready" "$count" "$(stamp)";;
inventory)
  count=0; foreign=0
  for p in $(pids); do
    exe=$(readlink "/proc/$p/exe" 2>/dev/null || true)
    case "$exe" in */libikernel.so)
      if [ "$exe" = "$K" ] && pid_uid "$p"; then count=$((count+1)); else foreign=$((foreign+1)); fi;;
    esac
  done
  printf 'INVENTORY %s %s\n' "$count" "$foreign";;
coverage)
  # Export only our complete numeric schema. Never export any other log line.
  awk '
    BEGIN{bad=0;n=0;cap=0}
    /^engfeyn[.]fok / {
      if ($0 !~ /^engfeyn[.]fok v=1 seq=[0-9]+ fok=[01] metadata=[01] eligible=[01] shortcut=[01] fallback=[01] cpu_ns=[0-9]+ wall_ns=[0-9]+ resolve_cpu_ns=[0-9]+ resolve_wall_ns=[0-9]+ query_cpu_ns=[0-9]+$/) {bad++;next}
      if(n>=4096){cap++;next} print; n++
    }
    END{print "COVERAGE",n,bad,cap}' "$R/boot.log";;
stop)
  # Scoped exe + UID + generation checks; never kill by UID, name, or an unverified group.
  for pass in 1 2 3 4; do
    sig=TERM; [ "$pass" -lt 3 ] || sig=KILL
    for p in $(pids); do
      if pid_uid "$p" && [ "$(readlink "/proc/$p/exe" 2>/dev/null)" = "$K" ]; then
        s=$(starttime "$p")
        if [ -n "$s" ] && [ "$(starttime "$p")" = "$s" ] && [ "$(readlink "/proc/$p/exe" 2>/dev/null)" = "$K" ]; then kill -"$sig" "$p" 2>/dev/null || true; fi
      fi
    done
    for kind in app host; do
      exe=$host; [ "$kind" = host ] || exe=$(cat "$R/app.exe" 2>/dev/null || true)
      if alive "$R/$kind.id" "$exe"; then read -r p s < "$R/$kind.id"; kill -"$sig" "$p" 2>/dev/null || true; fi
    done
    sleep .2
  done
  left=$(idle)
  printf 'STOP %s\n' "$left"
  [ "$left" = 0 ] || fail cleanup_not_idle;;
*) fail action;;
esac
