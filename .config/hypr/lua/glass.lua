-- The plugin is built and ABI-checked by scripts/glass.py before loading.
local hg = hl.plugin.hyprglass
-- --verify-config parses Lua without initializing plugins or a renderer.
if not hg then return end
hg.config({
    enabled = true, skip_opaque_windows = true, manage_window_blur = true,
    default_preset = "anto-desktop", default_theme = "dark", self_sample = 0,
    windows = { background_cache = true, live_resample = true, live_resample_fps = 0 },
    layers = { enabled = true, preset = "anto-desktop", mask_mode = "auto",
        manage_blur = true, live_resample = true, live_resample_fps = 0,
        force_live_resample = false },
})
hg.preset("anto-desktop", {
    inherits = "clear", blur_strength = 2.0, blur_iterations = 4,
    refraction_strength = 0.35, chromatic_aberration = 0.06,
    fresnel_strength = 0.22, specular_strength = 0.20,
    lens_distortion = 0.06, edge_thickness = 0.025, glass_opacity = 0.96,
    dark = { brightness = 0.85, contrast = 1.0, adaptive_dim = 0.45, tint_color = 0x080c1232 },
})
hg.preset("anto-compact", {
    inherits = "anto-desktop", refraction_strength = 0.3, lens_distortion = 0.04,
    edge_thickness = 0.08, chromatic_aberration = 0.04,
})
for _, namespace in ipairs({"anto426-menu", "anto426-wallpaper", "anto426-osd", "anto426-widget"}) do
    hg.layer(namespace, {mask_mode = "region", preset = namespace == "anto426-osd" and "anto-compact" or "anto-desktop"})
end
hg.layer("anto426-island", {mask_mode = "region", preset = "anto-compact"})
for _, namespace in ipairs({"anto426-bar-left", "anto426-bar-right"}) do
    hg.layer(namespace, {mask_mode = "contour", mask_threshold = 0.08, mask_feather = 0.36, preset = "anto-compact"})
end
-- The upstream contour mask follows individual capsules and notification cards.
hg.layer("waybar", {preset = "anto-compact", mask_mode = "contour", mask_threshold = 0.1})
hg.layer("swaync-notification-window", {preset = "anto-compact", mask_mode = "contour", mask_threshold = 0.1})
hg.layer("swaync-control-center", {mask_mode = "contour", mask_threshold = 0.1})
hg.layer("logout_dialog")
-- These surfaces own their entrance/exit and resize motion in GTK. Applying
-- a second compositor animation delays input and doubles the visible easing.
hl.layer_rule({match = {namespace = "^anto426-(menu|island)$"}, no_anim = true})
hl.layer_rule({match = {namespace = "^anto426-wallpaper$"}, animation = "fade"})
hl.layer_rule({match = {namespace = "^anto426-wallpaper-preview$"}, animation = "fade"})
hl.layer_rule({match = {namespace = "^anto426-widget$"}, animation = "fade"})

local classes = require("lua.classes")
for _, matcher in ipairs({"^anto426[.]widget[.]", "^(ghostty|com[.]mitchellh[.]ghostty)$",
    classes.browsers, classes.editors, classes.toolkits, classes.office}) do
    hl.window_rule({match = {class = matcher}, tag = "+hyprglass_enabled"})
    hl.window_rule({match = {class = matcher}, tag = "+hyprglass_preset_anto-desktop"})
end
