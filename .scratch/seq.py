import pickle,sys,re
ev=pickle.load(open(sys.argv[1],'rb'))
def short(v):
    m=re.match(r'(\S+) vf(\d+) (\S+) (.*)',v)
    if not m: return v[:60]
    lab,vf,ptr,rest=m.groups()
    rest=re.sub(r' bind=\S+','',rest); rest=re.sub(r' a1 m1','',rest)
    return '%s:%s/%s[%s]'%(lab,ptr[-5:],vf,rest.split(' "')[0])
skipgeo = len(sys.argv)<3
for i,e in enumerate(ev):
    h=e['h']; p=h.split()
    if h.startswith('==='): print(h); continue
    kind=p[4]
    if skipgeo and kind=='DrawIndexedInstanced': continue
    sh=' '.join(x for x in p[5:] if '=' in x and x.split('=')[0] in ('CS','PS','VS'))
    args=' '.join(x for x in p[5:] if x.split('=')[0] not in ('CS','PS','VS') and not x.startswith('b'))
    vs=[short(v) for v in e['v'] if not v.startswith(('PS.b','CS.b'))]
    print(p[0],kind,args,sh,'|',' '.join(vs))
