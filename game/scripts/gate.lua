-- The toy gate across the path: closed until the word puzzle before it is solved (puzzle.lua calls
-- self.open). The two leaves swing away from her and stay open.
-- Properties: s (distance along the lane, path.lua), left and right (entity ids of the leaves), block
-- (id of the collider that closes the way), angle (degrees), seconds.

local sound = require("sound")

function on_start(self)
  self.leaves = { scene.find(self.left), scene.find(self.right) }
  self.closed_yaw = self.leaves[1]:rotation().y
  self.opened = false
  self.t = 0
  self.open = function()
    if self.opened then return end
    self.opened = true
    sound.play("gate", self.leaves[1]:position())
    log.info("the gate opens")
  end
end

-- 0 to 1, a little past it and back, like a toy on a spring.
local function swing(t)
  local u = t - 1
  return 1 + 2.2 * u * u * u + 1.2 * u * u
end

function on_update(self, dt)
  if not self.opened or self.t >= 1 then return end
  self.t = math.min(1, self.t + dt / self.seconds)
  local a = self.angle * swing(self.t)
  self.leaves[1]:set_rotation(vec3(0, self.closed_yaw + a, 0))
  self.leaves[2]:set_rotation(vec3(0, self.closed_yaw - a, 0))
  if self.t > 0.45 and not self.free then
    self.free = true
    scene.find(self.block):destroy()
  end
end
