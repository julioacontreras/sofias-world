-- The last bridge, of toy bricks: when the girl (alone or on the bear) has crossed `trigger` of it, it starts to
-- fall apart behind her, brick by brick, and the gap runs after her up to the end. It stays about `lead` m behind
-- whoever runs, so one gets across just in time, and catches whoever walks or stops. If she falls she comes back to
-- the checkpoint before it (player.lua) and the bricks fly back into place.
--
-- tools/make_bridge.py makes the bricks (bridge_brick_<part>_<n>) and the colliders of the rows (bridge_floor_<n>).
-- Properties: first and last (the ends on the lane, path.lua), trigger (0 to 1), behind (m from her to where the first
-- bricks fall), warning (seconds of trembling before), lead (m), ride_speed and foot_speed (m/s of the gap when it is
-- closer than that and when it is further: the bear runs at 2.6 and the girl at 2.2, between the two).

local path = require("path")
local sound = require("sound")

local GRAVITY = 9.81
local BACKWARD = 7          -- m/s, how fast the part behind the first bricks falls
local TREMBLE = 1.8         -- m ahead of the gap where the bricks shake
local FALL_TIME = 3.2       -- seconds until a brick is under the clouds
local REBUILD = 1.3

local function ease(t)
  t = math.clamp(t, 0, 1)
  return t * t * (3 - 2 * t)
end

function on_start(self)
  self.lane = path.get(self.path)
  self.bricks, self.floors = {}, {}
  for _, e in ipairs(scene.entities({ id_prefix = "bridge_brick_" })) do
    local p = e:position()
    local s = self.lane.locate(p)
    -- What carries nobody already falls some metres ahead of the gap: kerbs, pillars and the bricks at the sides.
    local id = e:id()
    if id:find("_curb_") then s = s - random.range(0, 8) elseif id:find("_pier_") then s = s - random.range(1, 7)
    elseif id:find("_edge_") then s = s - random.range(0, 3.2) elseif id:find("_beam_") then s = s - random.range(0, 2) end
    self.bricks[#self.bricks + 1] = { entity = e, base = p, turn = e:rotation(), s = s,
                                      late = random.range(0, 0.7), state = "whole" }
  end
  for _, e in ipairs(scene.entities({ id_prefix = "bridge_floor_" })) do
    local p = e:position()
    self.floors[#self.floors + 1] = { entity = e, base = p, s = (self.lane.locate(p)), whole = true }
  end
  self.state = "whole"       -- "falling", "gone" or "rebuilding"
  self.time = 0
end

local function start(self, girl)
  self.state = "falling"
  self.time, self.next_shake = 0, 0
  self.front = girl.s - self.behind   -- the gap reaches from back to front
  self.back = self.front
  self.started = girl.s
  log.info("bridge: starts to fall at s", string.format("%.2f", girl.s), "gap at", string.format("%.2f", self.front))
end

local function drop(brick)
  brick.state = "falling"
  brick.time = 0
  sound.play("brick", brick.base)
  brick.speed = vec3(random.range(-0.9, 0.9), random.range(-0.4, 0.9), random.range(-0.9, 0.9))
  brick.spin = vec3(random.range(-150, 150), random.range(-80, 80), random.range(-150, 150))
end

local function rebuild(self)
  self.state, self.time, self.across = "rebuilding", 0, false
  for _, f in ipairs(self.floors) do
    f.whole = true
    f.entity:set_position(f.base)
  end
  for _, b in ipairs(self.bricks) do
    b.from = b.state ~= "whole" and vec3.up * -9 or nil
    if b.from then b.entity:set_visible(true) end
  end
  sound.play("bridge_rebuild")
  log.info("bridge: built again")
end

local function fall(self, dt, girl, bear)
  if self.time > self.warning then
    local speed = girl.mount and self.ride_speed or self.foot_speed
    self.front = self.front + math.lerp(speed[1], speed[2], math.clamp(girl.s - self.front - self.lead + 0.5, 0, 1)) * dt
    self.back = self.back - BACKWARD * dt
    for _, f in ipairs(self.floors) do
      if f.whole and f.s < self.front and f.s > self.back then
        f.whole = false
        f.entity:set_position(f.base - vec3.up * 200)
      end
    end
  end
  local left = false
  for _, b in ipairs(self.bricks) do
    if b.state == "whole" then
      left = true
      if self.time > self.warning and b.s + b.late < self.front and b.s - b.late > self.back then
        drop(b)
      elseif b.s < self.front + TREMBLE + b.late and b.s > self.front - 6 then
        b.entity:set_position(b.base + vec3(random.range(-0.012, 0.012), random.range(-0.03, 0.012), random.range(-0.012, 0.012)))
        b.shaken = true
      end
    end
    if b.state == "falling" then
      left = true
      b.time = b.time + dt
      local t = b.time
      b.entity:set_position(b.base + b.speed * t - vec3.up * (GRAVITY / 2 * t * t))
      b.entity:set_rotation(b.turn + b.spin * t)
      if t > FALL_TIME then
        b.state = "gone"
        b.entity:set_visible(false)
      end
    end
  end

  local on_it = girl.s < self.last and girl.s > self.first
  self.shaking = on_it and left
  if on_it then
    self.next_shake = self.next_shake - dt
    if self.next_shake <= 0 then
      scene.find("camera"):script().shake(0.035)
      self.next_shake = 0.32
    end
    scene.find("camera"):script().chased = true
    girl.feel("surprised", 0.4)
    if bear then bear.fright = 0.4 end
  elseif not self.across and girl.s >= self.last then
    self.across = true
    girl.feel("happy", 3)
    if bear and girl.mount then bear.joy = 3 end
    log.info("bridge: across, the gap is", string.format("%.2f", girl.s - self.front), "m behind, after", string.format("%.2f", self.time), "s")
  end
  if not left then self.state = "gone" end
end

function on_update(self, dt)
  local entity, bear = scene.find("girl"), scene.find("bear")
  local girl = entity:script()
  bear = bear and bear:script()
  if not girl or not girl.feel then return end
  self.time = self.time + dt
  sound.loop("bridge_shake", self.state == "falling" and self.shaking == true)

  if self.state == "whole" then
    if girl.s > self.first + (self.last - self.first) * self.trigger and girl.s < self.last then
      start(self, girl)
      -- Should he fall without her, he comes back before the bridge, not to where she met him.
      if bear and bear.lane and bear.s > self.first - 25 then
        bear.checkpoint_s = self.first - 1.5
        local x, z, y = self.lane.point(bear.checkpoint_s)
        bear.checkpoint = vec3(x, y + 0.05, z)
      end
    end
  elseif self.state == "rebuilding" then
    local done = self.time > REBUILD + 0.6
    for _, b in ipairs(self.bricks) do
      local t = ease((self.time - (b.s - self.first) / (self.last - self.first) * 0.6) / REBUILD)
      if b.from then
        b.entity:set_position(b.base + b.from * (1 - t))
        b.entity:set_rotation(b.turn + vec3(0, 160 * (1 - t), 0))
      end
      if done then
        b.entity:set_position(b.base)
        b.entity:set_rotation(b.turn)
        b.state, b.from = "whole", nil
      end
    end
    if done then self.state = "whole" end
  else
    if self.state == "falling" then fall(self, dt, girl, bear) end
    -- Back at the checkpoint before it (not while she is still on her way down).
    if girl.s < self.first and girl.grounded then rebuild(self) end
  end
end
