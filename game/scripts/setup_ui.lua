-- What the screens that record poses (body_setup.lua) and words (voice_setup.lua) have in common.

local WHITE, DIM, GOLD = "#ffffff", "#a9a3ad", "#ffd27a"

-- Returns true when clicked.
local function button(id, text, x, y, w, strong)
  local clicked, over = ui.button{ id = id, x = x, y = y, w = w, h = 54, alpha = 0 }
  ui.panel{ id = id .. "_box", x = x, y = y, w = w, h = 54, radius = 14, fill = strong and GOLD or "#2b2730",
            border = strong and GOLD or DIM, border_width = 1.5, block = false, alpha = over and 1 or 0.85 }
  ui.text{ text = text, x = x, y = y, w = w, h = 54, align = "center", valign = "middle", size = 26, font = "round_bold",
           color = strong and "#1a1518" or WHITE, shadow = false }
  return clicked
end

local function line(text, y, size, color, font)
  local w = ui.size()
  ui.text{ text = text, x = 0, y = y, w = w, h = size * 1.4, align = "center", valign = "middle", size = size,
           font = font or "round", color = color, shadow = false }
end

-- The black screen; returns its size and where the row of buttons goes.
local function screen()
  local w, h = ui.size()
  ui.panel{ id = "setup_black", x = 0, y = 0, w = w, h = h, fill = "#000000", border_width = 0, radius = 0 }
  return w, h, h - 78
end

return { button = button, line = line, screen = screen, WHITE = WHITE, DIM = DIM, GOLD = GOLD }
