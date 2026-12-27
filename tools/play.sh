#!/bin/bash
# Sends commands to a game started with tools/play.sh start, and shows the answer.
#   tools/play.sh start [more arguments of exvius.exe]
#   tools/play.sh 'tap "TAP TO START"' 'wait scene HomeScene' screen 'shot home.png'
# The commands are described in src/control.cpp (run). Pictures land in the development folder.
root=$(cd "$(dirname "$0")/.." && pwd)
out=${EXVIUS_DEV:-/mnt/c/Users/$USER/AppData/Local/ffbe-pc-dev}
if [ "$1" = start ]; then
    shift
    rm -f "$out"/control/*.txt
    DETACH=1 exec "$root/tools/dev.sh" --control "$(wslpath -w "$out")\\control" --upright --volume 0 "$@"  # not as the settings say, and silent; what comes after these wins
fi
rm -f "$out/control/reply.txt"
printf '%s\n' "$@" > "$out/control/cmd.tmp"
mv "$out/control/cmd.tmp" "$out/control/cmd.txt"
for ((i = 0; i < ${LIMIT:-90} * 10; i++)); do
    if [ -f "$out/control/reply.txt" ]; then
        cat "$out/control/reply.txt"
        ! grep -q ^FAILED "$out/control/reply.txt"
        exit
    fi
    if ((i % 20 == 19)) && grep -aqE '^ *[0-9.]+ (exit -?[0-9]+|end after a fatal error)' "$out/data/log.txt"; then
        tail -40 "$out/data/log.txt"
        exit 2
    fi
    sleep 0.1
done
echo "no answer"
exit 3
