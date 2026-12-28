"""Write the mark as SVG: 12 exact line-and-arc outlines, no masks. Same geometry as kumihimo_icon.slang."""
import math
import pathlib
here = pathlib.Path(__file__).resolve().parent
H, G, M = .086, .032, .36
L, K, PI = 1 - H - M, H + G, math.pi
class Loop:  # round-ended loop of radius R, rotated by a
    def __init__(s, R, a): s.R, s.a, s.per = R, a, 4*L + 2*PI*R; s.j = [0, 2*L, 2*L+PI*R, 4*L+PI*R]
    def at(s, u):
        u %= s.per; R = s.R; j = s.j
        if u < j[1]: q = (-L+u, -R)
        elif u < j[2]: t = (u-j[1])/R - PI/2; q = (L+R*math.cos(t), R*math.sin(t))
        elif u < j[3]: q = (L-(u-j[2]), R)
        else: t = (u-j[3])/R + PI/2; q = (-L+R*math.cos(t), R*math.sin(t))
        c, n = math.cos(s.a), math.sin(s.a); return (c*q[0]-n*q[1], n*q[0]+c*q[1])
    def f(s, p):
        c, n = math.cos(s.a), math.sin(s.a); x, y = c*p[0]+n*p[1], c*p[1]-n*p[0]
        return math.hypot(max(abs(x)-L, 0), y) - s.R
def hit(A, B, near):  # parameter on A where it meets B, closest to `near`
    best, N = None, 4000
    for k in range(N):
        a, b = k*A.per/N, (k+1)*A.per/N
        if B.f(A.at(a))*B.f(A.at(b)) <= 0:
            for _ in range(50):
                m = (a+b)/2
                if B.f(A.at(a))*B.f(A.at(m)) <= 0: b = m
                else: a = m
            d = math.dist(A.at(a), near)
            if best is None or d < best[0]: best = (d, a)
    return best[1]
def arc(A, u0, u1):  # path commands along A, the short way round
    d = (u1-u0) % A.per; fwd = d <= A.per/2
    if not fwd: d -= A.per
    marks = sorted({(j-u0) % A.per if fwd else -((u0-j) % A.per) for j in A.j}, key=abs)
    stops = [m for m in marks if 1e-6 < abs(m) < abs(d)-1e-6] + [d]
    out, prev = '', 0
    for m in stops:
        mid = (u0+(prev+m)/2) % A.per; x, y = A.at(u0+m)
        curved = A.j[1] < mid < A.j[2] or mid > A.j[3]
        out += (f'A{S(A.R)} {S(A.R)} 0 0 {int(fwd)} ' if curved else 'L') + f'{P(x)} {P(y)}'; prev = m
    return out
S = lambda v: f'{v*240:.2f}'.rstrip('0').rstrip('.')
P = lambda v: f'{256+v*240:.2f}'.rstrip('0').rstrip('.')
def piece(r, a0, a1, k):
    a = r*PI/3; out, inn, cut = Loop(M+H, a), Loop(M-H, a), Loop(M+k, a-PI/3)
    C = []  # where the loop's centre line crosses the loop above it
    line = Loop(M, a)
    for deg in (a0, a1):
        t = math.radians(deg) + a
        off = lambda u: abs(math.remainder(math.atan2(*line.at(u)[::-1]) - t, 2*PI))
        C.append(line.at(min((k*line.per/3000 for k in range(3000)), key=off)))
    o0, o1, i0, i1 = hit(out,cut,C[0]), hit(out,cut,C[1]), hit(inn,cut,C[0]), hit(inn,cut,C[1])
    x, y = out.at(o0)
    return (f'M{P(x)} {P(y)}' + arc(out,o0,o1) + arc(cut, hit(cut,out,out.at(o1)), hit(cut,inn,inn.at(i1)))
            + arc(inn,i1,i0) + arc(cut, hit(cut,inn,inn.at(i0)), hit(cut,out,out.at(o0))) + 'Z')
d = [piece(r, *q) for r in range(6) for q in ((-30, 60, K), (60, 150, -K))]
g = .36**2 + .42**2; gx, gy = .18/g, .21/g
paths = '\n'.join(f'    <path d="{p}"/>' for p in d)
def grad(): return (f'<linearGradient id="cord" gradientUnits="userSpaceOnUse" x1="{P(-gx)}" y1="{P(-gy)}" x2="{P(gx)}" y2="{P(gy)}">'
    '<stop offset="0" stop-color="#b29fff"/><stop offset="1" stop-color="#7366f0"/></linearGradient>')
(here / 'kumihimo-mark.svg').write_text(newline='\n', data=f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512">
  <defs>{grad()}</defs>
  <g fill="url(#cord)">
{paths}
  </g>
</svg>
''')
# One color, the text color of whatever shows it: the form Kumihimo's own icons support, which take no gradients.
(here / 'kumihimo-mark-mono.svg').write_text(newline='\n', data=f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512">
  <g fill="currentColor">
{paths}
  </g>
</svg>
''')
k = 256/1.36/240; o = 256*(1-k)
(here / 'kumihimo-icon.svg').write_text(newline='\n', data=f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512">
  <defs>{grad()}<linearGradient id="tile" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#222331"/><stop offset="1" stop-color="#11131b"/></linearGradient></defs>
  <rect width="512" height="512" rx="112.64" fill="url(#tile)"/>
  <g fill="url(#cord)" transform="translate({o:.3f} {o:.3f}) scale({k:.5f})">
{paths}
  </g>
</svg>
''')
