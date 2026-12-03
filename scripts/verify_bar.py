#!/usr/bin/python3
"""Verify Anto Island in a private Wayland compositor and D-Bus session."""
from datetime import datetime
from pathlib import Path
from hyprland_test_config import nested_config
import argparse
import json
import os
import shutil
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_OUTPUT = ROOT/'build/bar-verification'

def run(*args, env=None):
    return subprocess.check_output(list(map(str,args)), env=env, text=True)

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument('--hold', type=int, default=0)
    parser.add_argument('--keyboard-only', action='store_true')
    options=parser.parse_args()
    options.output.mkdir(parents=True, exist_ok=True)
    original=json.loads(run('hyprctl','-j','activeworkspace'))['name']
    occupied={x['id'] for x in json.loads(run('hyprctl','-j','workspaces')) if x['windows']}
    workspace=next(x for x in range(51,80) if x not in occupied)
    compositor=None
    with tempfile.TemporaryDirectory(prefix='anto-bar-wayland-') as temporary:
        folder=Path(temporary)
        home=folder/'home';assets=home/'.local/share/anto-desktop';assets.mkdir(parents=True)
        for source in (ROOT/'build/design').glob('*.css'):
            shutil.copyfile(source,assets/source.name)
        shutil.copyfile(ROOT/'native/menu/assets/tokens.css',assets/'tokens.css')
        palette=home/'.config/anto426-local/theme/colors.css';palette.parent.mkdir(parents=True)
        shutil.copyfile(ROOT/'native/menu/assets/tokens.css',palette)
        env_file=folder/'environment.json';save=folder/'save.py'
        save.write_text('import json,os,pathlib\npathlib.Path('+repr(str(env_file))+').write_text(json.dumps({key:os.environ.get(key,"") for key in ["WAYLAND_DISPLAY","HYPRLAND_INSTANCE_SIGNATURE","DBUS_SESSION_BUS_ADDRESS"]}))\n')
        config=folder/'hyprland.lua';config.write_text(nested_config(save,windows=False))
        base=dict(os.environ,HOME=str(home),XDG_CONFIG_HOME=str(home/'.config'),XDG_CACHE_HOME=str(folder/'cache'),XDG_DATA_HOME=str(home/'.local/share'),XDG_STATE_HOME=str(folder/'state'),ANTO_LOCAL_CONFIG_ROOT=str(home/'.config/anto426-local'),HYPRLAND_NO_RT='1',GIO_USE_VFS='local')
        run('hyprctl','dispatch','workspace',workspace)
        with (options.output/'compositor.log').open('w') as log:
            try:
                compositor=subprocess.Popen(['dbus-run-session','--','Hyprland','--config',str(config)],env=base,stdout=log,stderr=log)
                deadline=time.monotonic()+12
                while not env_file.exists() and compositor.poll() is None and time.monotonic()<deadline:
                    time.sleep(.1)
                assert env_file.exists(),'Nested compositor did not start'
                child=dict(base,**json.loads(env_file.read_text()),GDK_BACKEND='wayland',GTK_A11Y='none',ANTO_BAR_STYLE=str(ROOT/'build/design/island.css'),ANTO_BAR_OUTPUT=str(options.output.resolve()),ANTO_BAR_HOLD=str(options.hold))
                def hypr(*args):return run('hyprctl','-i',child['HYPRLAND_INSTANCE_SIGNATURE'],*args,env=child)
                deadline=time.monotonic()+5
                monitors=[]
                while not monitors and time.monotonic()<deadline:
                    time.sleep(.1);monitors=json.loads(hypr('-j','monitors'))
                assert monitors,'Nested Wayland output did not appear'
                for monitor in monitors[:-1]:
                    hypr('output','remove',monitor['name'])
                time.sleep(.2);hypr('dismissnotify')
                assert not hypr('configerrors').strip(),hypr('configerrors')
                (options.output/'session.json').write_text(json.dumps({key:child[key] for key in ['WAYLAND_DISPLAY','HYPRLAND_INSTANCE_SIGNATURE','DBUS_SESSION_BUS_ADDRESS']}))
                if options.keyboard_only:child['ANTO_BAR_KEYBOARD_ONLY']='1'
                subprocess.run(['/usr/bin/python3',str(ROOT/'native/bar/tests/notifications.py')],env=child,check=True,timeout=75+options.hold)
                report=json.loads((options.output/'report.json').read_text())
                report.update(verified_at=datetime.now().astimezone().isoformat(),session='nested-wayland',personal_data=False)
                (options.output/'report.json').write_text(json.dumps(report,indent=2)+'\n')
                print(json.dumps(report,ensure_ascii=False))
            finally:
                if compositor and compositor.poll() is None:
                    compositor.terminate()
                    try:compositor.wait(timeout=4)
                    except subprocess.TimeoutExpired:compositor.kill();compositor.wait()
                if json.loads(run('hyprctl','-j','activeworkspace'))['id']==workspace:
                    run('hyprctl','dispatch','workspace',original)

if __name__=='__main__':
    main()
