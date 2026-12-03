-- Data bridge for the machine-local files written by the native C services.
-- Static compositor configuration lives in Lua; these files remain shared
-- data with Hyprlock, palette generation, and the display/workspace services.
local M = {}
local home = os.getenv("HOME")
M.home = home
M.config = os.getenv("XDG_CONFIG_HOME") or (home .. "/.config")
M.state = os.getenv("ANTO_LOCAL_CONFIG_ROOT") or (M.config .. "/anto426-local")

local function trim(value) return value:match("^%s*(.-)%s*$") end
local function split(value, separator)
    local fields = {}
    for item in (value .. separator):gmatch("(.-)" .. separator) do
        fields[#fields + 1] = trim(item)
    end
    return fields
end
local function scalar(value)
    if value == "true" or value == "yes" or value == "on" then return true end
    if value == "false" or value == "no" or value == "off" then return false end
    return tonumber(value) or value
end
M.scalar = scalar

function M.lines(path, callback, optional)
    local file, reason = io.open(path, "r")
    if not file then
        assert(optional, reason)
        return
    end
    for line in file:lines() do
        if not line:match("^%s*#") and line:match("%S") then callback(line) end
    end
    file:close()
end

function M.palette()
    local values = {}
    M.lines(M.state .. "/hypr/theme.generated.conf", function(line)
        local key, value = line:match("^%s*%$([%w_]+)%s*=%s*(.-)%s*$")
        if key then values[key] = value end
    end)
    return values
end

function M.keyword(key, value)
    if key == "monitor" then
        local parts = split(value, ",")
        local spec = { output = parts[1] }
        if parts[2] == "disable" or parts[2] == "disabled" then
            spec.disabled = true
        else
            spec.mode, spec.position, spec.scale = parts[2], parts[3], scalar(parts[4])
            for i = 5, #parts, 2 do
                assert(parts[i] == "transform" or parts[i] == "mirror" or parts[i] == "vrr"
                    or parts[i] == "bitdepth" or parts[i] == "cm", "Unknown monitor field: " .. parts[i])
                spec[parts[i]] = scalar(parts[i + 1])
            end
        end
        hl.monitor(spec)
    elseif key == "workspace" then
        local parts = split(value, ",")
        local spec = { workspace = parts[1] }
        local aliases = { defaultName = "default_name", bordersize = "border_size",
            on_created_empty = "on_created_empty" }
        for i = 2, #parts do
            local name, setting = parts[i]:match("^([^:]+):(.*)$")
            assert(name, "Invalid workspace field: " .. parts[i])
            spec[aliases[name] or name] = scalar(setting)
        end
        hl.workspace_rule(spec)
    elseif key == "windowrule" then
        local parts = split(value, ",")
        local effect, setting = parts[1]:match("^(%S+)%s+(.+)$")
        assert(effect, "Invalid generated window rule")
        local spec = { match = {} }
        spec[effect] = scalar(setting)
        for i = 2, #parts do
            local name, match = parts[i]:match("^match:([^%s]+)%s+(.+)$")
            assert(name, "Invalid window matcher: " .. parts[i])
            spec.match[name] = scalar(match)
        end
        hl.window_rule(spec)
    else
        local name = key:gsub(":", ".")
        local current, reason = hl.get_config(name)
        assert(current ~= nil, reason or ("Unknown config option: " .. key))
        local setting = scalar(value)
        if type(current) == "boolean" and type(setting) == "number" then setting = setting ~= 0 end
        if type(current) == "string" then setting = value end
        hl.config({ [name] = setting })
    end
end

function M.generated(path, optional)
    M.lines(path, function(line)
        local key, value = line:match("^%s*([%w_]+)%s*=%s*(.-)%s*$")
        assert(key, "Invalid generated data: " .. path)
        M.keyword(key, value)
    end, optional)
end

local directions = { l = "left", r = "right", u = "up", d = "down" }
local function action(value)
    if value == "on" or value == "1" then return "set" end
    if value == "off" or value == "0" then return "unset" end
    return "toggle"
end

-- The native services retain their public CLI. Resolve their old dispatcher
-- names here, using typed Lua API calls, rather than shell-evaluating arguments.
function M.dispatcher(name, argument)
    local arg = argument or ""
    local win = hl.dsp.window
    if name == "exec" then return hl.dsp.exec_cmd(arg)
    elseif name == "exit" then return hl.dsp.exit()
    elseif name == "killactive" then return win.close()
    elseif name == "closewindow" then return win.close({window = arg})
    elseif name == "forcekillactive" then return win.kill()
    elseif name == "workspace" then return hl.dsp.focus({workspace = arg})
    elseif name == "focusmonitor" then return hl.dsp.focus({monitor = arg})
    elseif name == "focuswindow" then return hl.dsp.focus({window = arg})
    elseif name == "movefocus" then return hl.dsp.focus({direction = directions[arg] or arg})
    elseif name == "movetoworkspace" or name == "movetoworkspacesilent" then
        local workspace, window = arg:match("^([^,]+),(.+)$")
        return win.move({workspace = workspace or arg, window = window,
            follow = name == "movetoworkspace"})
    elseif name == "togglefloating" then return win.float({action = "toggle", window = arg ~= "" and arg or nil})
    elseif name == "setfloating" then return win.float({action = "set", window = arg ~= "" and arg or nil})
    elseif name == "settiled" then return win.float({action = "unset", window = arg ~= "" and arg or nil})
    elseif name == "centerwindow" then return win.center()
    elseif name == "pin" then return win.pin({action = action(arg)})
    elseif name == "alterzorder" then return win.alter_zorder({mode = arg})
    elseif name == "layoutmsg" then return hl.dsp.layout(arg)
    elseif name == "fullscreen" then return win.fullscreen({mode = arg == "1" and "maximized" or "fullscreen"})
    elseif name == "movewindow" then return win.move({direction = directions[arg] or arg})
    elseif name == "resizeactive" or name == "moveactive" or name == "resizewindowpixel" or name == "movewindowpixel" then
        local geometry, window = arg:match("^([^,]+),(.+)$")
        geometry = geometry or arg
        local absolute, x, y = geometry:match("^(exact)%s+(%S+)%s+(%S+)$")
        if not absolute then x, y = geometry:match("^(%S+)%s+(%S+)$") end
        assert(tonumber(x) and tonumber(y), "Invalid window geometry: " .. arg)
        local spec = {x = tonumber(x), y = tonumber(y), relative = not absolute, window = window}
        return (name == "resizeactive" or name == "resizewindowpixel") and win.resize(spec) or win.move(spec)
    elseif name == "dpms" then
        local setting, monitor = arg:match("^(%S+)%s*(.-)$")
        return hl.dsp.dpms({action = action(setting), monitor = monitor ~= "" and monitor or nil})
    elseif name == "movewindow-drag" then return win.drag()
    elseif name == "resizewindow" then return win.resize()
    else error("Unsupported Anto dispatcher: " .. name) end
end

function M.dispatch(name, argument)
    local result = hl.dispatch(M.dispatcher(name, argument))
    if type(result) == "table" then assert(result.ok ~= false, result.error or result.message) end
    return result
end

-- Used by the hyprctl compatibility launcher for existing C and shell callers.
anto_hypr = M
return M
