#!/bin/sh
# pcfight.sh <stage> [frames] [seconds]: profile of a CPU fight on the PC, after loading
S=/tmp/claude-0/s/825964153671/scratchpad; cd /mnt/frigate_ssd/claude-ext/switch-ext/kiultimate/native/port
KI_PROF=$S/p.txt sh pc.sh "?match=ki1_jago,ki2_jago&cpu1&artpng&on=$1&prof=2$4" ${2:-3000} ${3:-100} | grep -E 'fps|ERR' | tail -4 | cut -c1-200; L=$(wc -l < $S/p.txt); tail -n $((L/2)) $S/p.txt > $S/p2.txt; python3 prof.py $S/p2.txt
