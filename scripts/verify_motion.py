#!/usr/bin/python3
"""Render native menu/island transitions in an isolated Wayland session."""
from datetime import datetime
from pathlib import Path
from hyprland_test_config import nested_config
import argparse
import hashlib
import json
import os
import shutil
import signal
import subprocess
import time
import tempfile

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_OUTPUT = ROOT/'build/motion-verification'


def run(*args, env=None):
    return subprocess.check_output(list(map(str, args)), env=env, text=True)


def wait(predicate, timeout=6):
    deadline = time.monotonic()+timeout
    while time.monotonic() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(.03)
    raise AssertionError('Timed out waiting for UI state')


def checked_process(process):
    assert process.poll() is None, f'UI exited with {process.returncode}'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument('--build-dir', type=Path, default=ROOT/'build')
    parser.add_argument('--fixture', type=Path)
    parser.add_argument('--skip-helper', action='store_true')
    parser.add_argument('--responsive', action='store_true', help='Check side capsules and island at 800, 1024, 1280 and 1600 logical pixels')
    options = parser.parse_args()
    build = options.build_dir.resolve()
    fixture_path = options.fixture.resolve() if options.fixture else build/'motion-ui-fixture'
    output = options.output.resolve(); output.mkdir(parents=True, exist_ok=True)
    original = json.loads(run('hyprctl', '-j', 'activeworkspace'))['name']
    occupied = {w['id'] for w in json.loads(run('hyprctl', '-j', 'workspaces')) if w['windows']}
    workspace = next(x for x in range(51, 80) if x not in occupied)
    compositor = bar = menu = None
    report = {'session': 'nested-wayland', 'personal_data': False, 'sequences': {},
              'binary_hashes': {name: hashlib.sha256((build/name).read_bytes()).hexdigest()
                                for name in ('anto-menu', 'anto-bar')},
              'build_dir': str(build),
              'artifacts': {'menu_source': 'native/menu/src/core', 'island_source': 'native/bar/view.cpp'}}
    with tempfile.TemporaryDirectory(prefix='anto-motion-wayland-') as temporary:
        folder = Path(temporary); home = folder/'home'
        binaries=folder/'bin';binaries.mkdir()
        programs={}
        for name in ('anto-menu','anto-bar','widget-pointer-fixture'):
            pinned=binaries/name;shutil.copyfile(build/name,pinned);pinned.chmod(0o755)
            assert pinned.read_bytes().startswith(b'\x7fELF'),f'Incomplete executable: {name}'
            programs[name]=pinned
        report['binary_hashes']={name:hashlib.sha256(programs[name].read_bytes()).hexdigest() for name in ('anto-menu','anto-bar')}
        if fixture_path.is_file():
            pinned=binaries/'motion-ui-fixture';shutil.copyfile(fixture_path,pinned);pinned.chmod(0o755)
            fixture_path=pinned
            report['helper_sha256']=hashlib.sha256(pinned.read_bytes()).hexdigest()
        assets = home/'.local/share/anto-desktop'; assets.mkdir(parents=True)
        for source in (build/'design').glob('*.css'):
            shutil.copyfile(source, assets/source.name)
        shutil.copyfile(ROOT/'native/menu/assets/tokens.css', assets/'tokens.css')
        palette = home/'.config/anto426-local/theme/colors.css'; palette.parent.mkdir(parents=True)
        shutil.copyfile(ROOT/'native/menu/assets/tokens.css', palette)
        env_file = folder/'environment.json'; save = folder/'save.py'
        save.write_text('import json,os,pathlib\npathlib.Path('+repr(str(env_file))+').write_text(json.dumps({key:os.environ.get(key,"") for key in ["WAYLAND_DISPLAY","HYPRLAND_INSTANCE_SIGNATURE","DBUS_SESSION_BUS_ADDRESS"]}))\n')
        config = folder/'hyprland.lua'; config.write_text(nested_config(save, windows=False))
        fake = folder/'backend'
        fake.write_text('''#!/usr/bin/python3
import sys
if sys.argv[1:3]==['notifications','snapshot']:print('false\\t0')
elif sys.argv[1:3]==['notifications','history']:print('[]')
else:print('volume\\t50%\\nnetwork\\tRete di prova\\nbluetooth\\tAttivo\\nbrightness\\t70%\\ndisplays\\tWayland\\nbattery\\t80%')
''')
        fake.chmod(0o700)
        base = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home/'.config'),
                    XDG_CACHE_HOME=str(folder/'cache'), XDG_DATA_HOME=str(home/'.local/share'),
                    XDG_STATE_HOME=str(folder/'state'), ANTO_LOCAL_CONFIG_ROOT=str(home/'.config/anto426-local'),
                    HYPRLAND_NO_RT='1', GIO_USE_VFS='local')
        run('hyprctl', 'dispatch', 'workspace', workspace)
        try:
            with (output/'compositor.log').open('w') as log:
                compositor = subprocess.Popen(['dbus-run-session', '--', 'Hyprland', '--config', str(config)], env=base, stdout=log, stderr=log)
                wait(lambda: env_file.exists() or compositor.poll() is not None, 12)
                assert env_file.exists(), 'Nested compositor did not start'
                child = dict(base, **json.loads(env_file.read_text()), GDK_BACKEND='wayland', GTK_A11Y='none',
                             ANTO_BAR_STYLE=str(build/'design/island.css'), ANTO_MENU_BACKEND=str(fake))
                def hypr(*args):return run('hyprctl', '-i', child['HYPRLAND_INSTANCE_SIGNATURE'], *args, env=child)
                monitors = wait(lambda: json.loads(hypr('-j', 'monitors')))
                for monitor in monitors[:-1]:hypr('output', 'remove', monitor['name'])
                time.sleep(.2); hypr('dismissnotify')
                assert not hypr('configerrors').strip(), hypr('configerrors')
                monitor = json.loads(hypr('-j', 'monitors'))[0]
                extent = (round(monitor['width']/monitor['scale']), round(monitor['height']/monitor['scale']))
                report['logical_size'] = extent
                (output/'session.json').write_text(json.dumps({key:child[key] for key in ['WAYLAND_DISPLAY','HYPRLAND_INSTANCE_SIGNATURE','DBUS_SESSION_BUS_ADDRESS']}))
                def layers(namespace=None):
                    records = [row for screen in json.loads(hypr('-j','layers')).values() for level in screen.get('levels',{}).values() for row in level]
                    return [row for row in records if namespace is None or row['namespace']==namespace]
                def capture(path):subprocess.run(['grim', str(path)], env=child, check=True, timeout=3, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
                def remote(binary, *arguments):
                    return subprocess.run([str(programs[binary]), *arguments], env=child, capture_output=True, text=True, check=True, timeout=5)
                def frames(name, operation):
                    destination = output/name; destination.mkdir(exist_ok=True)
                    recording=destination/'transition.mkv'
                    with (destination/'recorder.log').open('w') as recorder_log:
                        recorder=subprocess.Popen(['wf-recorder','-y','-D','-r','60','-c','libx264','-p','preset=ultrafast','-p','crf=18','-f',str(recording)],env=child,stdout=recorder_log,stderr=recorder_log)
                        record_start=time.monotonic();time.sleep(.2)
                        checked_process(recorder)
                        start=time.monotonic();operation();samples=[];first_mapped=None
                        try:
                            for target in (0, .05, .10, .16, .23, .34, .50, .75):
                                remaining=target-(time.monotonic()-start)
                                if remaining>0:time.sleep(remaining)
                                stamp=time.monotonic()-start
                                geometry=[{key:row[key] for key in ('x','y','w','h')} for row in layers('anto426-island')]
                                menus=[{key:row[key] for key in ('x','y','w','h')} for row in layers('anto426-menu')]
                                if menus and first_mapped is None:first_mapped=stamp
                                samples.append({'seconds':round(stamp,4),'island':geometry,'menu':menus})
                            if name=='menu-open':
                                deadline=start+7
                                while first_mapped is None or time.monotonic()<start+first_mapped+.65:
                                    assert time.monotonic()<deadline,'Menu did not map while entrance was recorded'
                                    stamp=time.monotonic()-start
                                    menus=[{key:row[key] for key in ('x','y','w','h')} for row in layers('anto426-menu')]
                                    if menus and first_mapped is None:first_mapped=stamp
                                    samples.append({'seconds':round(stamp,4),'island':[], 'menu':menus})
                                    time.sleep(.03)
                                report['menu_first_mapped_seconds']=round(first_mapped,4)
                            time.sleep(.12)
                        finally:
                            recorder.send_signal(signal.SIGINT);recorder.wait(timeout=4)
                        assert recorder.returncode==0,(destination/'recorder.log').read_text()
                    # Read back after animation, so screenshots cannot stall its
                    # Wayland frames or turn an entrance into a single final frame.
                    rate=30 if name=='menu-open' else 12
                    extract=['ffmpeg','-v','error','-i',str(recording),'-vf',f'fps={rate}']
                    if name!='menu-open':extract+=['-frames:v','14']
                    for stale in destination.glob('[0-9][0-9][0-9].png'):stale.unlink()
                    subprocess.run([*extract,'-y',str(destination/'%03d.png')],check=True,timeout=8)
                    for stale in destination.glob('[0-9][0-9].png'):stale.unlink()
                    pictures=sorted(destination.glob('[0-9][0-9][0-9].png'))
                    assert len(pictures)>=8,recording
                    offset=start-record_start
                    for sample in samples:
                        frame=min(len(pictures)-1,max(0,round((offset+sample['seconds'])*rate)))
                        sample['image']=str(pictures[frame].relative_to(output))
                    if name=='menu-open':
                        from PIL import Image,ImageChops,ImageStat
                        baseline=Image.open(pictures[0]).convert('RGB')
                        w,h=baseline.size;crop=(w//3,h//3,2*w//3,2*h//3)
                        baseline=baseline.crop(crop)
                        energies=[]
                        for path in pictures:
                            difference=ImageChops.difference(baseline,Image.open(path).convert('RGB').crop(crop))
                            energies.append(sum(ImageStat.Stat(difference).mean)/3)
                        final=max(energies[-3:]);assert final>2,'Recorded menu never became visible'
                        intermediate=[i for i,value in enumerate(energies) if .08*final<value<.92*final]
                        report['menu_open_visible_intermediate_frames']=len(intermediate)
                        report['menu_open_frame_energy']=energies
                        assert len(intermediate)>=2,'The menu appeared without a visible entrance transition'
                    report['sequences'][name]=samples
                    return samples
                if fixture_path.is_file() and not options.skip_helper:
                    fixture = subprocess.run([str(fixture_path)], env=child, text=True, capture_output=True, timeout=15)
                    (output/'helper.log').write_text(fixture.stdout+fixture.stderr)
                    assert fixture.returncode==0, fixture.stdout+fixture.stderr
                    assert 'WARNING' not in fixture.stderr and 'CRITICAL' not in fixture.stderr, fixture.stderr
                    report['motion_widget_contract'] = fixture.stdout.strip()
                with (output/'bar.log').open('w') as bar_log, (output/'menu.log').open('w') as menu_log:
                    bar=subprocess.Popen([str(programs['anto-bar'])], env=child, stdout=bar_log, stderr=bar_log)
                    wait(lambda: layers('anto426-island')); time.sleep(.3);checked_process(bar)
                    frames('island-open', lambda: remote('anto-bar','media'))
                    final=layers('anto426-island')[0];assert final['h']>100,final
                    for destination in ('notifications','media','notifications','media'):
                        remote('anto-bar',destination);time.sleep(.055)
                    frames('island-retarget', lambda: remote('anto-bar','notifications'))
                    frames('island-close', lambda: remote('anto-bar','toggle'))
                    wait(lambda: layers('anto426-island')[0]['h']<=44)
                    report['island_retarget_and_close']=True
                    def open_menu():
                        nonlocal menu
                        menu=subprocess.Popen([str(programs['anto-menu']),'shortcuts'], env=child, stdout=menu_log, stderr=menu_log)
                    frames('menu-open', open_menu)
                    wait(lambda: layers('anto426-menu'));checked_process(menu)
                    frames('menu-list-to-list', lambda: remote('anto-menu','power'))
                    frames('menu-list-to-grid', lambda: remote('anto-menu','capture'))
                    frames('menu-grid-to-list', lambda: remote('anto-menu','shortcuts'))
                    for page in ('power','capture','shortcuts','power','capture'):
                        remote('anto-menu',page);time.sleep(.04)
                    frames('menu-interrupted-navigation', lambda: remote('anto-menu','shortcuts'))
                    checked_process(menu)
                    # Real pointer press on the transparent outside area starts close.
                    pointer=[str(programs['widget-pointer-fixture']),'5',str(extent[1]//2),str(extent[0]),str(extent[1])]
                    initial_pid=menu.pid
                    def close_and_reopen():
                        subprocess.run(pointer,env=child,check=True,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE)
                        time.sleep(.055)
                        remote('anto-menu','capture')
                    frames('menu-close-reopen',close_and_reopen)
                    assert menu.pid==initial_pid and menu.poll() is None, 'Reopening during exit lost the existing menu'
                    assert layers('anto426-menu'), 'Menu disappeared after interrupted exit'
                    report['menu_close_reopen_interrupt']=True
                    clicks=[]
                    def close_menu():clicks.append(subprocess.Popen(pointer,env=child,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE))
                    frames('menu-close', close_menu)
                    for click in clicks:assert click.wait(timeout=3)==0
                    wait(lambda: menu.poll() is not None,3);assert menu.returncode==0
                    wait(lambda: not layers('anto426-menu'),3)
                    report['menu_navigation_and_close']=True
                    if options.responsive:
                        connector='ANTO-MOTION-SPACING'
                        original_connector=monitor['name']
                        spacing=[]
                        def screen_layers():
                            screens=json.loads(hypr('-j','layers'))
                            return [row for level in screens.get(connector,{}).get('levels',{}).values() for row in level]
                        def no_overlap(rows):
                            island=next(row for row in rows if row['namespace']=='anto426-island')
                            for row in rows:
                                if row['namespace'] not in ('anto426-bar-left','anto426-bar-right'):continue
                                x_overlap=min(row['x']+row['w'],island['x']+island['w'])-max(row['x'],island['x'])
                                y_overlap=min(row['y']+row['h'],island['y']+island['h'])-max(row['y'],island['y'])
                                assert x_overlap<=0 or y_overlap<=0,{'island':island,'side':row}
                            return [{key:row[key] for key in ('namespace','x','y','w','h')} for row in rows if row['namespace'] in ('anto426-island','anto426-bar-left','anto426-bar-right')]
                        hypr('output','create','headless',connector)
                        try:
                            for width in (800,1024,1280,1600):
                                hypr('keyword','monitor',f'{connector},{width}x720@60,auto,1')
                                actual=wait(lambda:next((m for m in json.loads(hypr('-j','monitors')) if m['name']==connector and round(m['width']/m['scale'])==width),None))
                                hypr('dispatch','focusmonitor',connector);time.sleep(.3)
                                wait(lambda:any(row['namespace']=='anto426-island' for row in screen_layers()))
                                subprocess.run(['gdbus','call','--session','--dest','org.anto426.Bar','--object-path','/org/anto426/Bar','--method','org.anto426.Bar.SetVisibility','false'],env=child,check=True,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE)
                                time.sleep(.5);compact=no_overlap(screen_layers())
                                subprocess.run(['gdbus','call','--session','--dest','org.anto426.Bar','--object-path','/org/anto426/Bar','--method','org.anto426.Bar.SetVisibility','true'],env=child,check=True,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE)
                                time.sleep(.7);expanded=no_overlap(screen_layers())
                                assert next(row for row in expanded if row['namespace']=='anto426-island')['h']>100
                                subprocess.run(['grim','-o',connector,str(output/f'spacing-{width}.png')],env=child,check=True,timeout=3,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE)
                                spacing.append({'width':width,'compact':compact,'expanded':expanded})
                        finally:
                            hypr('dispatch','focusmonitor',original_connector)
                            hypr('output','remove',connector);time.sleep(.2)
                        report['responsive_spacing']=spacing
                    settings=home/'.config/gtk-4.0/settings.ini';settings.parent.mkdir(parents=True,exist_ok=True)
                    settings.write_text('[Settings]\ngtk-enable-animations=false\n')
                    menu=subprocess.Popen([str(programs['anto-menu']),'capture'],env=child,stdout=menu_log,stderr=menu_log)
                    wait(lambda:layers('anto426-menu'));time.sleep(.1)
                    started=time.monotonic()
                    subprocess.run(pointer,env=child,check=True,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE)
                    menu.wait(timeout=2);assert menu.returncode==0
                    report['reduced_motion_menu_close_seconds']=round(time.monotonic()-started,4)
                    remote('anto-bar','quit');bar.wait(timeout=4);assert bar.returncode==0
                for name in ('menu.log','bar.log'):
                    diagnostic=(output/name).read_text()
                    assert 'WARNING' not in diagnostic and 'CRITICAL' not in diagnostic, name+': '+diagnostic
                report['passed']=True
        finally:
            for process in (menu,bar,compositor):
                if process and process.poll() is None:
                    process.terminate()
                    try:process.wait(timeout=4)
                    except subprocess.TimeoutExpired:process.kill();process.wait()
            if json.loads(run('hyprctl','-j','activeworkspace'))['id']==workspace:
                run('hyprctl','dispatch','workspace',original)
            report['verified_at']=datetime.now().astimezone().isoformat()
            (output/'report.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(report,ensure_ascii=False))


if __name__=='__main__':main()
