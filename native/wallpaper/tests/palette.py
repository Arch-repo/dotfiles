"""Check palette readability and ANSI semantics over extremes and varied wallpaper hues."""
import random
import shlex
import subprocess
import sys

def luminance(color):
    channels = [int(color[i:i+2],16)/255 for i in (1,3,5)]
    linear = [v/12.92 if v <= .04045 else ((v+.055)/1.055)**2.4 for v in channels]
    return sum(v*w for v,w in zip(linear,(.2126,.7152,.0722)))

def contrast(a,b):
    a,b=sorted((luminance(a),luminance(b)))
    return (b+.05)/(a+.05)

rng = random.Random(426)
samples = [(n,n,n,n,n,n) for n in (0,16,64,128,192,255)]
samples += [(30,30,30,*rgb) for rgb in ((255,0,0),(0,255,0),(0,0,255),(255,255,0),(255,0,255),(0,255,255))]
samples += [tuple(rng.randrange(256) for _ in range(6)) for _ in range(160)]
for sample in samples:
    output = subprocess.check_output([sys.argv[1], 'palette-samples', *map(str,sample)],text=True)
    colors = dict(shlex.split(line)[0].split('=',1) for line in output.splitlines())
    assert contrast(colors['foreground'],colors['background']) >= 7, sample
    assert contrast(colors['selected_fg'],colors['accent']) >= 4.5, sample
    for name in ('muted','gray','red','green','yellow','orange','pink','purple','blue','cyan'):
        assert contrast(colors[name],colors['background']) >= 4.5, (sample,name)
    blue,cyan=colors['blue'],colors['cyan']
    assert int(blue[5:7],16) > int(blue[1:3],16), (sample,blue)
    assert int(cyan[3:5],16) > int(cyan[1:3],16), (sample,cyan)
print(f'palette: {len(samples)} grayscale/extreme/random samples passed contrast and ANSI semantics')
