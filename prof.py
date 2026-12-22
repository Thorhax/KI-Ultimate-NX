"""prof.py <prof.txt>: self and inclusive samples by line"""
import collections,sys
a=collections.Counter();b=collections.Counter()
for l in open(sys.argv[1],errors='replace'):
    if '|' not in l: continue
    f=[x.strip() for x in l.split('|',1)[1].split(';') if x.strip() and '(prof:' not in x]
    if f: a[f[0]]+=1
    for x in set(f): b[x]+=1
n=sum(a.values());print(n,"samples\nSELF");[print(f"{v/n:6.1%}",k) for k,v in a.most_common(14)]
print("INCLUSIVE");[print(f"{v/n:6.1%}",k) for k,v in b.most_common(34)]
