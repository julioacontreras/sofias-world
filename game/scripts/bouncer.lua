-- The bouncy pillow: a trigger just above a low cushion that launches the girl (or the giant bear) upward, then
-- squashes and springs back the pillow model (the entity named by the "model" property).
-- Properties: launch_speed (m/s), model (entity id).

local sound = require("sound")

function on_start(self)
  self.visual = scene.find(self.model)
  self.rest = self.visual:scale()
  self.t = 10
end

function on_trigger_enter(self, other)
  if other:id() ~= "girl" and other:id() ~= "bear" then return end
  local who = other:script()
  if not who or who.mount or other:velocity().y > 0.5 then return end
  who.launch(self.launch_speed)
  self.t = 0
  sound.play("bounce", other:position())
  log.info("boing")
end

function on_update(self, dt)
  self.t = self.t + dt
  local squash = math.exp(-self.t * 6) * math.cos(self.t * 22) * 0.45
  self.visual:set_scale(vec3(self.rest.x * (1 + squash * 0.3), self.rest.y * (1 - squash),
                             self.rest.z * (1 + squash * 0.3)))
end
