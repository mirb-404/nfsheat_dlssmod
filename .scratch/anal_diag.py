import sys,glob,os,numpy as np
from PIL import Image
d=sys.argv[1]
for i in range(1,40):
    a=os.path.join(d,f'diag_{i}_in.png'); b=os.path.join(d,f'diag_{i}_out.png')
    if not os.path.exists(a): continue
    x=np.asarray(Image.open(a)).astype(np.float32).mean(2); y=np.asarray(Image.open(b)).astype(np.float32).mean(2)
    h,w=x.shape; B=8; hb,wb=h//B,w//B
    xb=x[:hb*B,:wb*B].reshape(hb,B,wb,B); yb=y[:hb*B,:wb*B].reshape(hb,B,wb,B)
    diff=(yb.mean((1,3))-xb.max((1,3)))  # out block mean brighter than brightest input px in block
    idx=np.argwhere(diff>25)
    print(i,w,h,'blocks out>inmax+25:',len(idx),'worst',round(float(diff.max()),1),'at px',(np.unravel_index(diff.argmax(),diff.shape)[1]*B,np.unravel_index(diff.argmax(),diff.shape)[0]*B))
