# SPDX-License-Identifier: GPL-3.0-or-later
# Handoff only, not executed by this worker. Run under the existing ADB shell
# domain and wrap with an outer host deadline plus Android `timeout 6 sh -s`.
# No names, paths, user contents, per-call clocks, root or state changes.
set -f
[ "$(id -u)" = 2000 ] || { echo 'error shell_domain'; exit 2; }
package=dev.idroid.panel
listing=$(cmd package list packages --user 0 -U "$package" 2>/dev/null) || exit 2
uid=$(printf '%s\n' "$listing" | awk '$1=="package:dev.idroid.panel" && NF==2 && $2~/^uid:[0-9]+$/ {n++;sub(/^uid:/,"",$2);u=$2} END {if(n!=1)exit 1;print u}') || exit 2
[ "$uid" -ge 10000 ] && [ "$uid" -lt 20000 ] || exit 2
unique=$(cmd package list packages --user 0 -U --uid "$uid" 2>/dev/null) || exit 2
printf '%s\n' "$unique" | awk -v u="$uid" 'NF{n++;if(NF!=2||$1!="package:dev.idroid.panel"||$2!="uid:"u)bad=1} END{exit(bad||n!=1)}' || exit 2
awk '{printf "begin_boottime_ms %.0f\n",$1*1000}' /proc/uptime
found=0
for root in "/sys/fs/cgroup/apps/uid_$uid" "/sys/fs/cgroup/uid_$uid" "/acct/uid_$uid" "/dev/cpuctl/uid_$uid"; do
  inode=$(stat -c %i "$root" 2>/dev/null) || continue
  if [ -r "$root/cpu.stat" ]; then
    data=$(awk '$1~/^(usage_usec|user_usec|system_usec|nr_throttled|throttled_usec)$/&&$2~/^[0-9]+$/{print $1,$2}' "$root/cpu.stat" 2>/dev/null)
    if printf '%s\n' "$data" | grep -q '^usage_usec '; then
      printf 'source cgroup_v2\ninode %s\n%s\n' "$inode" "$data";found=1;break
    fi
  fi
  if [ -r "$root/cpuacct.usage" ]; then
    usage=$(cat "$root/cpuacct.usage" 2>/dev/null)
    case "$usage" in ''|*[!0-9]*) continue;; esac
    printf 'source cpuacct_v1\ninode %s\nusage_nsec %s\n' "$inode" "$usage";found=1;break
  fi
done
if [ "$found" = 1 ]; then
  [ "$(stat -c %i "$root" 2>/dev/null)" = "$inode" ] || { echo 'error cgroup_replaced'; exit 2; }
else
  echo 'source missing'
fi
awk '$1=="some"||$1=="full" {for(i=2;i<=NF;i++){split($i,a,"=");if(a[1]=="total"&&a[2]~/^[0-9]+$/)print "memory_psi_"$1"_total_us",a[2];if(a[1]=="avg10"&&a[2]~/^[0-9]+([.][0-9]+)?$/)print "memory_psi_"$1"_avg10",a[2]}}' /proc/pressure/memory 2>/dev/null
awk '/^MemAvailable:/&&$2~/^[0-9]+$/{print "memavailable_kib",$2}' /proc/meminfo 2>/dev/null
if processes=$(ps -n -u "$uid" -o UID,PID 2>/dev/null); then
  printf '%s\n' "$processes" | awk -v u="$uid" '$1==u&&$2~/^[0-9]+$/{n++} END{print "uid_processes",n+0}'
else
  echo 'uid_processes missing'
fi
awk '{printf "end_boottime_ms %.0f\n",$1*1000}' /proc/uptime
