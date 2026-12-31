-- The puzzle for two: a block of big bricks too high for the bear, with a tunnel too low for him. The
-- girl leaves him sitting on the lift in front of the block, walks in and pulls the lever that stands on the lift inside
-- (W or gamepad west): both lifts go up to the top of the block, where they meet again. If he is not on his
-- lift the lever comes back, and his lift hops to show that something is missing there.
-- tools/make_lift.py makes the models and writes the entities into the scene.
-- Properties: bear_s and girl_s (the lifts on the lane, path.lua), rise (m), seconds (the way up), fence (the
-- height where the invisible wall behind the bear goes once he is up), view (the camera, path.lua).

local path = require("path")
local sound = require("sound")

local TILT = 35            -- of the lever, degrees
local ON_PAD = 0.58        -- how far from the middle of his lift the bear may sit
local AT_LEVER = 0.45

local function ease(t)
  t = math.clamp(t, 0, 1)
  return t * t * (3 - 2 * t)
end

function on_start(self)
  self.lane = path.get(self.path)
  self.lane.add_focus(self.view)
  self.parts = { bear = {}, girl = {} }
  local function part(side, id)
    local e = scene.find(id)
    table.insert(self.parts[side], { entity = e, base = e:position() })
    return e
  end
  part("bear", "lift_bear")
  part("bear", "lift_bear_body")
  part("girl", "lift_girl")
  part("girl", "lift_girl_body")
  part("girl", "lift_lever")
  self.handle = part("girl", "lift_lever_handle")
  self.handle_yaw = self.handle:rotation().y
  self.pull = nil          -- seconds since the lever was pulled
  self.up = false
end

local function raise(self, side, y)
  for _, p in ipairs(self.parts[side]) do p.entity:set_position(p.base + vec3.up * y) end
end

function on_update(self, dt)
  if self.up then return end
  local girl, bear = scene.find("girl"):script(), scene.find("bear"):script()
  if not girl or not girl.feel or not bear or not bear.phase then return end

  if not self.pull then
    local asked = input.key_pressed("w") or input.gamepad_pressed("west")
    if asked and not girl.mount and girl.grounded and math.abs(girl.s - self.girl_s) < AT_LEVER then
      self.pull = 0
      self.works = bear.phase == "waiting" and bear.grounded and math.abs(bear.s - self.bear_s) < ON_PAD
      girl.held = true
      self.moved = false
      sound.play("lever", self.handle:position())
      log.info("lift: lever pulled, the bear is", self.works and "on his lift" or "not there")
      if not self.works then scene.find("camera"):script().show(self.bear_s, 1.9) end
    end
    return
  end

  self.pull = self.pull + dt
  local t = self.pull
  if t > 0.5 and not self.moved then
    self.moved = true
    sound.play(self.works and "lift" or "wrong")
  end
  if self.works then
    self.handle:set_rotation(vec3(0, self.handle_yaw, TILT - 2 * TILT * ease(t / 0.35)))
    local y = self.rise * ease((t - 0.5) / self.seconds)
    raise(self, "bear", y)
    raise(self, "girl", y)
    if t > self.seconds + 0.6 then
      self.up = true
      girl.held = false
      girl.feel("happy", 2.5)
      bear.joy = 2.5
      local fence = scene.find("lift_fence")
      local p = fence:position()
      fence:set_position(vec3(p.x, self.fence, p.z))
      log.info("lift: up")
    end
  else
    local lever = t < 1.0 and ease(t / 0.35) or 1 - ease((t - 1.0) / 0.5)
    self.handle:set_rotation(vec3(0, self.handle_yaw, TILT - 2 * TILT * lever))
    local hop = (t > 0.5 and t < 1.7) and math.abs(math.sin((t - 0.5) / 0.6 * math.pi)) * 0.12 or 0
    raise(self, "bear", hop)
    if t > 1.8 then
      raise(self, "bear", 0)
      self.pull = nil
      girl.held = false
      girl.feel("curious", 1.5)
    end
  end
end
