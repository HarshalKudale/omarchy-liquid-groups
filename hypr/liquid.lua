-- Keys, colors and actions of Liquid Groups. bin/liquid-groups runs this in the
-- running Hyprland, again after each config reload. It is in no config file.

local liquid = hl.plugin and hl.plugin.liquid
if not (liquid and o) then
  return
end

-- The theme's accent, and the colors Omarchy gives titlebars.
local function theme()
  local colors = {}
  local file = io.open(os.getenv("HOME") .. "/.local/state/omarchy/current/theme/colors.toml", "r")
  if file then
    for line in file:lines() do
      local key, value = line:match('^%s*([%w_]+)%s*=%s*"#(%x%x%x%x%x%x)"')
      if key then
        colors[key] = value
      end
    end
    file:close()
  end
  local background = colors.background or "1a1b26"
  local bar = colors.lighter_background
  if not bar or bar == background then
    bar = colors.selection or background
  end
  return colors.accent or "ffffff", bar, colors.foreground or "c0caf5"
end

local accent, bar, text = theme()
hl.config({
  plugin = {
    liquid = {
      single = LIQUID_FRAMES ~= false,
      tint = "rgb(" .. accent .. ")",
      bar_color = "rgba(" .. bar .. "d9)",
      bar_text = "rgb(" .. text .. ")",
    },
  },
})

if o.liquid then
  return -- The rest is in place until the next reload.
end

-- A group has one titlebar, so the windows in it have none.
if hl.plugin.hyprbars then
  hl.window_rule({ match = { tag = "liquid-pane" }, ["hyprbars:no_bar"] = true })
end

o.liquid = {}

local FROM = "omarchy-minimized-from-"

local function number(workspace)
  local id = workspace and tonumber(workspace.id)
  return id and id >= 1 and math.floor(id) or nil
end

local function group(id)
  local address = liquid.member(id)
  return address and hl.get_window("address:" .. address), address and "address:" .. address
end

-- Puts a group away: the one with this id, or the one in front. A window of its
-- own goes to Omarchy's dock.
function o.liquid.minimize(id)
  local window
  if id then
    window = group(id)
  elseif liquid.grouped() then
    window = hl.get_active_window()
  end
  local from = window and number(window.workspace)
  if not from then
    if not id then
      hl.dispatch(hl.dsp.exec_cmd("omarchy-hyprland-window-minimize"))
    end
    return
  end
  local front = number(hl.get_active_workspace())
  local target = "address:" .. window.address
  local tags = window.tags
  for _, tag in ipairs(type(tags) == "table" and tags or { tags }) do
    if tostring(tag):sub(1, #FROM) == FROM then
      hl.dispatch(hl.dsp.window.tag({ tag = "-" .. tag, window = target }))
    end
  end
  hl.dispatch(hl.dsp.window.tag({ tag = "+" .. FROM .. from, window = target }))
  hl.dispatch(hl.dsp.window.move({ workspace = "special:minimized", follow = false, window = target }))

  -- With its last window gone a workspace loses the focus. Take it back, and
  -- leave the pointer where it is.
  if front == from then
    local still = hl.get_config("cursor.no_warps")
    hl.config({ cursor = { no_warps = true } })
    pcall(hl.dispatch, hl.dsp.focus({ workspace = tostring(from) }))
    hl.config({ cursor = { no_warps = still } })
  end
end

-- Brings a minimized group back to the workspace in front: the one with this
-- id, or the last one put away.
function o.liquid.restore(id)
  local to = number(hl.get_active_workspace())
  if not to then
    return
  end
  for _, away in ipairs(liquid.minimized()) do
    if id == nil or away.id == id then
      local target = "address:" .. away.address
      hl.dispatch(hl.dsp.window.move({ workspace = tostring(to), follow = false, window = target }))
      hl.dispatch(hl.dsp.focus({ window = target }))
      return
    end
  end
end

-- Goes to a group, bringing it back first if it is away.
function o.liquid.show(id)
  for _, away in ipairs(liquid.minimized()) do
    if away.id == id then
      return o.liquid.restore(id)
    end
  end
  local window, target = group(id)
  if window then
    hl.dispatch(hl.dsp.focus({ window = target }))
  end
end

function o.liquid.ungroup(id)
  liquid.ungroup(id)
end

function o.liquid.close(id)
  liquid.close(id)
end

-- For a floating window the first, for a tiled one what Omarchy does.
local function either(action, otherwise)
  return function()
    if liquid.can() then
      action()
    else
      hl.dispatch(otherwise)
    end
  end
end

local taken = LIQUID_TAKEN or {}
local function bind(id, keys, description, action, options)
  if not taken[id] then
    o.rebind(keys, description, action, options)
  end
end

for key, direction in pairs({ LEFT = "l", RIGHT = "r", UP = "u", DOWN = "d" }) do
  bind("72 " .. key, "SUPER + ALT + " .. key, "Merge window " .. key:lower() .. " / into group",
    either(function() liquid.merge(direction) end, hl.dsp.window.move({ into_group = direction })))
end
bind("72 G", "SUPER + ALT + G", "Move active window out of group", either(function() liquid.eject() end, hl.dsp.window.move({ out_of_group = true })))
bind("64 J", "SUPER + J", "Toggle window split", either(function() liquid.toggle_split() end, hl.dsp.layout("togglesplit")))
bind("72 W", "SUPER + ALT + W", "Close one window of a group", function() liquid.close_pane() end)
bind("64 M", "SUPER + M", "Minimize window or group", function() o.liquid.minimize() end)
bind("72 M", "SUPER + ALT + M", "Restore last minimized group", function() o.liquid.restore() end)

-- Drags that join windows and pull them out of a group, by any part of them.
bind("65 mouse:272", "SUPER + SHIFT + mouse:272", "Drag window into or out of a group", hl.dsp.window.drag(), { mouse = true })
