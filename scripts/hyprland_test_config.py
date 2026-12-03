"""Build a Lua-only nested config without production session autostart."""
from pathlib import Path
import json
import shlex

ROOT = Path(__file__).resolve().parents[1]


def nested_config(save_environment, *, rules=(), windows=True, glass=True):
    quoted = lambda value: json.dumps(str(value), ensure_ascii=False)
    lines = [
        'package.path = ' + quoted(ROOT / '.config/hypr/?.lua') + ' .. ";" .. package.path',
        'local runtime = require("lua.runtime")',
        'hl.monitor({output="", mode="1280x800", position="auto", scale=1})',
        'hl.config({animations={enabled=false}, general={border_size=0}})',
    ]
    if glass:
        lines.extend([
            'dofile(' + quoted(Path.home() / '.config/anto426-local/hypr/glass-loader.lua') + ')',
            'require("lua.glass")',
        ])
    if windows:
        lines.append('require("lua.windowrule")')
    lines.extend('runtime.keyword("windowrule", ' + quoted(rule) + ')' for rule in rules)
    command = 'python3 ' + shlex.quote(str(save_environment))
    lines.append('hl.on("hyprland.start", function() hl.exec_cmd(' + quoted(command) + ') end)')
    return '\n'.join(lines) + '\n'
