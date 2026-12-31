-- Turns an entity around its own Z axis (windmill sails). Properties: speed (degrees/s).

function on_start(self)
  local r = self.entity:rotation()
  self.yaw, self.roll = r.y, r.z
end

function on_update(self, dt)
  self.roll = (self.roll + self.speed * dt) % 360
  self.entity:set_rotation(vec3(0, self.yaw, self.roll))
end
