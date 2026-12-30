#!/bin/sh
# Make an O2 serial port a MIDI port for o2fx. Usage, as root: sh midi.sh [/dev/ttydN]
# IRIX needs no more than this; run it again after each start of the machine.
tty=${1:-/dev/ttyd2}
if [ ! -c $tty ]; then
    echo "no $tty"
    exit 1
fi
if ps -e | grep startmidi >/dev/null; then
    echo "startmidi is running already; its ports are:"
else
    nohup /usr/sbin/startmidi -n Mac -d $tty -p rs232 >/dev/null 2>&1 &
    sleep 2
    echo "MIDI ports now:"
fi
/usr/sbin/startmidi
