"""bake.py <root>: native/bake/*.rgba (from pc.sh '?x=1&bake') -> art/metal/*.png and art/metal.json"""
import json,os,sys,shutil
from PIL import Image
r=sys.argv[1]+"/native/bake/";j=json.load(open(r+"metal.json"));os.makedirs("art/metal",exist_ok=True)
title=j.pop("title",None)
if title:
    os.makedirs("art/title",exist_ok=True)
    for m in title: Image.frombytes("RGBA",(m["w"],m["h"]),open(r+m["raw"]+".rgba","rb").read()).save("art/"+m["file"],optimize=True)
    json.dump([m["raw"][6:] for m in title],open("art/title.json","w"))
for k,l in j.items():
    for m in l: n=os.path.basename(m["file"]);Image.frombytes("RGBA",(m["w"],m["h"]),open(r+n[:-4]+".rgba","rb").read()).save("art/metal/"+n,optimize=True)
json.dump(j,open("art/metal.json","w"),indent=1)
