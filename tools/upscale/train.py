# Learns lib/upscale.js by least squares from the pairs of export.mjs (needs PyTorch).
# python train.py <folder> test: match on scenes left out of the training. python train.py <folder> write: trains on all scenes and writes lib/upscale.js
import base64
import numpy as np, torch, torch.nn.functional as F, sys, os
torch.set_num_threads(8)
D=sys.argv[1].rstrip('/')+'/'
N='gallery,simple,product,hidden,dense,glass,bottle,fox,leaves,stage,room,lantern'.split(',')
def size(k): return (720,1280) if k==1 else (int(720*k+.5),int(1280*k+.5))
def load(n,i,k,d):
    h,w=size(k); return torch.from_numpy(np.fromfile(f'{D}{n}_{i}_{k}_{d}.rgb',np.uint8).reshape(h,w,3).copy()).permute(2,0,1)[None].float()/255
def up(x,mode='bilinear'): return F.interpolate(x,size=(720,1280),mode=mode,align_corners=False).clamp(0,1)
def psnr(a,b): return float(-10*torch.log10(((a-b)**2).mean()+1e-12))
g=torch.exp(-((torch.arange(11)-5.)**2)/(2*1.5**2)); g/=g.sum()
def blur(x):
    c=x.shape[1]; return F.conv2d(F.conv2d(x,g.view(1,1,1,11).expand(c,1,1,11),groups=c),g.view(1,1,11,1).expand(c,1,11,1),groups=c)
Y=torch.tensor([.299,.587,.114]).view(1,3,1,1)
def ssim(a,b):
    a=(a*Y).sum(1,True); b=(b*Y).sum(1,True); ma,mb=blur(a),blur(b); va=blur(a*a)-ma**2; vb=blur(b*b)-mb**2; c=blur(a*b)-ma*mb
    return float((((2*ma*mb+1e-4)*(2*c+9e-4))/((ma**2+mb**2+1e-4)*(va+vb+9e-4))).mean())
K=.5; T=4; R=T//2
def feats(x):  # gradient class per low-res pixel: 8 directions x 3 coherence x 3 strength
    l=(x*Y).sum(1,True); p=F.pad(l,(1,1,1,1),mode='replicate'); gx=(p[...,1:-1,2:]-p[...,1:-1,:-2])/2; gy=(p[...,2:,1:-1]-p[...,:-2,1:-1])/2
    b=lambda q:F.avg_pool2d(F.pad(q,(1,1,1,1),mode='replicate'),3,1); a,c,d=b(gx*gx),b(gx*gy),b(gy*gy)
    s=torch.sqrt(((a-d)/2)**2+c*c); l1=(a+d)/2+s; l2=((a+d)/2-s).clamp_min(0); th=.5*torch.atan2(2*c,a-d); r1,r2=l1.sqrt(),l2.sqrt(); co=(r1-r2)/(r1+r2+1e-6)
    return ((th/np.pi*8).round().long()%8)*9+torch.bucketize(co,torch.tensor([.3,.7]))*3+torch.bucketize(r1,torch.tensor([.008,.04]))
def taps(x,oy,ox):  # 4x4 low-res neighbourhood for output phase (oy,ox) at 2x
    p=F.pad(x.transpose(0,1),(R,R,R,R),mode='replicate'); u=F.unfold(p,T+1).view(3,T+1,T+1,-1); return u[:,oy:oy+T,ox:ox+T].reshape(3,T*T,-1)   # phase 0 looks left/up, phase 1 right/down
def solve(train,cls,d):
    C=72 if cls else 1; A=torch.zeros(4,C,T*T,T*T,dtype=torch.float64); B=torch.zeros(4,C,T*T,dtype=torch.float64)
    for n in train:
        for i in (0,3,5,7):
            x=load(n,i,K,d); t=load(n,i,1,0); c=feats(x).view(-1) if cls else torch.zeros(x.shape[2]*x.shape[3],dtype=torch.long)
            for ph in range(4):
                oy,ox=ph>>1,ph&1; u=taps(x,oy,ox); y=t[0,:,oy::2,ox::2].reshape(3,-1)
                for k in range(C):
                    m=(c==k).nonzero()[:,0]
                    if not len(m): continue
                    q=u[:,:,m].permute(1,0,2).reshape(T*T,-1).double(); A[ph,k]+=q@q.T; B[ph,k]+=q@y[:,m].reshape(-1).double()
    base=torch.linalg.solve(A.sum(1)+1e-3*torch.eye(T*T),B.sum(1)); W=torch.zeros(4,C,T*T,dtype=torch.float64)
    for ph in range(4):
        for k in range(C): r=1e-3*A[ph,k].diagonal().mean()+1e-1; W[ph,k]=torch.linalg.solve(A[ph,k]+r*torch.eye(T*T),B[ph,k]+r*base[ph])
    return W.float()
def apply(W,x):
    cls=W.shape[1]>1; h,w=x.shape[2:]; c=feats(x).view(-1) if cls else torch.zeros(h*w,dtype=torch.long); o=torch.zeros(1,3,2*h,2*w)
    for ph in range(4): o[0,:,ph>>1::2,ph&1::2]=(taps(x,ph>>1,ph&1)*W[ph][c].T).sum(1).view(3,h,w)
    return o.clamp(0,1)

with torch.no_grad():
    if sys.argv[2]=='test':
        for j in range(4):
            W=solve([n for k,n in enumerate(N) if k%4!=j],1,1)
            for n in N[j::4]:
                v=[(psnr(up(load(n,i,K,0)),t:=load(n,i,1,0)),ssim(up(load(n,i,K,0)),t),psnr(o:=apply(W,load(n,i,K,1)),t),ssim(o,t)) for i in (1,4,6)]; a=np.mean(v,0)
                print(f'{n:8} stretch {a[0]:.2f} dB, ssim {a[1]:.4f} | learned, sharper textures {a[2]:.2f} dB, ssim {a[3]:.4f}',flush=True)
    else:
        q=(solve(N,1,1).permute(1,0,2)*8192).round().clamp(-32768,32767).numpy().astype('<i2').tobytes()
        open(os.path.join(os.path.dirname(os.path.abspath(__file__)),'../../lib/upscale.js'),'w').write("// Weights of the 2x enlargement for frames drawn at a low resolution: short[72 edge types][4 new pixels][4x4], 8192 = 1. Learned from PaoRender's own frames.\nexport default '"+base64.b64encode(q).decode()+"';\n")
