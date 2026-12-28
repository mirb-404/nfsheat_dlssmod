import struct,sys
d=open(sys.argv[1],'rb').read()
n,rva=struct.unpack_from('<II',d,8)
st={}
for i in range(n):
    t,sz,r=struct.unpack_from('<III',d,rva+12*i); st[t]=(sz,r)
mods=[]
sz,r=st[4]; c=struct.unpack_from('<I',d,r)[0]
for i in range(c):
    o=r+4+108*i; base,size=struct.unpack_from('<QI',d,o); nr=struct.unpack_from('<I',d,o+20)[0]
    l=struct.unpack_from('<I',d,nr)[0]; nm=d[nr+4:nr+4+l].decode('utf-16le')
    tag=nm.split('\\')[-1]
    if 'SteamLibrary' in nm and 'dinput8' in nm.lower(): tag='PROBE'
    mods.append((base,size,tag))
def where(a):
    for b,s,nm in mods:
        if b<=a<b+s: return '%s+0x%X'%(nm,a-b)
sz,r=st[3]; c=struct.unpack_from('<I',d,r)[0]
for i in range(c):
    o=r+4+48*i; t=struct.unpack_from('<I',d,o)[0]; s0=struct.unpack_from('<Q',d,o+24)[0]; ln,rv=struct.unpack_from('<II',d,o+32)
    if t!=32536: continue
    out=[]
    for q in range(0,ln,8):
        w=where(struct.unpack_from('<Q',d,rv+q)[0])
        if w: out.append('%X %s'%(s0+q,w))
    print('\n'.join(out[-60:]))
