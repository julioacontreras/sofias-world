-- The word puzzle that opens the gate (gate.lua): four letter boxes and four holes in the path. The girl
-- pushes a box by walking into it (one in a hole stays there), and with W (or gamepad west) lifts the one in front of her over her
-- head and puts it down again; she can jump over the others with it. W at the lever lowers the floors of
-- the holes with the boxes on them. If they spell the word the gate opens; else the floors come up again.
--
-- Boxes and holes are placed by the lane (path.lua): s is the distance along it. A box is two entities,
-- the model puzzle_box_<i> and its collider puzzle_box_<i>_body; a hole's floor puzzle_plate_<i> too.
-- tools/make_puzzle.py makes the models and writes the entities into the scene.
-- Properties: word, letters (of the boxes, in order), slots (s of the holes), lever (s), first and last
-- (how far boxes go), ground (height), gate (entity id), push_speed (m/s), view (the camera, path.lua).
--
-- Other scripts read self.action, what W does now ("lift", "drop", "lever" or nil), and call self.use().

local path = require("path")
local sound = require("sound")

local WIDTH, HEIGHT = 0.56, 0.55    -- of a box
local GIRL = 0.15                   -- her radius
local APART = WIDTH + 0.01          -- closest two boxes get
local EDGE = 0.66                   -- from the outer holes to the closest a box rests beside them
local UP, DOWN = -0.04, -HEIGHT     -- heights of the holes' floors
local RIM = 0.014                   -- the painted rim of the holes, above the path
local OVERHEAD = 0.93               -- a carried box, above her feet
local TILT = 35                     -- of the lever, degrees

local function approach(v, target, step)
  return v + math.clamp(target - v, -step, step)
end

local function ease(t)
  t = math.clamp(t, 0, 1)
  return t * t * (3 - 2 * t)
end

local function place(self, box)
  local x, z = self.lane.point(box.s)
  box.model:set_position(vec3(x, self.ground + box.y, z))
  box.body:set_position(vec3(x, self.ground + box.y + HEIGHT / 2, z))
end

local function set_plates(self, y)
  self.plate_y = y
  for i, plate in ipairs(self.plates) do
    local x, z = self.lane.point(self.slots[i])
    plate.model:set_position(vec3(x, self.ground + y, z))
    -- Up, its collider is level with the rim, so she walks over the holes without catching an edge.
    plate.body:set_position(vec3(x, self.ground + (y == UP and RIM or y) - 0.05, z))
  end
end

function on_start(self)
  self.lane = path.get(self.path)
  self.lane.add_focus(self.view)
  self.boxes, self.plates = {}, {}
  for i, letter in ipairs(self.letters) do
    local model = scene.find("puzzle_box_" .. i)
    self.boxes[i] = { letter = letter, model = model, body = scene.find("puzzle_box_" .. i .. "_body"),
                      s = (self.lane.locate(model:position())), y = 0 }
  end
  for i in ipairs(self.slots) do
    self.plates[i] = { model = scene.find("puzzle_plate_" .. i), body = scene.find("puzzle_plate_" .. i .. "_body") }
  end
  self.handle = scene.find("puzzle_lever_handle")
  self.handle_yaw = self.handle:rotation().y
  self.girl_model = scene.find("girl_model")
  self.carried = nil         -- the box over her head
  self.flying = nil          -- the box on its way down from there
  self.pull = nil            -- seconds since the lever was pulled
  self.solved = false
  self.action = nil
  self.use = function() self.asked = true end
  set_plates(self, UP)
end

-- No other box on the ground closer than `apart` to s.
local function free(self, box, s, apart)
  for _, other in ipairs(self.boxes) do
    if other ~= box and other ~= self.carried and math.abs(other.s - s) < apart then return false end
  end
  return true
end

-- The hole under s, if a box there sits in it.
local function slot_at(self, s)
  for i, slot in ipairs(self.slots) do
    if math.abs(slot - s) < 0.03 then return i end
  end
end

-- Between the outer holes a box only rests in a hole.
local function over_holes(self, s)
  return s > self.slots[1] - EDGE + 0.01 and s < self.slots[#self.slots] + EDGE - 0.01
end

-- Where the carried box goes: a free hole in front of her, else the ground there.
local function drop_spot(self, girl)
  local near = WIDTH / 2 + GIRL + 0.01
  local best, distance
  for _, slot in ipairs(self.slots) do
    local d = (slot - girl.s) * girl.facing
    if d >= near and d < 0.95 and (not best or d < distance) and free(self, self.carried, slot, APART) then
      best, distance = slot, d
    end
  end
  if best then return best end
  for d = near + 0.05, 0.95, 0.05 do
    local s = girl.s + d * girl.facing
    if s >= self.first and s <= self.last and not over_holes(self, s) and free(self, self.carried, s, APART) then
      return s
    end
  end
end

-- The box right in front of her, on her level or, when she stands on another one, below.
local function box_in_front(self, girl, feet)
  local best, distance
  for _, box in ipairs(self.boxes) do
    local d = (box.s - girl.s) * girl.facing
    local above = feet - self.ground - box.y
    if d > 0.25 and d < 0.8 and above > -0.2 and above < HEIGHT + 0.15 and (not best or d < distance) then
      best, distance = box, d
    end
  end
  return best, distance
end

-- What W would do now, and with which box or place.
local function find_action(self, girl, feet)
  if self.solved or self.pull or self.flying or girl.mount or not girl.grounded
      or girl.s < self.first - 1 or girl.s > self.last + 1 then return nil end
  if self.carried then
    local s = drop_spot(self, girl)
    return s and "drop", s
  end
  local box, distance = box_in_front(self, girl, feet)
  local to_lever = math.abs(self.lever - girl.s)
  if to_lever < 0.6 and (not box or to_lever < distance) then return "lever" end
  return box and "lift", box
end

local function lift(self, box)
  self.carried = box
  self.lift_time = 0
  self.lift_from = box.model:position()
  box.body:set_position(vec3(0, -100, 0))
  sound.play("box_lift", self.lift_from)
  log.info("puzzle: lifts", box.letter, "from", string.format("%.2f", box.s))
end

local function drop(self, s)
  local box = self.carried
  self.carried = nil
  box.s = s
  box.y = slot_at(self, s) and self.plate_y or 0
  self.flying = { box = box, from = box.model:position(), t = 0 }
  log.info("puzzle: puts", box.letter, "down at", string.format("%.2f", s), "hole", slot_at(self, s) or "none")
end

local function spelled(self)
  local word = ""
  for _, slot in ipairs(self.slots) do
    local letter = "-"
    for _, box in ipairs(self.boxes) do
      if box ~= self.carried and math.abs(box.s - slot) < 0.03 then letter = box.letter end
    end
    word = word .. letter
  end
  return word
end

local function start_pull(self, girl)
  self.pull = 0
  self.checked = false
  sound.play("lever", self.handle:position())
  girl.held = true
end

-- The lever goes over, the floors go down; then the word is checked.
local function run_pull(self, dt, girl)
  self.pull = self.pull + dt
  local t = self.pull
  local lever, floor = ease(t / 0.35), ease((t - 0.3) / 0.7)
  if t >= 1.3 and not self.checked then
    self.checked = true
    local word = spelled(self)
    self.solved = word == self.word
    log.info("puzzle:", word, self.solved and "is right" or "is wrong")
    sound.play(self.solved and "right" or "wrong")
    if self.solved then
      local gate = scene.find(self.gate):script()
      girl.feel("happy", 3)
      scene.find("camera"):script().show(gate.s - 1, 2.6)
      timer.after(0.8, gate.open)
      timer.after(2.4, function() girl.held = false end)
    else
      girl.feel("surprised", 1.0)
    end
  end
  if self.checked and not self.solved then
    floor = 1 - ease((t - 1.6) / 0.7)
    lever = 1 - ease((t - 1.6) / 0.5)
  end
  self.handle:set_rotation(vec3(0, self.handle_yaw, TILT - 2 * TILT * lever))
  set_plates(self, UP + (DOWN - UP) * floor)
  for _, box in ipairs(self.boxes) do
    if box ~= self.carried and slot_at(self, box.s) then
      box.y = self.plate_y
      place(self, box)
    end
  end
  if self.solved and t > 1.4 then
    self.pull = nil
  elseif self.checked and t > 2.4 then
    self.pull = nil
    girl.held = false
  end
end

-- Walking into a box moves it, unless another one is behind it. Returns the box.
local function push(self, dt, girl, feet)
  girl.slowed = nil
  if self.carried or girl.mount or girl.held or not girl.grounded then return end
  local dir = math.sign(girl.vx)
  if dir == 0 then return end
  for _, box in ipairs(self.boxes) do
    local d = (box.s - girl.s) * dir
    if d > 0.2 and d < WIDTH / 2 + GIRL + 0.07 and not slot_at(self, box.s) and math.abs(feet - self.ground - box.y) < 0.2 then
      local s = box.s + dir * self.push_speed * dt
      if s < self.first or s > self.last or not free(self, box, s, APART) then return end
      girl.slowed = self.push_speed
      local i = slot_at(self, s)
      box.s = i and self.slots[i] or s
      if i then sound.play("box_drop", box.model:position()) end
      return box
    end
  end
end

-- A box left half over a hole slides into the closest free one, or off the holes.
local function settle(self, box, dt, girl)
  if over_holes(self, box.s) and not slot_at(self, box.s) then
    local best
    local function try(s)
      if free(self, box, s, APART) and math.abs(s - girl.s) > WIDTH / 2 + GIRL
          and (not best or math.abs(s - box.s) < math.abs(best - box.s)) then best = s end
    end
    for _, slot in ipairs(self.slots) do try(slot) end
    try(self.slots[1] - EDGE)
    try(self.slots[#self.slots] + EDGE)
    if best then box.s = approach(box.s, best, 0.9 * dt) end
  end
end

local function carry(self, dt, feet)
  local box, model = self.carried, self.girl_model
  self.lift_time = self.lift_time + dt
  local over = feet + vec3.up * OVERHEAD
  local t = ease(self.lift_time / 0.3)
  box.model:set_position(self.lift_from + (over - self.lift_from) * t + vec3.up * (math.sin(t * math.pi) * 0.12))
  local girl = scene.find("girl"):script()
  local a = math.rad(girl.yaw + girl.heading)
  local side = vec3(math.cos(a), 0, -math.sin(a)) * 0.17   -- her right
  model:set_ik_target("arm_right", over + side + vec3.up * 0.02, t)
  model:set_ik_target("arm_left", over - side + vec3.up * 0.02, t)
end

function on_update(self, dt)
  local entity = scene.find("girl")
  local girl = entity:script()
  if not girl or not girl.feel then return end
  local feet = entity:position()

  if girl.autoplay and not self.solved and not self.pull then   -- debug: solved by itself
    local used = {}
    for i, slot in ipairs(self.slots) do
      for k, box in ipairs(self.boxes) do
        if not used[k] and box.letter == self.word:sub(i, i) then used[k], box.s = true, slot break end
      end
    end
    start_pull(self, girl)
  end

  local asked = self.asked or input.key_pressed("w") or input.gamepad_pressed("west")
  self.asked = false
  local action, with = find_action(self, girl, feet.y)
  self.action = action
  if asked and action == "lift" then lift(self, with)
  elseif asked and action == "drop" then drop(self, with)
  elseif asked and action == "lever" then start_pull(self, girl) end

  if self.carried then
    carry(self, dt, feet)
  else
    self.girl_model:clear_ik_target("arm_right")
    self.girl_model:clear_ik_target("arm_left")
  end

  if self.flying then
    local f = self.flying
    f.t = f.t + dt / 0.28
    local x, z = self.lane.point(f.box.s)
    local to = vec3(x, self.ground + f.box.y, z)
    local t = math.min(f.t, 1)
    -- forward first, then down
    f.box.model:set_position(vec3(math.lerp(f.from.x, to.x, ease(t * 1.5)), math.lerp(f.from.y, to.y, t * t),
                                  math.lerp(f.from.z, to.z, ease(t * 1.5))))
    if f.t >= 1 then
      self.flying = nil
      sound.play("box_drop", to)
      place(self, f.box)
    end
  end

  if self.pull then return run_pull(self, dt, girl) end
  if self.solved then
    girl.slowed = nil
    return
  end
  local pushed = push(self, dt, girl, feet.y)
  for _, box in ipairs(self.boxes) do
    if box ~= self.carried and not (self.flying and self.flying.box == box) then
      local s, y = box.s, box.y
      if box ~= pushed then settle(self, box, dt, girl) end
      box.y = approach(box.y, slot_at(self, box.s) and self.plate_y or 0, 0.6 * dt)
      if box == pushed or box.s ~= s or box.y ~= y then place(self, box) end
    end
  end
end
