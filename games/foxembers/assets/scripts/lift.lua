-- lift.lua: moves its entity smoothly between two heights. Works with a kinematic
-- RigidBodyComponent: physics follows the transform, and whatever stands on it rides along.
-- Properties: bottom, top (heights), period (seconds for a full up-and-down cycle)

function on_create(self)
    self.bottom = self.bottom or 1.65
    self.top = self.top or 5.0
    self.period = self.period or 8.0
    self.base = self.entity.position
    self.t = 0
end

-- Fixed update: the lift moves in step with the physics simulation.
function on_fixed_update(self, dt)
    self.t = self.t + dt
    local phase = 0.5 - 0.5 * math.cos(self.t / self.period * 2 * math.pi) -- 0..1, eased at both ends
    local p = self.base
    self.entity.position = vec3(p.x, self.bottom + (self.top - self.bottom) * phase, p.z)
end
