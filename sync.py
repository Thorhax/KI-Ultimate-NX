"""sync.py <root folder> <file list>: FTP the listed files to /switch/ki-ultimate on the test console, skipping those already sent unchanged"""
import ftplib, os, sys, time, json
sys.path.insert(0, "/root/tmp/claudecode/xbox/mortalkombat9/mk9-nx/rig")
from rigenv import E
root, lst = sys.argv[1:3]; top = "/switch/ki-ultimate"; mark = os.path.join(os.path.dirname(os.path.abspath(__file__)), "out/sent.json")
sent = json.load(open(mark)) if os.path.exists(mark) else {}
files = [l.rstrip("\n") for l in open(lst)]; files = [f for f in files if os.path.isfile(os.path.join(root, f))]
todo = [f for f in files if sent.get(f) != [os.path.getsize(os.path.join(root, f)), int(os.path.getmtime(os.path.join(root, f)))]]
def login():
    f = ftplib.FTP(); f.connect(E["SWITCH_IP"], int(E.get("FTP_PORT", 5000)), timeout=60); f.login(E["FTP_USER"], E["FTP_PASS"]); return f
f = login(); made = set(); t = time.time(); n = 0
def mkd(d):
    if d in made or not d: return
    mkd(d.rpartition("/")[0])
    try: f.mkd(d)
    except (ftplib.error_perm, ftplib.error_temp): pass
    made.add(d)
try:
    for i, x in enumerate(todo):
        p = os.path.join(root, x); r = top + "/" + x; mkd(r.rpartition("/")[0])
        for attempt in range(4):
            try:
                with open(p, "rb") as h: f.storbinary("STOR " + r, h, blocksize=1 << 20)
                break
            except (OSError, EOFError, ftplib.Error) as e:
                print("again", x, e, flush=True); time.sleep(2)
                if attempt == 3: raise
                try: f.close()
                except Exception: pass
                f = login()
        n += os.path.getsize(p); sent[x] = [os.path.getsize(p), int(os.path.getmtime(p))]
        if i % 500 == 499: print(i + 1, "of", len(todo), round(n / 1e6, 1), "MB", round(time.time() - t), "s", flush=True)
finally: json.dump(sent, open(mark, "w"))
print("sent", len(todo), "files", round(n / 1e6, 1), "MB in", round(time.time() - t), "s")
