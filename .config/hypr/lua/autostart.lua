-- Start only on session startup; ordinary reloads never restart apps.
local commands = {
    "gnome-keyring-daemon --start --components=secrets",
    "systemctl --user reset-failed anto-bar.service",
    "systemctl --user restart anto-bar.service",
    "/usr/lib/polkit-gnome/polkit-gnome-authentication-agent-1",
    "systemctl --user restart anto426-calendar-sync.service",
    "awww-daemon",
    "~/.config/anto426/wallpaper_apply.sh --restore",
    "~/.config/anto426/wallpaper_daemon.sh",
    "~/.config/anto426/workspace_output_watch_start.sh",
    "~/.local/bin/anto-menu virtual-output restore",
    "systemctl --user restart anto426-bluetooth-audio.service",
    "nm-applet --indicator",
    "kdeconnect-indicator &",
    "fcitx5 -d",
    "systemctl --user restart anto426-clipboard-text.service",
    "systemctl --user restart anto426-clipboard-image.service",
    "~/.config/anto426/gtkthemes.sh",
    "~/.config/anto426/widgets.sh autostart",
}
local runtime = require("lua.runtime")
function runtime.start_services()
    for _, command in ipairs(commands) do hl.exec_cmd(command) end
end
hl.on("hyprland.start", function()
    -- Wait for the environment import before user units start using hyprctl.
    hl.exec_cmd("dbus-update-activation-environment --systemd PATH WAYLAND_DISPLAY XDG_CURRENT_DESKTOP XDG_SESSION_TYPE HYPRLAND_INSTANCE_SIGNATURE && /usr/bin/hyprctl eval 'anto_hypr.start_services()'")
end)
return commands
