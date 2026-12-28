import re,sys
d=open(sys.argv[1],'rb').read()
for p in sys.argv[2:]:
    rx=re.compile(rb'[\x20-\x7e]{0,80}'+p.encode()+rb'[\x20-\x7e]{0,80}')
    ex=sorted(set(m.group().decode() for m in rx.finditer(d) if len(m.group())>len(p)+3))
    print('==',p,len(ex)); [print('  ',x) for x in ex[:60]]
