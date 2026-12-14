-- beacon.lua: spins its entity and makes it blink. The smallest useful script.
-- Properties: spin (radians/s), blink (blinks per second)

function on_update(self, dt)
    self.entity:rotate(vec3(0, 1, 0), (self.spin or 1.5) * dt)
    local on = math.floor(time() * (self.blink or 1) * 2) % 2 == 0
    self.entity.visible = on
end
