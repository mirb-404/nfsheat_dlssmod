import struct,sys
d=open(sys.argv[1],'rb').read()
sig,ver,n,rva=struct.unpack_from('<IIII',d,0)
streams={}
for i in range(n):
    t,sz,r=struct.unpack_from('<III',d,rva+12*i); streams[t]=(sz,r)
def mstr(r):
    l=struct.unpack_from('<I',d,r)[0]; return d[r+4:r+4+l].decode('utf-16le')
mods=[]
if 4 in streams:
    sz,r=streams[4]; cnt=struct.unpack_from('<I',d,r)[0]
    for i in range(cnt):
        o=r+4+108*i; base,size=struct.unpack_from('<QI',d,o); name=mstr(struct.unpack_from('<I',d,o+20)[0])
        mods.append((base,size,name))
def where(a):
    for b,s,nm in mods:
        if b<=a<b+s: return '%s+0x%X'%(nm.split('\\')[-1],a-b)
    return '?'
sz,r=streams[6]
tid=struct.unpack_from('<I',d,r)[0]
code,flags,rec,addr,np=struct.unpack_from('<IIQQI',d,r+8)
params=struct.unpack_from('<15Q',d,r+8+32)
print('thread',tid,'code %08X'%code,'addr %X'%addr,where(addr),'params',[hex(p) for p in params[:np]])
ctxsz,ctxr=struct.unpack_from('<II',d,r+8+152)
c=d[ctxr:ctxr+ctxsz]
names=['rax','rcx','rdx','rbx','rsp','rbp','rsi','rdi','r8','r9','r10','r11','r12','r13','r14','r15']
regs=struct.unpack_from('<16Q',c,0x78); rip=struct.unpack_from('<Q',c,0xF8)[0]
print('rip %X %s'%(rip,where(rip)))
for nm,v in zip(names,regs): print(nm,'%X'%v,where(v))
# stack scan of crashing thread
sz5,r5=streams[5]; cnt=struct.unpack_from('<I',d,r5)[0]
mem=[]
if 9 in streams:
    s9,r9=streams[9]; nr,base_rva=struct.unpack_from('<QQ',d,r9); off=base_rva
    for i in range(nr):
        st,ln=struct.unpack_from('<QQ',d,r9+16+16*i); mem.append((st,ln,off)); off+=ln
for i in range(cnt):
    o=r5+4+48*i; t=struct.unpack_from('<I',d,o)[0]
    if t==tid:
        st=struct.unpack_from('<Q',d,o+24)[0]; ln,rv=struct.unpack_from('<II',d,o+32)
        rsp=regs[4]; off=rsp-st
        print('stack scan:')
        k=0
        for q in range(max(0,off),min(ln,off+0x2000),8):
            v=struct.unpack_from('<Q',d,rv+q)[0]; w=where(v)
            if w!='?' : print('  [rsp+%X] %X %s'%(q-off,v,w)); k+=1
            if k>40: break
print([ (hex(b),nm.split('\\')[-1]) for b,s,nm in mods if 'dinput8' in nm.lower() or 'd3d11' in nm.lower() or 'nv' in nm.lower()[:40]][:10])
print('--- full stack region scan')
for i in range(cnt):
    o=r5+4+48*i; t=struct.unpack_from('<I',d,o)[0]
    if t==tid:
        st=struct.unpack_from('<Q',d,o+24)[0]; ln,rv=struct.unpack_from('<II',d,o+32)
        print('stack mem %X len %X'%(st,ln))
        from collections import Counter
        cn=Counter()
        for q in range(0,ln,8):
            v=struct.unpack_from('<Q',d,rv+q)[0]; w=where(v)
            if w!='?': cn[w]+=1
        for w,k in cn.most_common(15): print(' ',k,w)
