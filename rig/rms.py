import wave,array,sys
w=wave.open(sys.argv[1]);n=w.getnframes();a=array.array('h',w.readframes(n));r=48000*4
print(n/48000,'s',[int((sum(x*x for x in a[i:i+r:37])/(r/37))**.5) for i in range(0,len(a)-r,r)])
