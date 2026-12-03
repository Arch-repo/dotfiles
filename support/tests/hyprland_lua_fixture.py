#!/usr/bin/env python3
"""Check the migration without touching the live desktop."""
from pathlib import Path
import importlib.util
import json
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('hyprctl_compat', ROOT / 'scripts/hyprctl-compat.py')
compat = importlib.util.module_from_spec(spec)
spec.loader.exec_module(compat)
subprocess.run(['lua', str(ROOT / 'support/tests/hyprland-runtime-fixture.lua'), str(ROOT)], check=True)
for args in [['-j', 'monitors'], ['-i', 'other-session', 'devices', '-j'],
             ['dispatch', 'hl.dsp.focus({workspace=1})']]:
    assert compat.translate(args) == args
argument = 'printf "è · \\\"quoted\\\""; $(touch /tmp/never-execute-anto-test)\nnext'
converted = compat.translate(['-i', 'isolated', 'dispatch', 'exec', argument])
assert converted[:3] == ['-i', 'isolated', 'eval']
literal = json.dumps(argument, ensure_ascii=False)
check = 'anto_hypr={dispatch=function(name,value) assert(name=="exec"); assert(value==' + literal + ') end}\n' + converted[3]
subprocess.run(['lua', '-'], input=check, text=True, check=True)
sys.path.insert(0, str(ROOT / 'scripts'))
from hyprland_test_config import nested_config
with tempfile.TemporaryDirectory(prefix='anto-lua-parse-') as folder:
    config = Path(folder) / 'hyprland.lua'
    config.write_text(nested_config(Path(folder) / 'save.py', rules=['size 640 420, match:class ^test$']))
    result = subprocess.run(['Hyprland', '--verify-config', '-c', str(config)], text=True, capture_output=True)
    assert result.returncode == 0 and 'config ok' in result.stdout, result.stdout + result.stderr
print('Lua validation, CLI flags and literal argument safety passed')
