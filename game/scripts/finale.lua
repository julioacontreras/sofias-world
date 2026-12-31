-- The end of the game: when the girl reaches the goal night falls over the castle, its windows light up one after
-- another, the camera flies back until the whole castle is in the picture, and fireworks go up behind it, until
-- the game is left or played again. tools/make_finale.py makes the sky, the effects and the windows and writes the
-- entities into the scene.
-- Properties: castle (its foot), view_from and view_to (where the camera ends and looks), leave_after and
-- leave_seconds (when it leaves the girl and how long it flies).

local sound = require("sound")

local DUSK = 8              -- seconds
local SKY, SUN = 0.045, 0.32 -- what is left of the day's light at night
local MOON = vec3(0.3, 0.42, 1.0)
local LAMP = 6.0e6          -- candela
local FLASH = 4.0e6
local FIRST = 6.0           -- seconds until the first rocket
local GRAND = 13.5          -- and until five go off together
local CLIMB = 1.35          -- seconds a rocket flies
local COLOURS = {
  { 1.0, 0.35, 0.75 }, { 0.85, 0.45, 1.0 }, { 1.0, 0.55, 0.85 }, { 0.6, 0.55, 1.0 }, { 1.0, 0.4, 0.45 }, { 1.0, 0.75, 0.45 },
}

local function ease(t)
  t = math.clamp(t, 0, 1)
  return t * t * (3 - 2 * t)
end

function on_start(self)
  self.playing = false
  self.rockets = {}
  self.effects = {}           -- alive, to hide them when she plays again
  self.flashes = {}
  self.windows, self.lamps = {}, {}
  for _, e in ipairs(scene.entities({ id_prefix = "finale_windows_" })) do self.windows[#self.windows + 1] = e end
  for _, e in ipairs(scene.entities({ id_prefix = "finale_lamp_" })) do self.lamps[#self.lamps + 1] = e end
  for _, e in ipairs(scene.entities({ id_prefix = "finale_flash_" })) do
    self.flashes[#self.flashes + 1] = { entity = e, left = 0 }
  end
end

-- Pitch and yaw that look from a to b, as the camera's rotation wants them.
local function look(a, b)
  local d = b - a
  return math.deg(math.atan(d.y, math.sqrt(d.x * d.x + d.z * d.z))), math.deg(math.atan(-d.x, -d.z))
end

local function spawn(self, ...)
  for i = #self.effects, 1, -1 do
    if not self.effects[i]:valid() then table.remove(self.effects, i) end
  end
  local e = effects.spawn(...)
  self.effects[#self.effects + 1] = e
  return e
end

-- Particles outlive a change of scene, and the night sky would stay over the new day.
function on_message(self, name)
  if name == "play_again" and self.playing then
    self.playing, self.over = false, true
    sound.music(nil, 0.3)
    for _, e in ipairs(self.effects) do
      if e:valid() then
        e:set_effect_tint(vec3(0, 0, 0), 0)
        e:stop()
      end
    end
  end
end

local function start(self)
  self.playing, self.time = true, 0
  self.next_rocket, self.grand = FIRST, false
  self.sun = scene.find("sun")
  self.sun_colour, self.sun_light = self.sun:light_color(), self.sun:light_intensity()
  self.night = spawn(self, "effects/night.json", vec3(self.castle[1], 0, self.castle[3] - 620),
                             { scale = 2.2, tint = { 1, 1, 1, 0 }, auto_destroy = false })
  for _, e in ipairs(self.lamps) do e:set_light_enabled(true) end
  for _, f in ipairs(self.flashes) do f.entity:set_light_enabled(true) end
  sound.music("finale", 1)
  log.info("finale: night falls")
end

local function launch(self, x, height, z, colour, ring)
  local foot = vec3(self.castle[1] + x * 0.55, self.castle[2] + 12, self.castle[3] - 14 + z)
  sound.play("rocket", foot)
  self.rockets[#self.rockets + 1] = {
    from = foot, to = vec3(self.castle[1] + x, self.castle[2] + height, self.castle[3] - 14 + z), time = 0,
    colour = colour or random.pick(COLOURS), ring = ring, trail = spawn(self, "effects/rocket.json", foot),
  }
end

local function burst(self, r)
  sound.play(r.scale and "bouquet" or "firework", r.to)   -- only the rockets of the bouquet have a scale
  spawn(self, r.ring and "effects/firework_ring.json" or "effects/firework.json", r.to,
                { tint = r.colour, scale = r.scale or random.range(0.85, 1.2) })
  local f = self.flashes[1]
  for _, other in ipairs(self.flashes) do if other.left < f.left then f = other end end
  f.left = 1
  f.entity:set_position(r.to + vec3(0, 0, 34))
  f.entity:set_light_color(vec3(r.colour[1], r.colour[2], r.colour[3]))
end

local function fireworks(self, dt)
  if not self.grand and self.time > GRAND then   -- like a bouquet over the towers
    self.grand = true
    for i, p in ipairs({ { -48, 68 }, { -26, 52 }, { 0, 79 }, { 28, 55 }, { 49, 70 } }) do
      launch(self, p[1], p[2], 0, COLOURS[(i - 1) % 4 + 1])
      self.rockets[#self.rockets].scale = i == 3 and 1.3 or 1.1
    end
    self.next_rocket = self.time + 2.6
  elseif self.time > self.next_rocket then
    launch(self, random.range(-52, 52), random.range(52, 80), random.range(-10, 10), nil, random.chance(0.35))
    self.next_rocket = self.time + random.range(0.25, 0.7)
  end
  for i = #self.rockets, 1, -1 do
    local r = self.rockets[i]
    r.time = r.time + dt / CLIMB
    local t = math.min(r.time, 1)
    r.trail:set_position(r.from + (r.to - r.from) * (1 - (1 - t) * (1 - t)))
    if r.time >= 1 then
      r.trail:stop()
      burst(self, r)
      table.remove(self.rockets, i)
    end
  end
  for _, f in ipairs(self.flashes) do
    f.left = math.max(0, f.left - dt / 0.9)
    f.entity:set_light_intensity(FLASH * f.left * f.left)
  end
end

local function camera(self)
  local t = (self.time - self.leave_after) / self.leave_seconds
  if t < 0 then return end
  local entity = scene.find("camera")
  if not self.from then
    entity:script().taken = true
    self.from, self.turn = entity:position(), entity:rotation()
  end
  local k = ease(t)
  local to, aim = vec3(self.view_from[1], self.view_from[2], self.view_from[3]), vec3(self.view_to[1], self.view_to[2], self.view_to[3])
  local p = self.from + (to - self.from) * k + vec3.up * (math.sin(k * math.pi) * 7)
  p.y = p.y + math.sin(self.time * 0.25) * 0.4 * k
  local pitch, yaw = look(p, aim)
  local w = ease(t * 1.7)
  entity:set_position(p)
  entity:set_rotation(vec3(math.lerp(self.turn.x, pitch, w), math.lerp((self.turn.y + 180) % 360 - 180, yaw, w), 0))
end

function on_update(self, dt)
  if self.over then return end
  if not self.playing then
    local girl = scene.find("girl"):script()
    if girl and girl.done then start(self) end
    return
  end
  self.time = self.time + dt

  local dusk = ease(self.time / DUSK)
  weather.set("sky", math.lerp(1, SKY, dusk), 0)
  local sunset = vec3(1, 0.45, 0.3)
  local colour = dusk < 0.5 and self.sun_colour:lerp(sunset, dusk * 2) or sunset:lerp(MOON, dusk * 2 - 1)
  self.sun:set_light_color(colour)
  self.sun:set_light_intensity(self.sun_light * math.lerp(1, SUN, ease(self.time / DUSK * 1.15)))
  self.night:set_effect_tint(vec3(1, 1, 1), ease((self.time - 0.8) / (DUSK - 3)))
  for i, e in ipairs(self.lamps) do e:set_light_intensity(LAMP * ease((self.time - 5) / 4)) end
  for i, e in ipairs(self.windows) do
    if not e:visible() and self.time > 4 + i * 0.55 then e:set_visible(true) end
  end
  camera(self)
  fireworks(self, dt)
end
