-- Moves every cloud of the scene, very slowly (all entities whose id starts with prefix).
--
-- Those in the sky (above sky_from) circle the world at `speed` m/s, always sideways for the camera, and go
-- around the back of the castle instead of through it: within castle_half degrees of its direction
-- they keep castle_clear metres from the centre. Those below, the sea of clouds, swell in place: up to
-- `sway` m sideways and `swell` m up, in long waves of `period` s.

local TAU = 2 * math.pi

local function smooth(t)
  t = math.clamp(t, 0, 1)
  return t * t * (3 - 2 * t)
end

function on_start(self)
  self.sky, self.sea = {}, {}
  local cx, cz = self.centre[1], self.centre[2]
  local castle = math.atan(self.castle[2] - cz, self.castle[1] - cx)
  for _, e in ipairs(scene.entities({ id_prefix = self.prefix })) do
    local p = e:position()
    if p.y > self.sky_from then
      local x, z = p.x - cx, p.z - cz
      self.sky[#self.sky + 1] = { entity = e, y = p.y, radius = math.sqrt(x * x + z * z),
        angle = math.atan(z, x) - castle, yaw = e:rotation().y }
    else
      self.sea[#self.sea + 1] = { entity = e, base = p, phase = p.x * 0.045 + p.z * 0.07 }
    end
  end
  self.castle_angle = castle
end

function on_update(self)
  local t = time.elapsed()
  for _, c in ipairs(self.sky) do
    local turn = t * self.speed / c.radius
    local a = (c.angle + turn + math.pi) % TAU - math.pi   -- from the castle's direction
    local near = 1 - smooth((math.deg(math.abs(a)) - self.castle_half) / 30)
    local r = c.radius + math.max(0, self.castle_clear - c.radius) * near
    a = a + self.castle_angle
    c.entity:set_position(vec3(self.centre[1] + math.cos(a) * r, c.y, self.centre[2] + math.sin(a) * r))
    c.entity:set_rotation(vec3(0, c.yaw - math.deg(turn), 0))
  end
  local w = t * TAU / self.period
  for _, c in ipairs(self.sea) do
    local a = w + c.phase
    c.entity:set_position(c.base + vec3(math.sin(a) * self.sway, math.sin(a * 0.7) * self.swell, math.cos(a) * self.sway * 0.5))
  end
end
