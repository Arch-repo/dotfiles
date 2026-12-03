-- Check generated state without a running compositor.
package.path = arg[1] .. "/.config/hypr/?.lua;" .. package.path
local seen = {}
hl = {
    monitor = function(spec) seen.monitor = spec end,
    workspace_rule = function(spec) seen.workspace = spec end,
    window_rule = function(spec) seen.window = spec end,
    get_config = function(key)
        if key == "decoration.blur.enabled" then return true end
        if key == "input.kb_layout" then return "us" end
    end,
    config = function(spec) seen.config = spec end,
    dispatch = function(dispatcher) seen.dispatcher = dispatcher end,
}
local function factory(spec) return spec end
hl.dsp = {focus = factory, window = {move = factory, resize = factory,
    float = factory, pin = factory, alter_zorder = factory}, exec_cmd = factory}
local runtime = require("lua.runtime")
runtime.keyword("monitor", "eDP-1,2560x1600@120,0x0,1.6,transform,0")
assert(seen.monitor.scale == 1.6 and seen.monitor.transform == 0)
runtime.keyword("monitor", "HDMI-A-1,3840x2160@60,0x0,2,mirror,eDP-1")
assert(seen.monitor.mirror == "eDP-1" and seen.monitor.mode == "3840x2160@60")
runtime.keyword("monitor", "DP-1,disable")
assert(seen.monitor.disabled and seen.monitor.output == "DP-1")
assert(not pcall(runtime.keyword, "monitor", "DP-1,preferred,auto,1,nonsense,1"))
runtime.keyword("workspace", "2,monitor:eDP-1,defaultName:eDP·2,persistent:true,default:false")
assert(seen.workspace.workspace == "2" and seen.workspace.default_name == "eDP·2")
assert(seen.workspace.persistent and seen.workspace.default == false)
runtime.keyword("windowrule", "rounding 28, match:class ^ghostty$")
assert(seen.window.rounding == 28 and seen.window.match.class == "^ghostty$")
runtime.keyword("decoration:blur:enabled", "0")
assert(seen.config["decoration.blur.enabled"] == false)
runtime.keyword("input:kb_layout", "it,us")
assert(seen.config["input.kb_layout"] == "it,us")
assert(not pcall(runtime.keyword, "missing:option", "1"))
runtime.dispatch("movetoworkspacesilent", "name:eDP·2,address:0x123")
assert(seen.dispatcher.workspace == "name:eDP·2" and not seen.dispatcher.follow)
assert(seen.dispatcher.window == "address:0x123")
runtime.dispatch("resizeactive", "exact 640 420")
assert(seen.dispatcher.x == 640 and seen.dispatcher.y == 420 and not seen.dispatcher.relative)
runtime.dispatch("resizeactive", "-20 30")
assert(seen.dispatcher.x == -20 and seen.dispatcher.y == 30 and seen.dispatcher.relative)
runtime.dispatch("resizewindowpixel", "exact 900 580,address:0x456")
assert(seen.dispatcher.window == "address:0x456" and seen.dispatcher.x == 900 and not seen.dispatcher.relative)
runtime.dispatch("setfloating", "address:0x456")
assert(seen.dispatcher.window == "address:0x456" and seen.dispatcher.action == "set")
runtime.dispatch("alterzorder", "top")
assert(seen.dispatcher.mode == "top")
runtime.dispatch("pin", "off")
assert(seen.dispatcher.action == "unset")
assert(not pcall(runtime.dispatcher, "unsupported-command", ""))
print("Generated layouts, live settings and window geometry passed")
