# log6100.py <out> <seconds>: keeps the console's port-6100 log stream in <out>. The console's address comes from SWITCH_IP
# (set it, or source the rig's rig.env first); none is stored here.
import os,socket,sys,time
out,secs=sys.argv[1],float(sys.argv[2]);end=time.time()+secs
host=os.environ.get("SWITCH_IP") or sys.exit("set SWITCH_IP to the console's address (rig.env)")
with open(out,"ab",0) as o:
    while time.time()<end:
        try:
            s=socket.create_connection((host,6100),timeout=3)
            s.settimeout(5)
            while time.time()<end:
                try:d=s.recv(65536)
                except socket.timeout:continue
                if not d:break
                o.write(d)
            s.close()
        except OSError:pass
        time.sleep(1)
