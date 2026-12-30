-- A nested Hyprland with Omarchy's floating mode, theme and titlebars, but none
-- of its autostart, so it leaves the real session alone.

local ROOT = os.getenv("LIQUID_ROOT")

dofile((os.getenv("OMARCHY_PATH") or "/usr/share/omarchy") .. "/default/hypr/bootstrap.lua")
require("default.hypr.helpers")
local optional = require("default.hypr.require_optional")
-- The real module writes state for the real monitors, so its keys go nowhere.
o.workspaces = setmetatable({}, { __index = function() return function() return hl.dsp.no_op() end end })
require("default.hypr.bindings.tiling")
require("default.hypr.looknfeel")
require("default.hypr.input")
require("default.hypr.windows")
optional.module("omarchy.current.theme.hyprland")

hl.monitor({ output = "", mode = "preferred", position = "auto", scale = 1 })
hl.config({ xwayland = { enabled = false }, misc = { disable_hyprland_logo = true } })

local modes = require("default.hypr.workspace-modes")
o.workspace_mode({ default = "floating" })
modes.apply()

if os.getenv("LIQUID_TEST") then
  hl.plugin.load(ROOT .. "/build/testkit.so")
end
if os.getenv("LIQUID_HOME") then
  -- Omarchy's own shell, and a key someone made their own. The plugin comes the
  -- way anyone installs it.
  if not os.getenv("LIQUID_DEMO") then
    o.rebind("SUPER + ALT + M", "Mine", "true")
  end
  hl.on("hyprland.start", function()
    hl.exec_cmd("quickshell -n -p /usr/share/omarchy/shell >" .. os.getenv("HOME") .. "/shell.log 2>&1")
  end)
else
  hl.plugin.load(ROOT .. "/build/liquid.so")
  dofile(ROOT .. "/hypr/liquid.lua")
  hl.on("hyprland.start", function()
    hl.exec_cmd("qs -p " .. os.getenv("LIQUID_SHELL"))
  end)
end
