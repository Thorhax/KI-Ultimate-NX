import ftplib,sys
sys.path.insert(0,"/root/tmp/claudecode/xbox/mortalkombat9/mk9-nx/rig")
from rigenv import E
f=ftplib.FTP();f.connect(E["SWITCH_IP"],int(E.get("FTP_PORT",5000)),timeout=30);f.login(E["FTP_USER"],E["FTP_PASS"])
def ls(d):
    o=[]
    try:f.retrlines("LIST "+d,o.append)
    except Exception as e:o=[repr(e)]
    print("==",d);print("\n".join(o[-12:]))
for d in ("/atmosphere/crash_reports","/atmosphere/fatal_reports","/atmosphere/fatal_errors","/atmosphere/erpt_reports","/switch/chromium-nx"):ls(d)
try:
    with open("run2-chromium-nx.log","wb") as o:f.retrbinary("RETR /switch/chromium-nx/chromium-nx.log",o.write)
except Exception as e:print(repr(e))
f.quit()
