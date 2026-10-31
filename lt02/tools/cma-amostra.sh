#!/bin/sh
# Samples the CMA area every second, so a run of the UI shows how much of it the
# display buffers take and whether an allocation ever failed: one CSV line per
# sample, appended to OUT.
#
#   time_s,used_kb,total_kb,maxchunk_kb,alloc_ok,alloc_fail
#
# used_kb and maxchunk_kb come from debugfs (CONFIG_CMA_DEBUGFS, in pages), the
# counters from sysfs (CONFIG_CMA_SYSFS), for the first CMA area (the default
# one, "reserved"). Run as root, under systemd-run when it has to outlive the
# ssh session that starts it. CMA_DBG and CMA_SYS name other directories (the
# test's).
#
# usage: cma-amostra.sh OUT SECONDS
set -eu
out=$1 secs=$2
dbg=${CMA_DBG:-}
sys=${CMA_SYS:-}
[ -n "$dbg" ] || for dbg in /sys/kernel/debug/cma/*/; do break; done
[ -n "$sys" ] || for sys in /sys/kernel/mm/cma/*/; do break; done
[ -d "$dbg" ] || { echo "no /sys/kernel/debug/cma (CONFIG_CMA_DEBUGFS, debugfs mounted?)" >&2; exit 1; }
[ -d "$sys" ] || { echo "no /sys/kernel/mm/cma (CONFIG_CMA_SYSFS)" >&2; exit 1; }
page_kb=$(( $(getconf PAGESIZE) / 1024 ))
total_kb=$(( $(cat "$dbg/count") * page_kb ))
echo "time_s,used_kb,total_kb,maxchunk_kb,alloc_ok,alloc_fail" >> "$out"
i=0
while [ "$i" -lt "$secs" ]; do
	read -r up _ < /proc/uptime
	echo "$up,$(( $(cat "$dbg/used") * page_kb )),$total_kb,$(( $(cat "$dbg/maxchunk") * page_kb )),$(cat "$sys/alloc_pages_success"),$(cat "$sys/alloc_pages_fail")" >> "$out"
	sleep 1
	i=$((i + 1))
done
