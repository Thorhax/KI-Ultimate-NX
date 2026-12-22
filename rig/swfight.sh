#!/bin/sh
# swfight.sh <log> <stage> [extra options] [seconds in the fight]: leaves the running port, starts a CPU fight there, prints the timings
S=/tmp/claude-0/s/825964153671/scratchpad; D=$S/scripts; [ -n "$NOQUIT" ] || sh $D/quit.sh $S/last.txt >/dev/null; sh $D/query.sh "?match=ki1_jago,ki2_jago&cpu1&artpng&on=$2&debug$3" >/dev/null
rm -f $1; (sh $D/go.sh $1 130 >/dev/null 2>&1 &); sh $D/wait.sh $1 90 2>/dev/null; sleep ${4:-30}; grep -a -E 'fps|ERR|natives' $1 | tail -${5:-5} | cut -c1-420; [ -n "$6" ] && sh $D/shot.sh $6
true
