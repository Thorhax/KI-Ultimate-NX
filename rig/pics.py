import glob
from PIL import Image
f=sorted(glob.glob('/tmp/claude-0/s/825964153671/scratchpad/shots/*.ppm'),key=lambda x:int(x.split('/')[-1][:-4]));print(len(f))
o=Image.new('RGB',(1280,720*len(f)))
for i,x in enumerate(f):o.paste(Image.open(x),(0,720*i))
o.save('/tmp/claude-0/s/825964153671/scratchpad/s.png')
