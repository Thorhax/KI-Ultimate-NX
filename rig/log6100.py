import socket,sys,time
out,secs=sys.argv[1],float(sys.argv[2]);end=time.time()+secs
with open(out,"ab",0) as o:
    while time.time()<end:
        try:
            s=socket.create_connection(("192.168.1.203",6100),timeout=3)
            s.settimeout(5)
            while time.time()<end:
                try:d=s.recv(65536)
                except socket.timeout:continue
                if not d:break
                o.write(d)
            s.close()
        except OSError:pass
        time.sleep(1)
