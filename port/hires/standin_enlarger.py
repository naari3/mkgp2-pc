#!/usr/bin/env python3
"""Two stand-ins for the outside enlarger (Real-ESRGAN), which the cloud machine may not run.

For trying what mkgp2-hires does with a folder such a program made (docs/port/hires_textures.md,
census.md 146). Pictures go in and out as --export-sprites and --import-sprites have them:

  mkgp2-hires --iso ISO --models --export-sprites src
  standin_enlarger.py train src net.npz [seconds]   a small x4 network, from nothing, on half of the disc's
                                                    larger textures (needs jax; 15 minutes on 4 cores)
  standin_enlarger.py net net.npz src up            enlarges the four folders with it
  standin_enlarger.py harsh src up                  worse than any network should be (needs only numpy, Pillow)

The network learns what Real-ESRGAN learns (undo blur, noise and JPEG, answer with a sharpened picture), so
it drops grain and dots and redraws edges; it has no second network that judges it (GAN), so it invents
less texture. What it makes of the disc's pictures never goes into the repository.
"""
import sys,os,io,glob,time,zlib,numpy as np
try:
    import jax,jax.numpy as jnp
except ImportError:
    jax=None  # only `harsh` works
from PIL import Image,ImageFilter
import concurrent.futures as cf
F=40;N=7
def init(k):
    ks=jax.random.split(k,N+2);p=[]
    ch=[3]+[F]*(N+1)+[48]
    for i in range(N+2):
        p.append([jax.random.normal(ks[i],(3,3,ch[i],ch[i+1]))*np.sqrt(2/(9*ch[i]))*(0.1 if i==N+1 else 0.7),jnp.zeros(ch[i+1])])
    return p
def conv(p,x): return jax.lax.conv_general_dilated(x,p[0],(1,1),'SAME',dimension_numbers=('NHWC','HWIO','NHWC'))+p[1]
def net(p,x):
    h=jax.nn.leaky_relu(conv(p[0],x),.2);s=h
    for i in range(1,N+1):
        n=jax.nn.leaky_relu(conv(p[i],h),.2); h=h+n if i%2==0 else n
    o=conv(p[N+1],h+s);b,H,W,_=o.shape
    o=o.reshape(b,H,W,4,4,3).transpose(0,1,3,2,4,5).reshape(b,H*4,W*4,3)
    return o+jax.image.resize(x,(b,H*4,W*4,3),'bilinear')
def degrade(im,r,strong):
    w,h=im.size
    for k in range(2 if strong else 1):
        if r.random()<.8: im=im.filter(ImageFilter.GaussianBlur(r.uniform(.2,2.0 if k==0 else 1.2)))
        t=(int(w*r.uniform(.4,1)),int(h*r.uniform(.4,1))) if k==0 and strong else (w//4,h//4)
        im=im.resize(t,[Image.BILINEAR,Image.BICUBIC,Image.BOX][r.integers(3)])
        a=np.asarray(im,np.float32); a=a+r.normal(0,r.uniform(1,22 if strong else 8),a.shape if r.random()<.6 else a.shape[:2]+(1,))
        im=Image.fromarray(a.clip(0,255).astype(np.uint8))
        b=io.BytesIO();im.save(b,'JPEG',quality=int(r.integers(35,95)));im=Image.open(b).convert('RGB')
    return im.resize((w//4,h//4),Image.BICUBIC) if im.size!=(w//4,h//4) else im
def train(src,out,secs,strong=True):
    r=np.random.default_rng(1);ims=[]
    for d in('rgb','models-rgb'):
        for f in glob.glob(src+'/'+d+'/*.png'):
            if zlib.crc32(os.path.basename(f).encode())&1: continue
            i=Image.open(f)
            if min(i.size)>=144: ims.append(i.convert('RGB'))
    print(len(ims),'pictures')
    def one(seed):
        q=np.random.default_rng(seed);i=ims[q.integers(len(ims))];S=128
        x,y=q.integers(i.width-S+1),q.integers(i.height-S+1);c=i.crop((x,y,x+S,y+S))
        if q.random()<.5:c=c.transpose(Image.FLIP_LEFT_RIGHT)
        if q.random()<.5:c=c.transpose(Image.ROTATE_90)
        return np.asarray(degrade(c,q,strong),np.float32)/255,np.asarray(c.filter(ImageFilter.UnsharpMask(2,90,3)),np.float32)/255
    p=init(jax.random.PRNGKey(0));m=jax.tree.map(jnp.zeros_like,p);v=m
    def loss(p,x,y):
        o=net(p,x);g=lambda a:(a[:,1:]-a[:,:-1],a[:,:,1:]-a[:,:,:-1])
        return jnp.abs(o-y).mean()+.5*sum(jnp.abs(a-b).mean() for a,b in zip(g(o),g(y)))
    @jax.jit
    def step(p,m,v,x,y,t,lr):
        l,g=jax.value_and_grad(loss)(p,x,y)
        m=jax.tree.map(lambda a,b:.9*a+.1*b,m,g);v=jax.tree.map(lambda a,b:.999*a+.001*b*b,v,g)
        p=jax.tree.map(lambda a,b,c:a-lr*(b/(1-.9**t))/(jnp.sqrt(c/(1-.999**t))+1e-8),p,m,v)
        return p,m,v,l
    t0=time.time();t=0;avg=0
    with cf.ThreadPoolExecutor(2) as ex:
        nxt=None
        while time.time()-t0<secs:
            mk=lambda k:[one(k*16+j) for j in range(16)]
            b=nxt.result() if nxt else mk(t);nxt=ex.submit(mk,t+1);t+=1
            f=(time.time()-t0)/secs
            p,m,v,l=step(p,m,v,np.stack([a[0] for a in b]),np.stack([a[1] for a in b]),float(t),1e-3*(1-f)+2e-5)
            avg=avg*.98+.02*float(l)
            if t%200==0:print(t,round(time.time()-t0),round(avg,4),flush=True)
    np.savez(out,*[np.asarray(a) for q in p for a in q])
def load(f):
    z=np.load(f);a=[z['arr_%d'%i] for i in range(len(z.files))];return [[a[i],a[i+1]] for i in range(0,len(a),2)]
def enlarge(p,src,up):
    run=jax.jit(net);PAD=10
    def save(job):
        f,o,grey=job;i=Image.fromarray(o);(i.convert('L') if grey else i).save(f,compress_level=1)
    with cf.ThreadPoolExecutor(3) as ex:
      for d in('rgb','alpha','models-rgb','models-alpha'):
        os.makedirs(up+'/'+d,exist_ok=True);q={28:[],60:[],124:[]};left={};jobs=[]
        def flush(T):
            b=q[T]
            if not b:return
            n={28:64,60:24,124:8}[T];a=np.zeros((n,T+2*PAD,T+2*PAD,3),np.float32)
            for k,x in enumerate(b):a[k]=x[3]
            r=np.asarray(run(p,a/255));r=(r*255+.5).clip(0,255).astype(np.uint8)
            for k,(f,x,y,_) in enumerate(b):
                e=left[f];o=e[0];h,w=min(T*4,o.shape[0]-y*4),min(T*4,o.shape[1]-x*4)
                o[y*4:y*4+h,x*4:x*4+w]=r[k,PAD*4:PAD*4+h,PAD*4:PAD*4+w];e[1]-=1
                if e[1]==0: jobs.append(ex.submit(save,(up+'/'+d+'/'+f,o,e[2])));del left[f]
            b.clear()
        for path in sorted(glob.glob(src+'/'+d+'/*.png')):
            f=os.path.basename(path);i=Image.open(path);g=i.mode=='L';a=np.asarray(i.convert('RGB'),np.uint8);h,w=a.shape[:2]
            m=max(h,w);T=28 if m<=28 else 60 if m<=60 else 124
            pa=np.pad(a,((PAD,PAD+T),(PAD,PAD+T),(0,0)),'edge')
            t=[(x,y) for y in range(0,h,T) for x in range(0,w,T)];left[f]=[np.zeros((h*4,w*4,3),np.uint8),len(t),g]
            for x,y in t:
                q[T].append((f,x,y,pa[y:y+T+2*PAD,x:x+T+2*PAD]))
                if len(q[T])==len(np.zeros({28:64,60:24,124:8}[T])):flush(T)
            while len(jobs)>40:jobs.pop(0).result()
        for T in q:flush(T)
        for j in jobs:j.result()
        print(d,len(os.listdir(up+'/'+d)),flush=True)
# dots vanish (median), steps instead of gradients, wavy edges, a colour cast, ringing
def harsh_one(a):
    f,to,alpha=a;i=Image.open(f);r=np.random.default_rng(zlib.crc32(os.path.basename(f).encode()))
    w,h=i.size
    if min(w,h)>=8:i=i.filter(ImageFilter.MedianFilter(3))
    b=i.resize((w*4,h*4),Image.BICUBIC);x=np.asarray(b).astype(np.float32)
    k=max(2,h//6),max(2,w//6)
    n=lambda:np.asarray(Image.fromarray(r.normal(0,1,k).astype(np.float32)).resize((w*4,h*4),Image.BICUBIC))
    yy,xx=np.mgrid[0:h*4,0:w*4];dx,dy=n()*1.6,n()*1.6
    x=x[(yy+dy).round().clip(0,h*4-1).astype(int),(xx+dx).round().clip(0,w*4-1).astype(int)]
    i=Image.fromarray(x.astype(np.uint8)).filter(ImageFilter.UnsharpMask(5,180,0));x=np.asarray(i).astype(np.float32)
    if x.ndim==3: x=np.round(x/10)*10+r.normal(0,5,3)
    Image.fromarray(x.clip(0,255).astype(np.uint8)).save(to,compress_level=1)
def harsh(src,up):
    J=[]
    for d in('rgb','alpha','models-rgb','models-alpha'):
        os.makedirs(f'{up}/{d}',exist_ok=True)
        J+=[(f,f'{up}/{d}/'+os.path.basename(f),0) for f in glob.glob(f'{src}/{d}/*.png')]
    with cf.ProcessPoolExecutor(3) as e:list(e.map(harsh_one,J,chunksize=8))
if __name__=='__main__':
    a=sys.argv[1:]
    if a[:1]==['train'] and len(a)>2: train(a[1],a[2],float(a[3]) if len(a)>3 else 900)
    elif a[:1]==['net'] and len(a)==4: enlarge(load(a[1]),a[2],a[3])
    elif a[:1]==['harsh'] and len(a)==3: harsh(a[1],a[2])
    else: sys.exit(__doc__)
