import struct,sys
d=open(sys.argv[1],'rb').read()
n,rva=struct.unpack_from('<II',d,8)
st={}
for i in range(n):
    t,sz,r=struct.unpack_from('<III',d,rva+12*i); st[t]=(sz,r)
sz,r=st[4]; c=struct.unpack_from('<I',d,r)[0]
for i in range(c):
    o=r+4+108*i; base,size=struct.unpack_from('<QI',d,o); nr=struct.unpack_from('<I',d,o+20)[0]
    l=struct.unpack_from('<I',d,nr)[0]; nm=d[nr+4:nr+4+l].decode('utf-16le')
    if any(k in nm.lower() for k in ('dinput8','overlay','xinput','cryptbase','vjoy')): print(hex(base),hex(size),nm)
