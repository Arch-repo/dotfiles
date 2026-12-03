-- Hyprland 0.57+ entry point. Machine-local state stays outside Git.
local directory = debug.getinfo(1, "S").source:sub(2):match("^(.*)/")
package.path = directory .. "/?.lua;" .. package.path
local runtime = require("lua.runtime")

-- Existing native services use the Anto launcher for typed Lua mutations.
local path = os.getenv("PATH") or "/usr/bin"
local local_bin = runtime.home .. "/.local/bin"
local entries = {local_bin}
for entry in path:gmatch("[^:]+") do
    if entry ~= local_bin then entries[#entries + 1] = entry end
end
hl.env("PATH", table.concat(entries, ":"))
runtime.generated(runtime.state .. "/hypr/monitors.conf")
require("lua.programs")
require("lua.autostart")
require("lua.environment")
require("lua.appearance")
dofile(runtime.state .. "/hypr/glass-loader.lua")
require("lua.glass")
require("lua.animation")
require("lua.layout")
require("lua.misc")
require("lua.input")
require("lua.keybinding")
require("lua.windowrule")
runtime.generated(runtime.state .. "/hypr/workspaces.conf", true)
