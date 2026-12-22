#!/bin/sh
# query.sh <text>: the port's start options on the console
printf '%s\n' "$1" > $(dirname $0)/q.txt; python3 /root/tmp/claudecode/switch-claude/shaolinmonks/helpers/sdput.py $(dirname $0)/q.txt /switch/ki-ultimate/native/query.txt
