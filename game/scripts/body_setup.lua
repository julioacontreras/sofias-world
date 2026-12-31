-- Records the player's own poses for playing with the camera: a black screen with the action's name, and under it
-- the player as a dotted figure. A pose held still for HOLD seconds is taken and the next action comes; at the end
-- the player saves them or tries again. An action that is skipped keeps the engine's gesture (lean, jump, hands).
-- It keeps joints, never the camera's picture.
--
--   local setup = require("body_setup").new()
--   setup:update(dt)     every frame; true when it is over (saved or not)
--   require("body_setup").restore()     hands the saved poses to the engine and returns them, by action
--
-- Only the mouse and the keyboard work here: gestures would press the buttons by themselves.

local body_hud = require("body_hud")
local setup_ui = require("setup_ui")

local FILE = "body_actions"
local HOLD = 3                                  -- seconds
local STILL = 0.7                               -- input.body_difference: more than this is moving
local GOT = 0.9                                 -- seconds that a taken pose is shown
local ACTIONS = {
  { id = "walk_left", name = "WALK LEFT" }, { id = "walk_right", name = "WALK RIGHT" },
  { id = "run_left", name = "RUN LEFT" }, { id = "run_right", name = "RUN RIGHT" },
  { id = "jump", name = "JUMP", note = "Hold a pose for it, or skip it and really jump" },
  { id = "use", name = "USE" }, { id = "again", name = "PLAY AGAIN" },
}
local button, line, WHITE, DIM, GOLD = setup_ui.button, setup_ui.line, setup_ui.WHITE, setup_ui.DIM, setup_ui.GOLD

local function restore()
  local data = storage.load(FILE)
  local actions = type(data) == "table" and data.version == 1 and data.actions or {}
  local ok, message = pcall(input.set_body_actions, actions)
  if ok then return actions end
  log.warn("The saved camera actions are not usable: " .. tostring(message))
  input.set_body_actions(nil)
  return {}
end

local Setup = {}
Setup.__index = Setup

local function start_again(self)
  self.step, self.taken = 1, {}
  self.first, self.held, self.got = nil, 0, nil
end

local function new()
  local self = setmetatable({ figure = body_hud.figure() }, Setup)
  start_again(self)
  input.set_body_actions(nil)
  self.on = input.set_body_control(true)
  return self
end

local function close()
  input.set_body_control(false)
  restore()
  return true
end

local function next_step(self)
  self.step = self.step + 1
  self.first, self.held, self.got = nil, 0, nil
end

-- The pose that these points repeat: standing, or an action that is already recorded.
local function same_as(self, body)
  if input.body_difference(body.points, body.standing) < 1 then return "standing" end
  for _, action in ipairs(ACTIONS) do
    local pose = self.taken[action.id]
    if pose and input.body_difference(body.points, pose) < 1 then return action.name end
  end
end

-- The mean of the points since the pose began.
local function add(self, points)
  self.count = self.count + 1
  for name, p in pairs(points) do
    local s = self.sum[name]
    if not s then
      s = { x = 0, y = 0, n = 0 }
      self.sum[name] = s
    end
    s.x, s.y, s.n = s.x + p.x, s.y + p.y, s.n + 1
  end
end

local function mean(self)
  local pose = {}
  for name, s in pairs(self.sum) do
    if s.n > self.count / 2 then pose[name] = { x = s.x / s.n, y = s.y / s.n } end
  end
  return pose
end

-- Follows the player's pose; returns what to say.
local function record(self, dt, body)
  if self.got then
    self.got = self.got - dt
    if self.got <= 0 then next_step(self) end
    return "Got it!"
  end
  local p = body.points
  if body.state ~= "ready" or not body.standing then
    self.first, self.held = nil, 0
    return body_hud.says[body.state] or ""
  end
  if not (p.neck and p.left_hip and p.right_hip) then return "" end
  local same = same_as(self, body)
  if same then
    self.first, self.held = nil, 0
    if same == "standing" then return "Take your pose" end
    return "Too close to " .. same .. ": take another pose"
  end
  if not self.first or input.body_difference(self.first, p) > STILL then
    self.first, self.held = p, 0
    self.sum, self.count = {}, 0
  end
  add(self, p)
  self.held = self.held + dt
  if self.held >= HOLD then
    self.taken[ACTIONS[self.step].id] = mean(self)
    self.got = GOT
  end
  return "Hold it"
end

-- The seconds that are left, in a ring of dots.
local function draw_ring(x, y, held)
  local n, r = 40, 58
  for i = 0, n - 1 do
    local a = i / n * math.pi * 2 - math.pi / 2
    ui.circle{ x = x + math.cos(a) * r - 4, y = y + math.sin(a) * r - 4, size = 8, fill = i / n < held / HOLD and GOLD or "#3a3540" }
  end
  ui.text{ text = tostring(math.max(0, math.ceil(HOLD - held))), x = x - 50, y = y - 40, w = 100, h = 80, align = "center",
           valign = "middle", size = 56, font = "round_bold", color = WHITE, shadow = false }
end

function Setup:update(dt)
  local w, h, bottom = setup_ui.screen()
  local body = input.body()
  if not self.on or not body or body.state == "denied" or body.state == "failed" then
    line(body and body_hud.says[body.state] or "There is no camera", h / 2 - 40, 40, WHITE, "round_bold")
    if button("setup_back", "Back", w / 2 - 80, bottom, 160) or input.key_pressed("backspace") then return close() end
    return false
  end

  local action = ACTIONS[self.step]
  local top, tall = 178, bottom - 178 - 20
  local wide = tall * (body.aspect or 4 / 3)
  if not action then
    line("ALL DONE", 40, 58, WHITE, "round_bold")
    line(self.failed or "Save your actions, or try again?", 122, 28, self.failed and GOLD or DIM)
    self.figure:draw(dt, body, (w - wide) / 2, top, wide, tall, 8, WHITE)
    if button("setup_again", "Try again", w / 2 - 210, bottom, 200) then
      start_again(self)
    elseif button("setup_save", "Save", w / 2 + 10, bottom, 200, true) or input.key_pressed("enter") then
      local ok, message = storage.save(FILE, { version = 1, actions = self.taken })
      if ok then return close() end
      log.warn("The camera actions are not saved: " .. tostring(message))
      self.failed = "They could not be saved"
    end
  else
    local says = record(self, dt, body)
    line(action.name, 40, 58, WHITE, "round_bold")
    line(says, 122, 28, self.got and GOLD or WHITE)
    line(self.step .. " / " .. #ACTIONS, 14, 22, DIM)
    self.figure:draw(dt, body, (w - wide) / 2, top, wide, tall, 8, (self.got or self.held > 0) and GOLD or WHITE)
    draw_ring(w / 2 + wide / 2 + 90, top + tall / 2, self.got and HOLD or self.held)
    if action.note then line(action.note, bottom - 40, 24, GOLD) end
    if button("setup_skip", "Skip", w / 2 - 80, bottom, 160, action.id == "jump") and not self.got then next_step(self) end
  end
  if button("setup_back", "Back", 28, bottom, 130) or input.key_pressed("backspace") then return close() end
  return false
end

return { new = new, restore = restore }
