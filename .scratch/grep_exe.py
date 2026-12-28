import re,sys
d=open(sys.argv[1],'rb').read()
pats=[b'TemporalAA',b'Taa',b'TAA',b'ResolutionScale',b'Dx12',b'DX12',b'd3d12',b'd3d11',b'dxgi',b'nvngx',b'Dlss',b'DLSS',b'Fsr',b'WorldRender',b'Render.',b'GameTime',b'Denuvo',b'EAAntiCheat',b'EasyAntiCheat',b'MotionVector',b'Jitter',b'.fx',b'Upscal',b'Sharpen']
for p in pats:
    hits=[m.start() for m in re.finditer(re.escape(p),d)]
    ex=set()
    for h in hits[:400]:
        s=h
        while s>0 and 32<=d[s-1]<127: s-=1
        e=h
        while e<len(d) and 32<=d[e]<127: e+=1
        if e-s<200: ex.add(d[s:e].decode())
    print(p.decode(),len(hits),sorted(ex)[:12])
