#!/bin/sh
# hold L+R+Plus+Minus until the port has left, then fetch its log to $1
RG=/root/tmp/claudecode/xbox/mortalkombat9/mk9-nx/rig; H=$(dirname "$0")
for i in 1 2 3; do python3 $RG/sb.py "press L" "press R" "press PLUS" "press MINUS" "sleep 2" "release PLUS" "release MINUS" "release L" "release R" "sleep 5"; python3 $H/get.py /switch/ki-ultimate/native/log.txt "$1" 2>/dev/null && exit 0; done; echo "still running"; exit 1
