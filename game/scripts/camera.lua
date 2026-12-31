-- Side camera. It looks along -Z at the girl with a slight downward tilt, leads in the direction
-- she runs, follows her height softly (small hops barely move it) and smooths everything.
-- On a curved lane (property "path", see path.lua) it goes along the curve and takes its yaw and
-- distance from there; min_x and max_x are distances along it.
-- Properties: distance (m), pitch (degrees down), height (m above her feet that is centred),
-- look_ahead (m at run speed), smoothing (1/s), min_x, max_x; ride_distance and ride_height while
-- she rides the giant bear. Other scripts call camera:script().shake(metres), and
-- show(s, seconds) to look at another place on the lane for a while; while they keep setting chased = true it
-- moves back and up and shows more of what is behind her (bridge.lua). With taken = true another script moves it
-- (finale.lua).

local path = require("path")

function on_start(self)
  self.lane = path.get(self.path)
  self.target = scene.find("girl")
  local p = self.target:position()
  self.x, self.y = math.max((self.lane.locate(p)), self.min_x), p.y
  self.ahead = 0
  self.ground_y = p.y
  self.ride = 0              -- 0 on foot .. 1 on the bear
  self.chase = 0             -- 0 .. 1 while something is after her
  self.jolt, self.jolt_time = 0, 0
  self.shake = function(metres) self.jolt, self.jolt_time = metres, 0 end
  self.show_left = 0
  self.show = function(s, seconds) self.show_s, self.show_left = s, seconds end
end

function on_update(self, dt)
  if self.taken then return end
  local p = self.target:position()
  local player = self.target:script()
  local vx = player and player.vx or 0
  if player and player.grounded then self.ground_y = p.y end

  local want_ahead = math.clamp(vx / 2.2, -1, 1) * self.look_ahead
  self.ahead = math.lerp(self.ahead, want_ahead, 1 - math.exp(-2.0 * dt))

  -- Follow the height she stands on; in the air follow only when she leaves a band around it.
  local want_y = math.clamp(self.ground_y, p.y - 0.4, p.y + 0.15)
  local k = 1 - math.exp(-self.smoothing * dt)
  self.chase = math.lerp(self.chase, self.chased and 1 or 0, 1 - math.exp(-1.6 * dt))
  self.chased = false
  local want_x = self.lane.follow(player.s + self.ahead - 3.8 * self.chase)
  if self.show_left > 0 then
    self.show_left = self.show_left - dt
    want_x, k = self.show_s, k * 0.6
  end
  self.x = math.lerp(self.x, math.clamp(want_x, self.min_x, self.max_x), k)
  self.y = math.lerp(self.y, want_y, 1 - math.exp(-self.smoothing * (p.y > want_y + 0.39 and 1.4 or 0.7) * dt))

  -- On the bear: further away and higher, eased.
  local riding = player and player.mount and 1 or 0
  self.ride = math.lerp(self.ride, riding, 1 - math.exp(-2.2 * dt))
  local distance = math.lerp(self.distance, self.ride_distance, self.ride)
  local height = math.lerp(self.height, self.ride_height, self.ride)
  self.jolt_time = self.jolt_time + dt
  local jolt = self.jolt * math.exp(-self.jolt_time * 9) * math.cos(self.jolt_time * 45)

  distance, height = distance * (1 + 0.25 * self.chase), height + 0.3 * self.chase
  local pitch = self.pitch + 13 * self.chase
  local rad = math.rad(pitch)
  local x, z = self.lane.point(self.x)
  local yaw, far, tilt, rise = self.lane.view(self.x)
  distance = distance * far
  local _, back = path.frame(yaw)
  self.entity:set_position(vec3(x, self.y + height + rise + math.sin(rad) * distance - jolt, z)
                           + back * (math.cos(rad) * distance))
  self.entity:set_rotation(vec3(tilt - pitch, yaw, 0))
end
