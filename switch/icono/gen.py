import math,random
random.seed(7)
W=1024
def poly(pts): return ' '.join(f'{x:.1f},{y:.1f}' for x,y in pts)
def ring(cx,cy,rx,ry,j,n=90):
    p=[]
    for i in range(n):
        a=2*math.pi*i/n; k=1+random.uniform(-j,j); p.append((cx+rx*k*math.cos(a),cy+ry*k*math.sin(a)))
    return p
cx,cy=512,425
o=[f'''<!doctype html><html><body style="margin:0;background:#000;overflow:hidden"><svg xmlns="http://www.w3.org/2000/svg" width="1024" height="1024" viewBox="0 0 1024 1024">
<defs>
<radialGradient id="bg" cx="50%" cy="42%" r="75%"><stop offset="0" stop-color="#5a1406"/><stop offset=".5" stop-color="#220705"/><stop offset="1" stop-color="#060203"/></radialGradient>
<radialGradient id="po" cx="50%" cy="50%" r="50%"><stop offset="0" stop-color="#fffbe0"/><stop offset=".28" stop-color="#ffd45a"/><stop offset=".6" stop-color="#f4731a"/><stop offset="1" stop-color="#8d1605"/></radialGradient>
<linearGradient id="st" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#4b3a35"/><stop offset=".5" stop-color="#1d1413"/><stop offset="1" stop-color="#0b0706"/></linearGradient>
<linearGradient id="tx" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#fff3c4"/><stop offset=".5" stop-color="#ffb648"/><stop offset="1" stop-color="#e2571a"/></linearGradient>
<filter id="g1" x="-60%" y="-60%" width="220%" height="220%"><feGaussianBlur stdDeviation="48"/></filter>
<filter id="g2" x="-60%" y="-60%" width="220%" height="220%"><feGaussianBlur stdDeviation="9"/></filter>
<filter id="fi" x="-20%" y="-20%" width="140%" height="140%"><feTurbulence type="turbulence" baseFrequency=".011 .019" numOctaves="4" seed="9"/><feDisplacementMap in="SourceGraphic" scale="80"/><feGaussianBlur stdDeviation="3"/></filter>
<clipPath id="in"><ellipse cx="{cx}" cy="{cy}" rx="222" ry="300"/></clipPath></defs>
<rect width="1024" height="1024" fill="url(#bg)"/>
<ellipse cx="{cx}" cy="{cy}" rx="330" ry="400" fill="#ff5a12" opacity=".55" filter="url(#g1)"/>''']
for s in (-1,1):   # cuernos de piedra
    for (b,w,h,l) in ((-250,60,-330,130),(-60,70,-120,150),(150,64,120,120)):
        x=cx+s*(235 if b!=-250 else 190); y=cy+b
        o.append(f'<path d="M{x} {y+w} Q{x+s*l*.8} {y+20} {x+s*l} {y-130} Q{x+s*l*.45} {y-40} {x-s*10} {y-w} Z" fill="url(#st)" stroke="#7a2a10" stroke-width="5"/>')
o.append(f'<polygon points="{poly(ring(cx,cy,300,385,.035))}" fill="url(#st)" stroke="#8d3312" stroke-width="6"/>')
o.append(f'<polygon points="{poly(ring(cx,cy,252,332,.02))}" fill="#120807"/>')
o.append(f'<ellipse cx="{cx}" cy="{cy}" rx="236" ry="314" fill="none" stroke="#ff8a2a" stroke-width="22" filter="url(#g2)"/><g clip-path="url(#in)"><ellipse cx="{cx}" cy="{cy}" rx="230" ry="308" fill="url(#po)"/><g filter="url(#fi)">')
for k in range(9):
    r=40+k*30; c=['#fff0a8','#ffb43a','#c93c08'][k%3]
    o.append(f'<ellipse cx="{cx}" cy="{cy}" rx="{r*.75:.0f}" ry="{r}" fill="none" stroke="{c}" stroke-width="{13}" opacity=".6"/>')
o.append('</g></g>')
for i in range(26):   # grietas incandescentes en la piedra
    a=2*math.pi*(i+random.random()*.6)/26; p=[]
    for t in (.0,.4,.75):
        aa=a+random.uniform(-.05,.05); p.append((cx+(252+44*t)*math.cos(aa),cy+(332+48*t)*math.sin(aa)))
    o.append(f'<polyline points="{poly(p)}" fill="none" stroke="#ff7a1e" stroke-width="5" opacity=".8"/>')
for i in range(60):
    x=random.uniform(40,984);y=random.uniform(20,800);r=random.uniform(2,6)
    o.append(f'<circle cx="{x:.0f}" cy="{y:.0f}" r="{r:.1f}" fill="#ffb24a" opacity="{random.uniform(.3,.9):.2f}"/>')
T="font-family=\"Georgia,'Times New Roman',serif\" font-weight=\"bold\" text-anchor=\"middle\""
o.append(f'''<text x="{cx}" y="{cy+92}" {T} font-size="270" fill="#2a0703" stroke="#fff0b0" stroke-width="6" paint-order="stroke" letter-spacing="-8">NX</text>
<rect x="0" y="826" width="1024" height="198" fill="#080303" opacity=".86"/><rect x="0" y="820" width="1024" height="8" fill="#e2631c"/>
<text x="512" y="968" {T} font-size="166" fill="url(#tx)" textLength="920" lengthAdjust="spacingAndGlyphs">NoXblivion</text></svg></body></html>''')
open('icono.html','w').write('\n'.join(o))
