-- The girl: a physics character (this entity) with the model on the child "girl_model", moving
-- on a 2.5D lane: along X with Z held at lane_z, or along the curve named by the property "path"
-- (path.lua). goal_x, checkpoints and autoplay_* are distances along the lane (X on the straight one).
-- Left/right arrows (or left stick / d-pad) move, Q (or gamepad left trigger / shoulder) runs, W
-- (or gamepad west) uses what is near: the bear (bear.lua) or the word puzzle (puzzle.lua).
-- Up arrow, Space or gamepad south jumps (release early for a lower hop). Escape quits.
-- Playing with the camera (game.lua) arrives as the gamepad.
-- Jumps have coyote time (still possible shortly after leaving a ledge) and a buffer (a press
-- shortly before landing counts). Falling below kill_y returns her to the last checkpoint.
--
-- Model: the child "girl_model" (models/girl.glb) with the state machine animations/girl.json; this
-- sets its "speed", "grounded", "jump", "curious" and "sleepy" parameters. A jump lasts about 0.8 s.
--
-- Face: the model's morph targets happy, surprised, curious and sleepy. Other scripts call
-- girl:script().feel(mood, seconds). Standing still she looks around curiously after curious_after
-- seconds and dozes off after sleepy_after.
--
-- Riding: the giant bear (bear.lua) calls come(point), ride(bear) and leave(position, velocity). Meanwhile this entity is
-- carried along inside him, hidden, so checkpoints, the camera and the goal keep working.
--
-- Other scripts may set held (true: she stands still) and slowed (her top speed for now, or nil).
--
-- autoplay (debug only, keep false): runs the course by itself, jumping at autoplay_jumps and
-- running between autoplay_run_from and autoplay_run_to.

-- The model's morph targets, in the file's order.
local FACES = { happy = 1, surprised = 2, curious = 3, sleepy = 4 }

local path = require("path")
local sound = require("sound")

local function deadzone(v) return math.abs(v) < 0.2 and 0 or v end

local function approach(v, target, step)
  return v + math.clamp(target - v, -step, step)
end

local function read_input()
  local dir = deadzone(input.gamepad_axis("left_x"))
  if input.key_down("right") or input.gamepad_down("dpad_right") then dir = dir + 1 end
  if input.key_down("left") or input.gamepad_down("dpad_left") then dir = dir - 1 end
  local run = input.key_down("q")
    or input.gamepad_axis("left_trigger") > 0.3 or input.gamepad_down("left_shoulder")
  local press = input.key_pressed("up") or input.key_pressed("space") or input.gamepad_pressed("south")
  return math.clamp(dir, -1, 1), run, press
end

function on_start(self)
  self.model = scene.find("girl_model")
  local p = self.entity:position()
  self.spawn = vec3(p.x, p.y, p.z)
  self.checkpoint = vec3(p.x, p.y, p.z)
  self.lane = path.get(self.path, self.lane_z)
  self.s, self.side = self.lane.locate(p)
  self.checkpoint_s = self.s
  self.heading = self.lane.heading(self.s)
  self.along, self.across = path.frame(self.heading)
  self.vx = 0                -- speed along the lane
  self.facing = 1            -- +1 right, -1 left
  self.yaw = 270 - self.facing_tilt  -- relative to the lane's direction
  self.grounded = true
  self.since_grounded = 0
  self.since_press = 10
  self.air_lock = 0          -- ignore "grounded" just after a jump starts
  self.landing = 0
  self.time = 0
  self.next_jump = 1
  self.state = ""
  self.done = false
  self.still = 0             -- seconds standing still
  self.mood = "neutral"
  self.feeling = "neutral"   -- a mood asked for by feel(), for feeling_left seconds
  self.feeling_left = 0
  self.feel = function(mood, seconds)
    self.feeling = mood
    self.feeling_left = seconds
  end
  self.read_input = read_input
  self.face = {}             -- each expression's weight now
  for name in pairs(FACES) do self.face[name] = 0 end
  self.mount = nil           -- the bear she rides
  self.ride = function(bear)
    self.mount = bear
    self.model:set_visible(false)
  end
  -- Walk to a point by herself; self.called is nil once she is there.
  self.come = function(point) self.called = self.lane.locate(point, self.s) end
  self.leave = function(position, velocity)
    self.mount = nil
    self.model:set_visible(true)
    self.entity:set_position(position)
    self.entity:set_velocity(velocity)
    self.vx, self.still, self.air_lock, self.grounded = 0, 0, 0.1, false
    self.feel("happy", 1.5)
  end
  -- Called by the bouncy pillow.
  self.launch = function(speed)
    self.entity:set_velocity(vec3(0, speed, 0))
    self.air_lock = 0.1
    self.since_grounded = 10
    self.bounced = true
    self.feel("surprised", 0.7)
  end
end

local function autoplay_input(self, x)
  if self.time < 0.8 or x >= self.goal_x then return 0, false, false end
  local run = x >= self.autoplay_run_from and x < self.autoplay_run_to
  local jump_x = self.autoplay_jumps[self.next_jump]
  local press = false
  if jump_x and x >= jump_x and self.grounded then
    press = true
    self.next_jump = self.next_jump + 1
  end
  return 1, run, press
end

-- Checkpoints and the goal, on foot or riding.
local function progress(self, pos)
  for _, c in ipairs(self.checkpoints) do
    if self.grounded and self.s >= c[1] and c[1] > self.checkpoint_s and pos.y >= c[2] - 0.1 then
      local x, z = self.lane.point(c[1])
      self.checkpoint, self.checkpoint_s = vec3(x, c[2] + 0.05, z), c[1]
      log.info("checkpoint at x", c[1])
    end
  end
  if not self.done and self.s >= self.goal_x and self.grounded then
    self.done = true
    log.info("course complete in", string.format("%.2f", self.time), "s")
    scene.send("game", "course_complete", { time = self.time })
  end
end

-- One frame on the bear's shoulder: go where he goes.
local function carried(self)
  local bear = self.mount:script()
  local p = self.mount:position()
  self.vx = bear.vx
  self.s, self.side, self.heading = bear.s, bear.offset, bear.heading
  self.along, self.across = bear.along, bear.across
  self.grounded = bear.grounded
  self.facing = bear.facing
  self.still = 0
  self.entity:set_walk_velocity(vec3.zero)
  self.entity:set_velocity(vec3.zero)
  self.entity:set_position(vec3(p.x, p.y + 0.02, p.z))
  progress(self, p)
end

local function respawn(self)
  log.info("fell at x", self.s, "- back to checkpoint x", self.checkpoint_s)
  sound.play("fall")
  self.s = self.checkpoint_s
  self.entity:set_position(self.checkpoint)
  self.entity:set_velocity(vec3.zero)
  self.vx = 0
  self.air_lock = 0.1
  self.since_press = 10
  self.feel("surprised", 1.0)
  -- autoplay: forget the jumps after the checkpoint so they happen again
  self.next_jump = 1
  while self.autoplay_jumps[self.next_jump] and self.autoplay_jumps[self.next_jump] < self.checkpoint_s do
    self.next_jump = self.next_jump + 1
  end
end

local function animate(self, speed, jumped)
  local model = self.model
  if not model or not model:has_animator() then return end
  local state = model:anim_state()
  if not state then return end
  model:set_anim_param("speed", speed)
  model:set_anim_param("grounded", self.grounded)
  model:set_anim_param("curious", self.mood == "curious" and self.still > 0)
  model:set_anim_param("sleepy", self.mood == "sleepy")
  if jumped then model:anim_trigger("jump") end
  -- Slower than the walk clip's own speed: slow the steps, so the feet do not slide.
  model:set_animation_speed(state == "move" and math.clamp(speed / self.walk_speed, 0.5, 1) or 1)
  if state ~= self.state then
    self.state = state
    log.info("anim state:", state, "t", string.format("%.2f", self.time),
             "x", string.format("%.2f", self.s),
             "y", string.format("%.2f", self.entity:position().y))
  end
end

-- Picks the mood and eases the face toward it.
local function express(self, dt, moving)
  self.still = (moving or not self.grounded) and 0 or self.still + dt
  self.feeling_left = math.max(0, self.feeling_left - dt)
  local mood = "neutral"
  if self.feeling_left > 0 then mood = self.feeling
  elseif self.done then mood = "happy"
  elseif self.still > self.sleepy_after then mood = "sleepy"
  elseif self.still > self.curious_after and self.still < self.curious_after + 3 then mood = "curious" end
  if mood ~= self.mood then
    self.mood = mood
    log.info("mood:", mood, "t", string.format("%.2f", self.time))
  end
  for name, i in pairs(FACES) do
    local want = name == mood and 1 or 0
    local w = self.face[name]
    if w ~= want then
      w = approach(w, want, dt * (name == "surprised" and 8 or 4))
      self.face[name] = w
      self.model:set_morph_weight(i, w * w * (3 - 2 * w))
    end
  end
end

function on_update(self, dt)
  self.time = self.time + dt
  if self.mount then return carried(self) end
  local pos = self.entity:position()
  self.s, self.side = self.lane.locate(pos, self.s)
  self.heading = self.lane.heading(self.s)
  self.along, self.across = path.frame(self.heading)

  local dir, run, press
  if self.autoplay then
    dir, run, press = autoplay_input(self, self.s)
  else
    dir, run, press = read_input()
  end

  if self.called then
    local d = self.called - self.s
    dir, run, press = math.clamp(d * 4, -1, 1), false, false
    if math.abs(d) < 0.03 then
      dir, self.vx, self.called, self.facing = 0, 0, nil, 1
    elseif math.abs(dir) < 0.25 then dir = 0.25 * math.sign(d) end
  end

  if self.held then dir, run, press = 0, false, false end

  -- The curve's ends.
  if (self.s <= self.lane.first and dir < 0) or (self.s >= self.lane.last and dir > 0) then dir = 0 end

  -- Ground state, coyote time and jump buffer.
  self.air_lock = math.max(0, self.air_lock - dt)
  local was_grounded, in_air = self.grounded, self.since_grounded
  -- (no ground contact is known yet in the first frames: she starts standing)
  self.grounded = self.air_lock == 0 and (self.time < 0.1 or self.entity:is_grounded())
  self.since_grounded = self.grounded and 0 or self.since_grounded + dt
  self.since_press = press and 0 or self.since_press + dt
  self.landing = math.max(0, self.landing - dt)
  if self.grounded and not was_grounded then
    self.landing = 0.18
    if in_air > 0.15 then sound.play("land", pos) end   -- not for a small step down
    self.bounced = false
    -- a jump trigger that no transition used must not fire later
    if self.model and self.model:has_animator() and self.model:anim_state() then
      self.model:reset_anim_trigger("jump")
    end
  end

  local jumped = false
  if self.since_press <= self.jump_buffer and self.since_grounded <= self.coyote_time then
    local v = self.entity:velocity()
    self.entity:set_velocity(self.along * v:dot(self.along) + vec3.up * self.jump_speed)
    self.since_press = 10
    self.since_grounded = 10
    self.air_lock = 0.1
    self.grounded = false
    jumped = true
    sound.play("jump", pos)
    log.info("jump at x", string.format("%.2f", self.s))
  elseif not self.autoplay and not self.bounced and not self.grounded
      and (input.key_released("up") or input.key_released("space") or input.gamepad_released("south")) then
    local v = self.entity:velocity()
    if v.y > 0 then self.entity:set_velocity(self.along * v:dot(self.along) + vec3.up * (v.y * 0.5)) end
  end

  -- Horizontal speed with acceleration and deceleration (less control in the air).
  local target = dir * (run and self.run_speed or self.walk_speed)
  if self.slowed then target = math.clamp(target, -self.slowed, self.slowed) end
  local rate = math.abs(target) > math.abs(self.vx) and target * self.vx >= 0 and self.acceleration
    or self.deceleration
  if not self.grounded then rate = rate * self.air_control end
  self.vx = approach(self.vx, target, rate * dt)
  -- Steer back to the lane, so nothing can push her off it.
  self.entity:set_walk_velocity(self.along * self.vx - self.across * (self.side * 8))

  -- Turn smoothly toward the movement, through the side facing the camera (yaw 180).
  if dir ~= 0 then self.facing = dir > 0 and 1 or -1 end
  local want = self.facing > 0 and 270 - self.facing_tilt or 90 + self.facing_tilt
  -- Standing still for a while, or at the goal: turn calmly to the camera, to show her face.
  local turn = self.turn_speed
  if dir == 0 and self.grounded and (self.done or self.still > self.curious_after) then
    local camera = (self.lane.view(self.s)) - self.heading
    want = 180 + camera + self.facing * self.facing_tilt
    turn = turn * 0.3
  end
  self.yaw = approach(self.yaw, want, turn * dt)
  self.entity:set_rotation(vec3(0, self.yaw + self.heading, 0))

  -- The speed she really has (a wall stops the walk cycle).
  local real = math.min(math.abs(self.entity:velocity():dot(self.along)), math.abs(self.vx))
  express(self, dt, dir ~= 0 or real > 0.15)
  animate(self, real, jumped)

  progress(self, pos)
  local _, _, ground = self.lane.point(self.s)
  if pos.y < ground + self.kill_y then respawn(self) end
end
