"""Generate handcuff, breaking glass and electronic sound effects."""
from pathlib import Path
import random,struct,wave
from math import sin,tau,exp
root=Path(__file__).resolve().parents[2]/"Game/SourceArt/Street"
rng=random.Random(614)
def write(name,rate,data):
    with wave.open(str(root/(name+".wav")),"wb") as f:
        f.setparams((1,2,rate,0,"NONE","NONE"))
        f.writeframes(b"".join(struct.pack("<h",int(max(-.99,min(.99,x))*32767)) for x in data))

for name in ("S_Cuff","S_Glass","S_Beep"):
    rate=44100
    data=[0.]*rate
    for i in range(38 if name=="S_Glass" else 4):
        glass=name=="S_Glass"
        start=int(rate*(rng.random()**3*.36 if glass else (.0,.038,.23,.277)[i]))
        pitch=rng.uniform(1500,8700) if glass else rng.uniform(1150,4100)
        for j in range(rate//2):
            t=j/rate
            value=exp(-t*(23 if glass else 65))*(sin(tau*pitch*t)+rng.uniform(-1.,1.))
            if name=="S_Beep":
                value=(sin(tau*410*t)+sin(tau*515*t)+.22*sin(tau*820*t))*min(1,t*100,max(0,(.18-t)*30))
            data[start+j]+=value
    peak=max(map(abs,data))
    write(name,rate,[.88*x/peak for x in data])
