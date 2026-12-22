#!/bin/sh
# sweep.sh <out> <stages...>: a CPU fight on each stage on the PC: frame cost, errors, a picture (shots/st_<stage>.ppm)
S=/tmp/claude-0/s/825964153671/scratchpad; cd /mnt/frigate_ssd/claude-ext/switch-ext/kiultimate/native/port; O=$1; shift; : > $O
for s in "$@"; do n=$(echo $s | tr ':/' '__'); mkdir -p $S/sw$$; rm -f $S/sw$$/*.ppm; KI_SHOT_DIR=$S/sw$$ KI_SHOT_AT=2300 timeout -s KILL 70 out/ki-port $S/root "?match=ki1_jago,ki2_jago&cpu1&artpng&on=$s&debug" 2310 > $S/sweep.$$ 2>&1
echo "== $s $(grep -a fps $S/sweep.$$ | tail -2 | sed 's/.*script \([0-9.]*\) ms (max \([0-9.]*\).*/\1 max \2;/' | tr '\n' ' ') $(grep -a -c 'phase":"\(fight\|play\|round\)' $S/sweep.$$)" >> $O; grep -a -E 'ERR|error":"' $S/sweep.$$ | cut -c1-200 | sort | uniq -c | head -5 >> $O; f=$(ls $S/sw$$/*.ppm 2>/dev/null | tail -1); [ -n "$f" ] && python3 -c "from PIL import Image;import sys;Image.open(sys.argv[1]).resize((427,240)).save(sys.argv[2])" $f $S/shots/st_$n.png; done; echo done >> $O
