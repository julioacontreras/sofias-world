-- The lane the characters move on. Everything else works with s, the distance along it in metres.
--
-- path.get(name, lane_z): name is a module with the points of a curve (scripts/<name>.lua, written by the
-- world's build script); without a name it is the straight lane of the first level: s = x at z = lane_z.
--
-- A lane has:
--   locate(p, hint)  s of a point and its offset to the side (+ = the camera's side); hint = the last s
--   point(s)         x, z of the centre and the ground's height there (0 on the straight lane)
--   heading(s)       turn of the direction of travel, in degrees (0 = +X, 90 = -Z)
--   view(s)          the camera there: yaw, distance factor, tilt up in degrees, metres higher (0, 1, 0, 0 on the straight lane)
--   first, last      the ends
--   add_focus(f)     another camera for a stretch, for the script of what is there (puzzle.lua, lift.lua): { from,
--                    full_from, full_to, to, yaw, distance, tilt, rise, centre, pull (0 to 1: how much it stays at
--                    centre) }; stretches do not overlap
--   follow(s)        where along the lane the camera looks for a character at s
-- and path.frame(heading) gives the unit vectors along the lane and toward the camera's side.

local M = {}
local lanes = {}

function M.frame(heading)
  local a = math.rad(heading)
  return vec3(math.cos(a), 0, -math.sin(a)), vec3(math.sin(a), 0, math.cos(a))
end

local function straight(lane_z)
  return {
    first = -math.huge, last = math.huge,
    locate = function(p) return p.x, p.z - lane_z end,
    point = function(s) return s, lane_z, 0 end,
    heading = function() return 0 end,
    view = function() return 0, 1, 0, 0 end,
    follow = function(s) return s end,
  }
end

-- data: { step = metres between points, { x, y, z, heading, view yaw, view distance, view tilt }, ... }
local function curved(data)
  local n, step = #data, data.step
  local function sample(s, k)
    local f = math.clamp(s / step, 0, n - 1.0001)
    local i = math.floor(f)
    local a, b = data[i + 1][k], data[i + 2][k]
    return a + (b - a) * (f - i)
  end
  local lane = { curved = true, first = 1, last = (n - 1) * step - 0.5 }
  function lane.locate(p, hint)
    local from, to = 1, n - 1
    if hint then
      from = math.clamp(math.floor((hint - 3) / step) + 1, 1, n - 1)
      to = math.clamp(math.floor((hint + 3) / step) + 1, 1, n - 1)
    end
    local best, s, side = math.huge, 0, 0
    for i = from, to do
      local a, b = data[i], data[i + 1]
      local dx, dz = b[1] - a[1], b[3] - a[3]
      local px, pz = p.x - a[1], p.z - a[3]
      local len2 = dx * dx + dz * dz
      local t = math.clamp((px * dx + pz * dz) / len2, 0, 1)
      local ex, ez = px - dx * t, pz - dz * t
      local d = ex * ex + ez * ez
      if d < best then
        best, s = d, (i - 1 + t) * step
        side = (dx * pz - dz * px) / math.sqrt(len2)
      end
    end
    return s, side
  end
  function lane.point(s) return sample(s, 1), sample(s, 3), sample(s, 2) end
  function lane.heading(s) return sample(s, 4) end
  local focuses = {}         -- by where they start, so a scene played again does not add them twice
  function lane.add_focus(f) focuses[f.from] = f end
  local function focused(s)
    for _, f in pairs(focuses) do
      if s > f.from and s < f.to then
        local t = math.min(1, (s - f.from) / (f.full_from - f.from), (f.to - s) / (f.to - f.full_to))
        return t * t * (3 - 2 * t), f
      end
    end
    return 0
  end
  function lane.view(s)
    local yaw, distance, tilt = sample(s, 5), sample(s, 6), sample(s, 7)
    local w, f = focused(s)
    if w == 0 then return yaw, distance, tilt, 0 end
    return math.lerp(yaw, f.yaw, w), math.lerp(distance, f.distance, w), math.lerp(tilt, f.tilt, w), f.rise * w
  end
  function lane.follow(s)
    local w, f = focused(s)
    return w == 0 and s or math.lerp(s, f.centre, w * f.pull)
  end
  return lane
end

function M.get(name, lane_z)
  if not name then return straight(lane_z or 0) end
  lanes[name] = lanes[name] or curved(require(name))
  return lanes[name]
end

return M
