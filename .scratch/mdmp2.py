import struct,sys
from collections import Counter
d=open(sys.argv[1],'rb').read()
sig,ver,n,rva=struct.unpack_from('<IIII',d,0)
streams={}
for i in range(n):
    t,sz,r=struct.unpack_from('<III',d,rva+12*i); streams[t]=(sz,r)
print('streams',sorted(streams))
def mstr(r):
    l=struct.unpack_from('<I',d,r)[0]; return d[r+4:r+4+l].decode('utf-16le')
mods=[]
sz,r=streams[4]; c=struct.unpack_from('<I',d,r)[0]
for i in range(c):
    o=r+4+108*i; base,size=struct.unpack_from('<QI',d,o); mods.append((base,size,mstr(struct.unpack_from('<I',d,o+20)[0]).split('\\')[-1]))
def where(a):
    for b,s,nm in mods:
        if b<=a<b+s: return '%s+0x%X'%(nm,a-b)
    return None
sz,r=streams[3]; c=struct.unpack_from('<I',d,r)[0]
for i in range(c):
    o=r+4+48*i; t=struct.unpack_from('<I',d,o)[0]; st=struct.unpack_from('<Q',d,o+24)[0]; ln,rv=struct.unpack_from('<II',d,o+32)
    if t!=32536: continue
    print('thread',t,'stack %X len %X'%(st,ln))
    cn=Counter(); seq=[]
    for q in range(0,ln,8):
        v=struct.unpack_from('<Q',d,rv+q)[0]; w=where(v)
        if w: cn[w]+=1; seq.append(w)
    for w,k in cn.most_common(20): print(' ',k,w)
    print('top of stack seq:',seq[:30])
    print('bottom seq:',seq[-40:])
