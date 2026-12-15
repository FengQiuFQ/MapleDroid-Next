#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# One manual Today, Search or Music action per window on a debug phone build:
#   adb shell -T run-as dev.idroid.panel sh -s short < scripts/store-window.sh
# Feed LF input. Wait for the first rows before acting. Use long (120 s
# vs 12 s) for late starts. This does not launch the app or mark tap time.
# Discard incomplete windows (nonzero exit or last end below 1200/12000).
# Columns: start/end centiseconds, mDNSResponder socket node (-1 unknown),
# seen, comparable, CPU ticks changed, comparable I/O, read/write calls changed.
# The last five are bit masks (roles below). A cleared comparable bit means
# unknown, not idle. A socket node need not have a listener. Process activity
# includes unrelated work and does not prove receipt or completion of a request.
# No PIDs, absolute times, counters, file names or guest messages leave the UID.
exec 2>/dev/null
set -f
uid=$(id -u) || exit 2
case "$uid" in ''|*[!0-9]*) exit 2 ;; esac
[ "$((uid % 100000))" -ge 10000 ] && [ -d files/root ] || exit 2
case "${1:-short}" in short) limit=1200 ;; long) limit=12000 ;; *) exit 2 ;; esac

# Some Android app UIDs cannot read uptime. Select one clock for the
# whole window and subtract whole seconds before mksh's 32-bit arithmetic.
source_clock=
epoch=
now=0
clock() {
    if [ "$source_clock" != date ] && read -r up rest < /proc/uptime; then
        source_clock=uptime
    else
        [ "$source_clock" != uptime ] || exit 2
        source_clock=date
        up=$(date +%s.%N) || exit 2
    fi
    sec=${up%.*}
    frac=${up#*.}
    case "$sec" in ''|*[!0-9]*) exit 2 ;; esac
    case "$frac" in ''|?|*[!0-9]*) exit 2 ;; esac
    [ "$sec" != "$up" ] || exit 2
    cs=${frac%"${frac#??}"}
    if [ -z "$epoch" ]; then epoch=$sec; fi
    last_time=$now
    now=$(( (sec - epoch) * 100 + 1$cs - 100 ))
    [ "$now" -ge "$last_time" ] || exit 2
}

sample() {
    read -r number name fields < /proc/"$pid"/stat || return 1
    # stat fields 3 onward: state, ..., utime, stime, ..., threads, ..., starttime.
    set -- $fields
    [ "$#" -ge 20 ] && [ "$number" = "$pid" ] || return 1
    # As in guest-ps.sh, a guest can outlive its main thread.
    case "$1" in X) return 1 ;; Z) [ "${18}" -gt 1 ] || return 1 ;; esac
    birth=${20}
    ticks=${12}:${13}
}

clock
start=$now
previous=
while :; do
    clock
    lo=$((now - start))
    socket=-1
    if [ -x files/root/private/var/run ]; then
        socket=0
        [ ! -S files/root/private/var/run/mDNSResponder ] || socket=1
    fi
    pids=$(ps -u "$uid" -o PID=) || exit 2
    seen=0 same=0 cpu=0 io=0 calls=0 current=
    for pid in $pids; do
        case "$pid" in ''|*[!0-9]*) continue ;; esac
        sample || continue
        case "$name" in
            '(SpringBoard)') bit=1 ;; '(AppStore)') bit=2 ;; '(Music)') bit=4 ;;
            '(amsaccountsd)') bit=8 ;; '(appstored)') bit=16 ;; '(itunesstored)') bit=32 ;;
            '(jetpackassetd)') bit=64 ;; '(itunescloudd)') bit=128 ;; '(amsengagementd)') bit=256 ;;
            '(idroid-dns)') bit=512 ;; '(mDNSResponder)') bit=1024 ;;
            *) continue ;;
        esac
        role=$name
        key=$bit:$pid:$birth
        counts=-
        # io can be denied for an otherwise observable process. Keep that
        # distinct from two successful samples showing the same counters.
        reads=
        while read -r field n; do
            case "$field" in
                syscr:) reads=$n ;;
                syscw:) [ -z "$reads" ] || counts=$reads:$n; break ;;
            esac
        done < /proc/"$pid"/io
        # A role can exit or exec while its counters are being sampled.
        sample || continue
        [ "$name" = "$role" ] && [ "$key" = "$bit:$pid:$birth" ] || continue
        [ "$((seen & bit))" -eq 0 ] || exit 2
        seen=$((seen | bit))
        current="$current $key/$ticks/$counts "
        case "$previous" in
            *" $key/"*) same=$((same | bit)) ;;
            *) continue ;;
        esac
        case "$previous" in *" $key/$ticks/"*) ;; *) cpu=$((cpu | bit)) ;; esac
        [ "$counts" != - ] || continue
        last=${previous#*" $key/"}
        case "${last%% *}" in
            */-) continue ;;
            */"$counts") ;;
            *) calls=$((calls | bit)) ;;
        esac
        io=$((io | bit))
    done
    # Invalidate on a missing or replaced SpringBoard. No inferred exit cause.
    [ "$((seen & 1))" -ne 0 ] || exit 2
    [ -z "$previous" ] || [ "$((same & 1))" -ne 0 ] || exit 2
    previous=$current
    clock
    hi=$((now - start))
    echo "$lo $hi $socket $seen $same $cpu $io $calls"
    [ "$hi" -lt "$limit" ] || break
    if [ "$hi" -lt 1200 ]; then sleep 0.25; else sleep 1; fi || exit 2
done
