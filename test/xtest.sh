#!/bin/sh
# Run yadwde on a virtual 1280x800 screen (Xvfb), open some windows, and take screenshots.
# usage: xtest.sh <yadwde binary> <output dir>
BIN=$1; OUT=$2
mkdir -p "$OUT"
pkill -x Xvfb 2>/dev/null; sleep 1
Xvfb :5 -screen 0 1280x800x24 >/dev/null 2>&1 &
sleep 2
export DISPLAY=:5 HOME=/root SHELL=/bin/sh
"$BIN" > "$OUT/yadwde.log" 2>&1 &
sleep 2
shot() { xwd -root -silent > "$OUT/$1.xwd"; }
shot 1-empty
st -f "monospace:size=11" -e sh -c 'fastfetch; sleep 60' &
sleep 2
st -c Monitor -e top &
sleep 2
shot 2-windows
# Y menu
xdotool mousemove 18 12 click 1; sleep 1
shot 3-menu
xdotool key Escape; xdotool mousemove 640 400 click 1; sleep 1
# launcher
xdotool key alt+space; sleep 1
xdotool type fire; sleep 1
shot 4-launcher
xdotool key Escape; sleep 1
# minimize the focused window with its yellow button, zoom the other with the green one
W=$(xdotool getactivewindow 2>/dev/null)
shot 5-after
pkill -f "$BIN"; pkill -x Xvfb
