-- The giant teddy bear: a physics character (this entity) with the model on the child "bear_model".
-- He waits sitting behind the lane. When the girl is near, W (or gamepad west) calls him: she walks to
-- his side, he picks her up with his paw, puts her on his shoulder and stands up. Then the girl's
-- controls (arrows, Q) give him orders: she points where to go with her arm (up for a jump)
-- and he obeys obey_delay seconds later, with a giant's weight. W again: he steps behind the lane,
-- sits down and she hops off.
--
-- phase: "waiting" -> "coming" (she walks to his side) -> "lifting" -> "ridden" -> "parking" ->
-- "sitting" -> "waiting".
--
-- Rider: a second girl model ("girl_rider", on the bone "Seat", which the clip "lift" carries from the
-- floor to the shoulder) is shown while riding and the real one is hidden; the girl's character is
-- carried along (player.lua). She sits on the shoulder on the camera's side and scoots across behind
-- his head when he turns around.
--
-- Model: models/bear.glb with animations/bear.json; this sets "speed", "grounded", "sit", "lift", "jump".
--
-- He uses the girl's lane (path.lua): lane_z and rest_z are then offsets to the side on a curve, and
-- the autoride_* values are distances along it.
--
-- autoride (debug only, keep false): she gets on by herself and he walks to the goal, jumping at
-- autoride_jumps and running from autoride_run_from; with autoride_off she gets off at that x.

local path = require("path")
local sound = require("sound")

local FACES = { happy = 1, blink = 2, surprised = 3 }

local function approach(v, target, step)
  return v + math.clamp(target - v, -step, step)
end

function on_start(self)
  self.model = scene.find("bear_model")
  self.rider = scene.find("girl_rider")
  self.girl = scene.find("girl")
  self.rider:set_visible(false)
  self.rest = self.rest_z - (self.path and 0 or self.lane_z)   -- where he sits, beside the lane
  self.phase = "waiting"
  self.phase_time = 0
  self.order = 0             -- the direction she points to
  self.order_time = 10       -- seconds since she started pointing there
  self.jump_point = 0        -- seconds left of pointing up
  local p = self.entity:position()
  self.checkpoint = vec3(p.x, p.y, p.z)
  self.lane = path.get(self.path, self.lane_z)
  self.s, self.offset = self.lane.locate(p)
  self.checkpoint_s = self.s
  self.heading = self.lane.heading(self.s)
  self.along, self.across = path.frame(self.heading)
  self.home_yaw = (self.entity:rotation().y - self.heading) % 360   -- yaws are relative to the lane
  self.yaw = self.home_yaw
  self.ridden = false        -- her orders count (other scripts may read it)
  self.sitting = true
  self.vx = 0
  self.facing = 1
  self.side = 1              -- the rider's shoulder: 1 = his right (where he puts her), -1 = his left
  self.grounded = true
  self.since_grounded = 0
  self.since_press = 10
  self.air_lock = 0
  self.air_time = 0
  self.time = 0
  self.next_jump = 1
  self.next_blink = 2
  self.state = ""
  self.joy = 0
  self.face = { happy = 0, blink = 0, surprised = 0 }
  self.fright = 0
  -- Called by the bouncy pillow.
  self.launch = function(speed)
    self.entity:set_velocity(vec3(0, speed, 0))
    self.air_lock = 0.1
    self.since_grounded = 10
    self.fright = 0.7
  end
end

-- The "use" key.
local function interact(self)
  return input.key_pressed("w") or input.gamepad_pressed("west")
end

local function enter(self, phase)
  self.phase = phase
  self.phase_time = 0
  log.info("bear:", phase, "t", string.format("%.2f", self.time))
end

-- A point given in the bear's own space (x: his left, z: his front), in the world.
local function beside(self, x, z)
  local p = self.entity:position()
  local a = math.rad(self.yaw + self.heading + 180)
  return vec3(p.x + x * math.cos(a) + z * math.sin(a), p.y, p.z - x * math.sin(a) + z * math.cos(a))
end

-- Seat of the rider on the bone: his right shoulder, or the left one, around the back of his head.
local function place_rider(self, dt)
  local want = self.facing > 0 and 1 or -1
  local before = self.side
  self.side = approach(self.side, want, dt * 3.2)
  if before * self.side <= 0 and before ~= self.side then
    self.rider:play_animation(want > 0 and "ride_L" or "ride_R", { fade = 0.2 })
  end
  local back = 1 - self.side * self.side
  self.rider:set_position(vec3((1 - self.side) * self.seat_x, -self.seat_drop + back * 0.06, -back * 0.42))
end

-- Her arm on the outer side points along the order, up while he takes off; else she holds on to him.
local function point(self, dt)
  self.jump_point = math.max(0, self.jump_point - dt)
  local up = self.jump_point > 0
  local arm, other = "point_right", "point_left"
  if self.side < 0 then arm, other = other, arm end
  self.rider:clear_ik_target(other)
  if self.phase == "ridden" and (self.order ~= 0 or up) then
    local p = self.rider:world_position() + vec3(0, 0.46, 0)
    local dir = (self.along * (self.order * (up and 0.6 or 1)) + vec3.up * (up and 1.5 or -0.04)
      + self.across * (up and 1.0 or 0.6)):normalized()
    self.rider:set_ik_target(arm, p + dir * 1.5, 1)
    self.rider:set_look_at(p + self.along * (self.order * 3) + vec3.up * (up and 1.5 or 0.1) + self.across * 1.4, 0.7)
  else
    self.rider:clear_ik_target(arm)
    self.rider:clear_look_at()
  end
end

local function autoride_input(self, x)
  if x >= self.autoride_until then return 0, false, false end
  local jump_x = self.autoride_jumps[self.next_jump]
  local press = false
  if jump_x and x >= jump_x and self.grounded then
    press = true
    self.next_jump = self.next_jump + 1
  end
  return 1, x >= self.autoride_run_from, press
end

local function express(self, dt)
  self.joy = math.max(0, self.joy - dt)
  self.fright = math.max(0, self.fright - dt)
  local glad, scared = self.joy > 0 and self.fright == 0, self.fright > 0
  if glad and not self.glad then sound.play("bear_happy", self.entity:position()) end
  if scared and not self.scared then sound.play("bear_scared", self.entity:position()) end
  self.glad, self.scared = glad, scared
  self.next_blink = self.next_blink - dt
  if self.next_blink < -0.16 then self.next_blink = random.range(2.2, 5.0) end
  local want = {
    happy = (self.joy > 0 and self.fright == 0) and 1 or 0,
    surprised = self.fright > 0 and 1 or 0,
    blink = self.next_blink < 0 and 1 or 0,
  }
  for name, i in pairs(FACES) do
    local w = self.face[name]
    if w ~= want[name] then
      w = approach(w, want[name], dt * (name == "happy" and 4 or 14))
      self.face[name] = w
      self.model:set_morph_weight(i, w * w * (3 - 2 * w))
    end
  end
end

local function animate(self, speed, jumped)
  local model = self.model
  local state = model:anim_state()
  if not state then return end
  model:set_anim_param("speed", speed)
  model:set_anim_param("grounded", self.grounded)
  model:set_anim_param("sit", self.sitting)
  if jumped then model:anim_trigger("jump") end
  model:set_animation_speed(state == "move" and math.clamp(speed / self.walk_speed, 0.5, 1) or 1)
  if state ~= self.state then
    self.state = state
    log.info("bear state:", state, "t", string.format("%.2f", self.time),
             "x", string.format("%.2f", self.s))
  end
end

function on_update(self, dt)
  self.time = self.time + dt
  local pos = self.entity:position()
  local girl = self.girl:script()
  self.s, self.offset = self.lane.locate(pos, self.s)
  self.heading = self.lane.heading(self.s)
  self.along, self.across = path.frame(self.heading)

  -- Ground state.
  self.air_lock = math.max(0, self.air_lock - dt)
  local was_grounded = self.grounded
  self.grounded = self.air_lock == 0 and (self.time < 0.1 or self.entity:is_grounded())
  self.since_grounded = self.grounded and 0 or self.since_grounded + dt
  if self.grounded and not was_grounded then
    if self.air_time > 0.25 then
      scene.find("camera"):script().shake(math.min(0.02 + self.air_time * 0.05, 0.07))
      sound.play("bear_land", pos)
      log.info("bear lands at x", string.format("%.2f", self.s))
    end
    if self.model:anim_state() then self.model:reset_anim_trigger("jump") end
  end
  self.air_time = self.grounded and 0 or self.air_time + dt

  -- Getting on and off.
  self.phase_time = self.phase_time + dt
  local gp = self.girl:position()
  self.near = self.phase == "waiting" and self.phase_time > 0.5 and girl.grounded and not girl.done
    and self.model:anim_state() == "sit"
    and math.abs(girl.s - self.s) < self.reach and math.abs(gp.y - pos.y) < 0.4
  if self.phase == "waiting" then
    if self.near and (interact(self) or (self.autoride and self.time > 1 and not self.rode)) then
      girl.come(beside(self, self.spot[1], self.spot[2]))
      enter(self, "coming")
    end
  elseif self.phase == "coming" then
    if not girl.called or self.phase_time > 4 then
      self.model:anim_trigger("lift")
      self.joy = 1.0
      self.facing, self.side = 1, 1
      enter(self, "lifting")
    end
  elseif self.phase == "lifting" then
    -- 0.62 s into the clip the paw is down: she hops on it, as the rider from here on.
    if not self.rider:visible() and self.phase_time > 0.62 then
      self.rider:set_visible(true)
      self.rider:play_animation("jump_start", { loop = false })
      self.rode = true
      girl.ride(self.entity)
      sound.play("bear_up", pos)
    elseif self.rider:visible() and self.phase_time > 0.85 and self.rider:anim_clip() == "jump_start" then
      self.rider:cross_fade("ride_L", 0.25)
    end
    if self.phase_time > 2.0 then self.sitting = false; self.joy = 1.5 end
    if self.model:anim_state() == "idle" then
      self.ridden = true
      enter(self, "ridden")
    end
  elseif self.phase == "ridden" then
    if self.grounded and (interact(self) or (self.autoride_off and self.s > self.autoride_off)) then
      self.ridden = false
      self.order = 0
      enter(self, "parking")
    end
  elseif self.phase == "parking" then
    if (math.abs(self.offset - self.rest) < 0.05 and math.abs(self.yaw - self.home_yaw) < 2) or self.phase_time > 3 then
      self.sitting = true
      enter(self, "sitting")
    end
  elseif self.phase == "sitting" and self.model:anim_state() == "sit" then
    self.rider:set_visible(false)
    girl.leave(self.rider:world_position(), self.along * -1.1 + vec3.up * 1.6 + self.across * 1.5)
    enter(self, "waiting")
  end

  -- Her orders: he follows a new direction obey_delay after she points there, and stops at once.
  local dir, run, press = 0, false, false
  if self.phase == "ridden" then
    local want
    if self.autoride then want, run, press = autoride_input(self, self.s)
    else want, run, press = girl.read_input() end
    want = math.abs(want) < 0.2 and 0 or want
    if math.sign(want) ~= math.sign(self.order) then self.order_time = 0 end
    self.order = math.sign(want)
    self.order_time = self.order_time + dt
    if self.order_time >= self.obey_delay then dir = want end
    if press then self.jump_point = 0.55 end
  end
  if (self.s <= self.lane.first and dir < 0) or (self.s >= self.lane.last and dir > 0) then dir = 0 end
  self.since_press = press and 0 or self.since_press + dt
  local jumped = false
  if self.since_press <= 0.12 and self.since_grounded <= 0.1 then
    self.entity:set_velocity(self.along * self.entity:velocity():dot(self.along) + vec3.up * self.jump_speed)
    self.since_press, self.since_grounded, self.air_lock, self.grounded = 10, 10, 0.1, false
    jumped = true
    sound.play("bear_jump", pos)
    log.info("bear jumps at x", string.format("%.2f", self.s))
  end

  local target = dir * (run and self.run_speed or self.walk_speed)
  local faster = math.abs(target) > math.abs(self.vx) and target * self.vx >= 0
  local rate = (faster and self.acceleration or self.deceleration) * (self.grounded and 1 or 0.6)
  self.vx = approach(self.vx, target, rate * dt)
  local vz = math.clamp(((self.phase == "ridden" and 0 or self.rest) - self.offset) * 4, -0.8, 0.8)
  if self.sitting or self.phase == "lifting" then vz = 0 end
  self.entity:set_walk_velocity(self.along * self.vx + self.across * vz)

  -- Turning, through the side that faces the camera. Alone he looks at the camera.
  if dir ~= 0 then self.facing = dir > 0 and 1 or -1 end
  local want = self.home_yaw
  if self.phase == "ridden" then
    want = self.facing > 0 and 270 - self.facing_tilt or 90 + self.facing_tilt
    if girl.done then want = 180 + self.lane.view(self.s) - self.heading + self.facing * 25; self.joy = 1 end
  end
  self.yaw = approach(self.yaw, want, self.turn_speed * dt)
  self.entity:set_rotation(vec3(0, self.yaw + self.heading, 0))

  if self.phase == "lifting" then
    self.rider:set_position(vec3(0, -self.seat_drop, 0))
  elseif self.rider:visible() then
    if self.phase ~= "ridden" then self.facing = 1 end   -- back to the shoulder she gets off from
    place_rider(self, dt)
  end
  point(self, dt)

  -- Falling off the bed: back to the girl's last checkpoint.
  local _, _, ground = self.lane.point(self.s)
  if pos.y < ground + self.kill_y then
    local c = self.ridden and girl.checkpoint or self.checkpoint
    self.s = self.ridden and girl.checkpoint_s or self.checkpoint_s
    local x, z = self.lane.point(self.s)
    self.entity:set_position(vec3(x, c.y + 0.05, z))
    self.entity:set_velocity(vec3.zero)
    self.vx, self.air_lock, self.fright = 0, 0.1, 1
    log.info("the bear fell - back to x", self.s)
  end

  local real = math.min(math.abs(self.entity:velocity():dot(self.along)), math.abs(self.vx))
  express(self, dt)
  animate(self, math.max(real, math.abs(self.entity:velocity():dot(self.across))), jumped)
end
