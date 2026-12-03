"""Capture contracts: logical coordinates, native outputs, shared shortcuts and errors."""
from pathlib import Path
import base64
import json
import os
import subprocess
import sys
import tempfile
import time

backend, frontend = map(lambda p: str(Path(p).resolve()), sys.argv[1:])
png = base64.b64decode('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAusB9Wl6ZQAAAABJRU5ErkJggg==')
with tempfile.TemporaryDirectory(prefix='anto-capture-') as folder:
    root = Path(folder)
    tool = root / 'tool'
    tool.write_text('''#!/usr/bin/python3
import json,os,pathlib,sys
name=pathlib.Path(sys.argv[0]).name
root=pathlib.Path(os.environ['CAPTURE_FIXTURE'])
with (root/'calls').open('a') as f: f.write(json.dumps([name,*sys.argv[1:]])+'\\n')
if name=='hyprctl':
 print(json.dumps([{'name':'portrait','focused':False,'scale':2,'transform':1,'x':-1080},
                   {'name':'eDP-1','focused':True,'scale':1.6,'transform':0}])
       if 'monitors' in sys.argv else json.dumps({'at':[-320,90],'size':[800,600]}))
elif name=='slurp':
 if os.environ.get('CANCEL'): sys.exit(1)
 print('-1400,900 320x100')
elif name=='grim':
 if os.environ.get('FAIL'): print('capture failed',file=sys.stderr);sys.exit(4)
 sys.stdout.buffer.write((root/'source.png').read_bytes())
elif name=='wl-copy': (root/'clipboard').write_bytes(sys.stdin.buffer.read())
else:
 with (root/'direct').open('a') as f: f.write(json.dumps(sys.argv[1:])+'\\n')
''')
    tool.chmod(0o700)
    for name in ('hyprctl', 'slurp', 'grim', 'wl-copy', 'direct-backend'):
        (root / name).symlink_to(tool)
    (root / 'source.png').write_bytes(png)
    env = dict(os.environ, CAPTURE_FIXTURE=folder, ANTO_MENU_NO_NOTIFY='1',
               ANTO_MENU_SCREENSHOT_DIR=str(root/'screens'),
               ANTO_MENU_BACKEND=str(root/'direct-backend'))
    for name in ('HYPRCTL', 'SLURP', 'GRIM', 'WL_COPY'):
        env['ANTO_MENU_'+name] = str(root / name.lower().replace('_','-'))
    def run(mode, **extra):
        return subprocess.run([backend, 'capture', mode], env=dict(env, **extra),
                              capture_output=True, text=True, timeout=4)
    def calls():
        return [json.loads(line) for line in (root/'calls').read_text().splitlines()]
    for mode, option, value in [('monitor','-o','eDP-1'),
                                ('window','-g','-320,90 800x600'),
                                ('area','-g','-1400,900 320x100'),
                                ('clipboard-area','-g','-1400,900 320x100')]:
        result = run(mode)
        assert result.returncode == 0, result.stderr
        assert Path(result.stdout.strip()).read_bytes() == png
        assert (root/'clipboard').read_bytes() == png
        assert ['grim', option, value, '-'] in calls()
        assert ['wl-copy','--type','image/png'] in calls()
    count = len(list((root/'screens').glob('*.png')))
    assert run('area', CANCEL='1').returncode == 0
    assert len(list((root/'screens').glob('*.png'))) == count
    result = run('monitor', FAIL='1')
    assert result.returncode != 0 and 'capture failed' in result.stderr
    assert len(list((root/'screens').glob('*.png'))) == count
    for mode in ('area','window','monitor'):
        subprocess.run([frontend, 'capture-'+mode+'-now'], env=env, check=True, timeout=3)
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        if (root/'direct').exists() and len((root/'direct').read_text().splitlines()) == 3:
            break
        time.sleep(.02)
    direct = [json.loads(line) for line in (root/'direct').read_text().splitlines()]
    assert sorted(direct) == sorted([['capture', mode] for mode in ('area','window','monitor')])
print('capture: output selection, fractional/rotated layout, negative logical coordinates, PNG copy, cancellation, errors and shortcuts passed')
