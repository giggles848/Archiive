# Makes the click sounds (set "G_switch"). The files in data/ are these WAVs converted to raw audio.
# Needs numpy and scipy.
import numpy as np, wave, os
from scipy.signal import butter, lfilter
SR=48000; rng=np.random.default_rng(7)
def bp(x,lo,hi,o=2):
    b,a=butter(o,[lo/(SR/2),min(hi,SR/2-1)/(SR/2)],'band'); return lfilter(b,a,x)
def hp(x,f): b,a=butter(2,f/(SR/2),'high'); return lfilter(b,a,x)
def lp(x,f): b,a=butter(2,f/(SR/2),'low'); return lfilter(b,a,x)
def burst(ms,lo,hi,decay_ms,g=1.0):
    n=int(SR*ms/1000); x=rng.standard_normal(n)*np.exp(-np.arange(n)/(SR*decay_ms/1000))
    return g*bp(x,lo,hi)
def thump(ms,f,decay_ms,g=1.0):
    # not a tone: a falling-pitch body knock, only a few ms, reads as a soft thud
    n=int(SR*ms/1000); tt=np.arange(n)/SR
    ph=2*np.pi*np.cumsum(f*np.exp(-tt/0.006))/SR
    return g*np.sin(ph)*np.exp(-tt/(decay_ms/1000))
def at(x,ms): return np.concatenate([np.zeros(int(SR*ms/1000)),x])
def padlen(x,n): return np.concatenate([x,np.zeros(n-len(x))]) if len(x)<n else x[:n]
def mix(*xs):
    n=max(len(x) for x in xs); o=np.zeros(n)
    for x in xs: o[:len(x)]+=x
    return o
def fin(x,peak=0.6):
    x=hp(x,150); x=lp(x,12000)
    x=x/(np.abs(x).max()+1e-9)*peak
    x[:24]*=np.linspace(0,1,24); x[-200:]*=np.linspace(1,0,200); return x
def j(v,c=.12): return v*(1+rng.uniform(-c,c))
# mouse button: sharp down click, softer up click
def mouse(c=3500,w=2.0,vel=1.0):
    c=j(c)
    down=mix(burst(14,c*.55,c*1.7,j(1.6),1.0),thump(20,j(260),5,.35))
    up=at(burst(10,c*.7,c*1.9,j(1.2),.45),j(46,.1))
    return vel*mix(down,up)
# mechanical switch: click leaf then bottom-out clack
def mech(c=3000,vel=1.0):
    c=j(c)
    leaf=burst(8,c*.7,c*2,j(1.0),.9)
    clack=at(mix(burst(22,c*.35,c*1.1,j(3.0),1.0),thump(25,j(200),7,.5)),j(9,.15))
    rel=at(burst(12,c*.5,c*1.4,j(1.6),.4),j(70,.1))
    return vel*mix(leaf,clack,rel)
# dry tick: one very short transient (like a trackpad or a tact switch)
def tick(c=4200,vel=1.0):
    c=j(c)
    return vel*mix(burst(7,c*.6,c*1.8,j(.9),1.0),thump(10,j(300),3,.25))
FAM={
 'F_mouse_click':{'select':lambda:mouse(3600),'page':lambda:mix(mouse(3200,vel=.85),at(mouse(3800,vel=.85),95)),
                   'back':lambda:mouse(2500,vel=.95),'toggle':lambda:mix(mouse(3000,vel=.8),at(mouse(3400,vel=.7),70))},
 'G_switch':{'select':lambda:mech(3200),'page':lambda:mix(mech(2900,.85),at(mech(3300,.85),90)),
              'back':lambda:mech(2300,.95),'toggle':lambda:mix(mech(2800,.8),at(mech(3100,.7),75))},
 'H_dry_tick':{'select':lambda:tick(4200),'page':lambda:mix(tick(3700,.9),at(tick(4300,.9),65)),
                'back':lambda:tick(3000,.95),'toggle':lambda:mix(tick(3500,.8),at(tick(4000,.7),55))},
}
os.makedirs('v3',exist_ok=True)
def save(n,y):
    with wave.open(f'v3/{n}.wav','wb') as w:
        w.setnchannels(1);w.setsampwidth(2);w.setframerate(SR);w.writeframes((y*32767).astype('<i2').tobytes())
for k,d in FAM.items():
    for r,fn in d.items():
        for v in range(3): save(f'{k}__{r}_{v+1}',fin(fn()))
import glob
print(len(glob.glob('v3/*.wav')))
# quick check: how pitched is each? ratio of spectral peak to mean (lower = more noise-like)
for f in sorted(glob.glob('v3/*select_1.wav')):
    w=wave.open(f);d=np.frombuffer(w.readframes(w.getnframes()),'<i2')/32768.
    s=np.abs(np.fft.rfft(d*np.hanning(len(d))));fr=np.fft.rfftfreq(len(d),1/SR)
    print(os.path.basename(f),round(len(d)/SR*1000),'ms  centroid',round((s*fr).sum()/s.sum()),'Hz  flatness',round(np.exp(np.log(s+1e-9).mean())/s.mean(),3))
