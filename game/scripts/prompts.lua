-- The game's on-screen prompts, all in one style: a handwritten line over round white keys, on a
-- slightly darkened picture. One prompt is shown at a time; prompts fade in and out.
--
--   local prompts = require("prompts").new()
--   local clicked = prompts:update(dt, prompt)   every frame; prompt = what should be shown now, or
--                                                nil; returns the id of the key clicked with the mouse
--
-- A prompt is a table that stays the same while it is shown: text, keys = { { id, icon | letter,
-- caption }, ... }, wait (seconds before it appears), full = true darkens the whole picture instead
-- of only the top, low = true puts it at the bottom and darkens nothing, width of the line, together = true puts a plus between the keys: press them at once.

local FADE_IN, FADE_OUT = 0.8, 0.6              -- seconds
local WHITE, GLYPH = "#ffffff", "#a8685f"
local SHADE = "#3a1f24"
local KEY, STEP = 62, 112                       -- diameter, distance between centres
local TEXT_Y, LINE_Y, KEYS_Y = 118, 170, 188    -- from the top, above the girl's head

local Prompts = {}
Prompts.__index = Prompts

-- One round key; returns true when clicked.
local function draw_key(key, x, y, alpha, active)
  local clicked, hovered = false, false
  if active then
    -- Only takes the mouse: the white circle covers it.
    clicked, hovered = ui.button{ id = key.id, anchor = "top", x = x, y = y, w = KEY, h = KEY,
                                  circle = true, alpha = 0 }
  end
  local grow = hovered and 4 or 0
  ui.circle{ anchor = "top", x = x, y = y - grow / 2, size = KEY + grow, fill = WHITE, alpha = alpha }
  if key.icon then
    ui.image{ src = "ui/" .. key.icon .. ".png", anchor = "top", x = x, y = y + KEY * 0.22,
              size = KEY * 0.56, tint = GLYPH, alpha = alpha }
  else
    ui.text{ text = key.letter, anchor = "top", x = x, y = y, h = KEY, w = KEY, align = "center",
             valign = "middle", size = 36, font = "hand", color = GLYPH, shadow = false, alpha = alpha }
  end
  if key.caption then
    ui.text{ text = key.caption, anchor = "top", x = x, y = y + KEY + 8, size = 26, font = "hand",
             color = WHITE, shadow = false, alpha = alpha }
  end
  return clicked
end

-- Between two keys that are pressed at the same time.
local function draw_plus(x, y, alpha)
  for _, size in ipairs({ { 24, 4 }, { 4, 24 } }) do
    ui.panel{ id = "plus_" .. size[1] .. "_" .. x, anchor = "top", x = x, y = y + (KEY - size[2]) / 2, w = size[1], h = size[2],
              fill = WHITE, border_width = 0, radius = 2, block = false, alpha = alpha }
  end
end

function Prompts:update(dt, prompt)
  if not self.current then
    if not prompt then return end
    self.current, self.shown, self.time = prompt, 0, 0
  end
  local p = self.current
  local active = p == prompt
  self.time = self.time + dt
  if not active then
    self.shown = self.shown - dt / FADE_OUT
    if self.shown <= 0 then
      self.current = nil
      return
    end
  elseif self.time > (p.wait or 0) then
    self.shown = math.min(1, self.shown + dt / FADE_IN)
  end
  if self.shown <= 0 then return end
  local a = self.shown * self.shown * (3 - 2 * self.shown)

  local w, h = ui.size()
  local down = p.low and h - KEYS_Y - KEY - 56 or 0
  if p.full then
    ui.panel{ id = "shade", x = 0, y = 0, w = w, h = h, fill = SHADE, border_width = 0, radius = 0,
              block = false, alpha = a * 0.38 }
  elseif not p.low then
    ui.image{ src = "ui/shade.png", x = 0, y = 0, w = w, h = h * 0.75, tint = SHADE, alpha = a * 0.6 }
  end
  ui.text{ text = p.text, anchor = "top", y = TEXT_Y + down, size = 40, font = "hand", color = WHITE,
           shadow = false, alpha = a }
  ui.panel{ id = "line", anchor = "top", y = LINE_Y + down, w = p.width or 300, h = 3, fill = WHITE,
            border_width = 0, radius = 1.5, block = false, alpha = a }
  local clicked
  for i, key in ipairs(p.keys) do
    local x = (i - (#p.keys + 1) / 2) * STEP
    if draw_key(key, x, KEYS_Y + down, a, active) then clicked = key.id end
    if p.together and i < #p.keys then draw_plus(x + STEP / 2, KEYS_Y + down, a) end
  end
  return clicked
end

return { new = function() return setmetatable({ shown = 0, time = 0 }, Prompts) end }
