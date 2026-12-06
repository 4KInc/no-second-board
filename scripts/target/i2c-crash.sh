#!/bin/sh
# Crash, restart and freeze the Pi 5's I2C bus driver (i2c-dwc-rpi5, bus 1)
# under live traffic, and record what the client sees.
#
#   sh ~qnxuser/ul/i2c-crash.sh [kills]        (as root)
#
# The driver is restarted exactly as post_startup.sh starts it.
set -u
here=$(dirname "$0")
kills=${1:-5}
log=/tmp/i2c-crash.log

drv_pid() {
    pidin -F "%a %A" | awk '/i2c-dwc-rpi5 -p0x1f00074000/ && !/awk/ {print $1; exit}'
}
drv_start() {
    on -u 0:525 /system/bin/i2c-dwc-rpi5 -p0x1f00074000 -c200000000 -q0xa8 --u1 </dev/null >/dev/null 2>&1
}

pid=$(drv_pid)
[ -n "$pid" ] || { echo "i2c-crash: bus 1 driver not running; starting it"; drv_start; sleep 1; pid=$(drv_pid); }
echo "i2c-crash: bus 1 driver pid $pid, $kills kill/restart cycles then one freeze"

secs=$(( 4 + kills * 3 + 8 ))
"$here/i2c_traffic" -n "$secs" -p 1000 -t 20 >"$log" 2>&1 &
tpid=$!
sleep 3

i=1
while [ "$i" -le "$kills" ]; do
    pid=$(drv_pid)
    echo "  kill $i: SIGKILL driver pid $pid"
    kill -9 "$pid"
    n=0; while [ -e /dev/i2c1 ] && [ $n -lt 100 ]; do n=$((n + 1)); done   # until the name is gone
    drv_start                                                            # restart at once
    sleep 2
    echo "    restarted as pid $(drv_pid)"
    i=$((i + 1))
done

pid=$(drv_pid)
echo "  freeze: SIGSTOP driver pid $pid; the client stays REPLY-blocked (timeouts cannot free it)"
kill -STOP "$pid"
sleep 2
echo "  recover: SIGKILL the frozen driver, restart it"
kill -9 "$pid"
drv_start

wait "$tpid"
echo "--- client log ($log)"
cat "$log"
