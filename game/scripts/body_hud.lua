-- Playing with the camera: a small dotted figure of the player in the corner, as in a mirror, that turns
-- golden while a gesture counts, and a line that says what the camera needs. It draws joints, never the
-- camera's picture.
--
--   local hud = require("body_hud").new()
--   hud:update(dt, input.body())     every frame; nil (the camera is off) draws nothing
--
--   local figure = require("body_hud").figure()
--   figure:draw(dt, body, left, top, w, h, dot, color)     only the figure, that big, with dots of that size

local W, H, MARGIN = 240, 180, 28               -- the camera's picture, on screen
local LINE = 40                                 -- the words over it
local BACK, DOT, GOLD = "#3a1f24", "#ffffff", "#ffd27a"
local BONES = {
  { "neck", "left_shoulder" }, { "neck", "right_shoulder" },
  { "left_shoulder", "left_elbow" }, { "left_elbow", "left_wrist" },
  { "right_shoulder", "right_elbow" }, { "right_elbow", "right_wrist" },
  { "left_shoulder", "left_hip" }, { "right_shoulder", "right_hip" }, { "left_hip", "right_hip" },
  { "left_hip", "left_knee" }, { "left_knee", "left_ankle" },
  { "right_hip", "right_knee" }, { "right_knee", "right_ankle" },
}
local SAYS = {
  starting = "Waiting for the camera",
  denied = "The camera is not allowed",
  failed = "There is no camera",
  searching = "Step back: head to hips",
  calibrating = "Stand straight and still",
}

local Figure = {}
Figure.__index = Figure

function Figure:draw(dt, body, left, top, w, h, size, color)
  -- The camera is slower than the screen: ease the joints to where it saw them last.
  local ease = 1 - math.exp(-dt * 25)
  for name in pairs(self.points) do
    if not body.points[name] then self.points[name] = nil end
  end
  for name, p in pairs(body.points) do
    local x, y = left + p.x / body.aspect * w, top + p.y * h
    local q = self.points[name]
    if q then q.x, q.y = q.x + (x - q.x) * ease, q.y + (y - q.y) * ease
    else self.points[name] = { x = x, y = y } end
  end

  local function dot(x, y, d)
    if x < left + d / 2 or x > left + w - d / 2 or y < top + d / 2 or y > top + h - d / 2 then return end
    ui.circle{ x = x - d / 2, y = y - d / 2, size = d, fill = color, alpha = 0.95 }
  end
  for _, bone in ipairs(BONES) do
    local a, b = self.points[bone[1]], self.points[bone[2]]
    if a and b then
      local n = math.max(1, math.floor(math.sqrt((b.x - a.x) ^ 2 + (b.y - a.y) ^ 2) / (size * 1.5)))
      for i = 0, n do dot(a.x + (b.x - a.x) * i / n, a.y + (b.y - a.y) * i / n, size) end
    end
  end
  if self.points.nose then dot(self.points.nose.x, self.points.nose.y, size * 3.5) end
end

local function new_figure() return setmetatable({ points = {} }, Figure) end

local Hud = {}
Hud.__index = Hud

local function gesture(body)
  if body.jump then return "Jump" end
  if body.use then return "Use" end
  if body.again then return "Again" end
  if body.move == 0 then return nil end
  return body.run and "Run" or "Walk"
end

function Hud:update(dt, body)
  if not body then
    self.figure = new_figure()
    return
  end
  local _, h = ui.size()
  local left, top = MARGIN, h - MARGIN - H
  local does = gesture(body)
  ui.panel{ id = "body", x = left, y = top - LINE, w = W, h = H + LINE, fill = BACK, border_width = 0, radius = 16,
            block = false, alpha = 0.6 }

  local color = does and GOLD or DOT
  self.figure:draw(dt, body, left, top, W, H, 4, color)

  local text = SAYS[body.state] or does
  if text then
    ui.text{ text = text, x = left, y = top - LINE + 6, w = W, h = LINE, align = "center", valign = "middle", size = 24,
             font = "hand", color = color, shadow = false }
  end
end

return { new = function() return setmetatable({ figure = new_figure() }, Hud) end, figure = new_figure, says = SAYS }
