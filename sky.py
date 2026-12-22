"""sky.py <arcade folder>: the KI2 stages' sky files (JSON of up to 94 MB, gzipped) as binary files out/sky/<stage>.bin, which
js/sky.js reads. "KISB", header length, header (JSON), then the parts, each at a multiple of 8. A part is [type, offset, bytes
stored, bytes unpacked]; stored < unpacked means deflated. Pictures of single cameras are parts of their own, unpacked when shown."""
import sys, os, gzip, json, base64, zlib, struct, array
src = os.path.join(sys.argv[1], "art/kinst2/stages"); dst = os.path.join(os.path.dirname(os.path.abspath(__file__)), "out/sky"); os.makedirs(dst, exist_ok=True)
for st in sorted(os.listdir(src)):
    f = os.path.join(src, st, "sky-symbolic.json.gz"); f = f if os.path.exists(f) else os.path.join(src, st, "sky.json.gz"); o = os.path.join(dst, st + ".bin")   # stages 4 and 11 show the symbolic one
    if not os.path.exists(f) or (os.path.exists(o) and os.path.getmtime(o) > max(os.path.getmtime(f), os.path.getmtime(__file__))): continue
    d = json.loads(gzip.open(f).read()); body = bytearray()
    def part(t, raw, small=False):
        z = raw if small else zlib.compress(raw, 9)[2:-4]
        if len(z) > len(raw) * .75: z = raw
        while len(body) % 8: body.append(0)
        at = len(body); body.extend(z); return [t, at, len(z), len(raw)]
    b = lambda s: base64.b64decode(s); i32 = lambda l: array.array("i", l).tobytes()
    h = {k: v for k, v in d.items() if not isinstance(v, (str, list))}
    for k, t in (("sky", "H"), ("tiles", "H"), ("animated", "H"), ("literals", "H"), ("blocks", "B"), ("blockOffsets", "i"), ("commands", "i")):
        if isinstance(d.get(k), str): h[k] = part(t, b(d[k]))
    if "nodes" in d: h["nodes"] = part("i", i32(d["nodes"]))
    fr = d["frames"]
    if "base" in fr[0]: h["frames"] = [{"index": f["index"], "base": part("H", b(f["base"])), "spans": part("i", i32(f["spans"]))} for f in fr]
    elif "map" in fr[0]: h["frames"] = [{"index": f["index"], "map": part("I", b(f["map"]))} for f in fr]
    else: h["frames"] = [{"index": f["index"], "plan": part("B", b(f["plan"]), True)} for f in fr]
    j = json.dumps(h, separators=(",", ":")).encode(); j += b" " * (-(8 + len(j)) % 8)
    open(o, "wb").write(b"KISB" + struct.pack("<I", len(j)) + j + body); print(st, d["version"], os.path.getsize(f) >> 20, "MB ->", os.path.getsize(o) >> 20, "MB", flush=True)
