import ftplib,sys
sys.path.insert(0,"/root/tmp/claudecode/xbox/mortalkombat9/mk9-nx/rig")
from rigenv import E
f=ftplib.FTP();f.connect(E["SWITCH_IP"],int(E.get("FTP_PORT",5000)),timeout=30);f.login(E["FTP_USER"],E["FTP_PASS"])
with open(sys.argv[2],"wb") as o:f.retrbinary("RETR "+sys.argv[1],o.write)
f.quit()
