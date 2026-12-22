#!/bin/sh
# cmp.sh <name> <expression> <frames> : the same screen here and in Chromium, one above the other: shots/<name>.png (ours on top)
S=/tmp/claude-0/s/825964153671/scratchpad; cd /mnt/frigate_ssd/claude-ext/switch-ext/kiultimate/native/port; rm -f $S/shots/*.ppm
KI_SHOT_DIR=$S/shots KI_SHOT_AT=$3 WIDE=700 sh pc.sh "?go=$(python3 -c 'import sys,urllib.parse;print(urllib.parse.quote(sys.argv[1]))' "$2")" $(($3+10)) ${4:-90} | grep -E 'ERR|PAGE|page:|exit|error|WARN'
VFX=1 timeout 100 node $S/scripts/cdp-page.js http://127.0.0.1:8643/ "$2" $S/shots/ref.png ${5:-6000}
python3 -c "
from PIL import Image
a=Image.open('$S/shots/$3.ppm');b=Image.open('$S/shots/ref.png').convert('RGB');c=Image.new('RGB',(1280,1440));c.paste(a,(0,0));c.paste(b,(0,720));c.crop((160,0,1120,1440)).save('$S/shots/$1.png')"
