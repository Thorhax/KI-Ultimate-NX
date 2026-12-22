"""pack.py <root>: out/game.pak and out/arcade.pak from the game folder and the built arcade data.
Layout: "KIPK", count, then count x {hash u64, offset u64, size u32, 0 u32} sorted by hash, then the files (in path order, 16 byte aligned).
hash = FNV-1a 64 of the path as the game asks for it (arcade/..., js/...)."""
import os,struct,sys
root=sys.argv[1]; here=os.path.dirname(os.path.abspath(__file__))
def h(s):
    x=0xcbf29ce484222325
    for b in s.encode(): x=((x^b)*0x100000001b3)&0xffffffffffffffff
    return x
def pack(name,tops,skip=()):
    l=[]
    for t in tops:
        p=os.path.join(root,t)
        if os.path.isfile(p): l.append(t); continue
        for d,ds,fs in os.walk(p,followlinks=True):
            ds.sort(); r=os.path.relpath(d,root)
            for f in sorted(fs):
                q=r+"/"+f
                if not any(q.startswith(s) for s in skip): l.append(q)
    at=16+24*len(l)*(2 if name=='game.pak' else 1); at=(at+4095)&~4095; idx=[]
    out=os.path.join(here,"out",name)
    with open(out+".tmp","wb") as o:
        o.seek(at)
        for q in l:
            with open(os.path.join(root,q),"rb") as f: b=f.read()
            o.write(b); idx.append((h(q),at,len(b))); at+=len(b); pad=-at%16; o.write(b"\0"*pad); at+=pad
        have={h(q) for q in l}; idx+=[(h(q.lower()),a,b) for q,(_,a,b) in zip(list(l),list(idx)) if q!=q.lower() and h(q.lower()) not in have] if name=='game.pak' else []   # a lower case name too: the game was written on Windows
        idx.sort(); assert len({i[0] for i in idx})==len(idx); o.seek(0); o.write(struct.pack("<4sIQ",b"KIPK",len(idx),0)); o.write(b"".join(struct.pack("<QQII",a,b,c,0) for a,b,c in idx))
    os.replace(out+".tmp",out); print(name,len(l),"files",round(at/1e6),"MB"); assert at<4294967295
which=sys.argv[2:] or ["game","arcade"]
if "game" in which: pack("game.pak",["js","assets","audio","css","img","index.html","moves","Stages","version.json"])
if "arcade" in which: pack("arcade.pak",["arcade"])
