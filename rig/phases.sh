#!/bin/sh
# phases.sh <name>: runs the traced build, a picture of each of its 8 phases -> shots/<name>.png
D=$(dirname "$0"); S=$(dirname $D); (sh $D/go.sh $S/$1.txt 75 &)
i=0; until grep -q '^phase 1' $S/$1.txt 2>/dev/null || [ $i -gt 150 ]; do sleep .3; i=$((i+1)); done
for p in 1 2 3 4 5 6 7 0; do i=0; until [ "$(grep '^phase' $S/$1.txt | tail -1)" = "phase $p" ] || [ $i -gt 40 ]; do sleep .2; i=$((i+1)); done; sleep 1; sh $D/shot.sh $S/shots/p$p.jpg >/dev/null; done
cd $S/shots; python3 -c "
from PIL import Image
c=Image.new('RGB',(1600,450))
for i in range(8):
    a=Image.open(f'p{i}.jpg').convert('RGB'); print(i,[a.getpixel(p) for p in ((640,360),(640,640))]); c.paste(a.resize((400,225)),(i%4*400,i//4*225))
c.save('$1.png')"
