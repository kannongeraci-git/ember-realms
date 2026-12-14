-- drone.lua: a glowing drone that circles a point, bobs up and down, and chimes when
-- the player comes close. Properties (set in C++ or the scene file):
--   radius, height, speed (radians/s), center_x, center_z
--
-- Try it: edit this file next to EmberSandbox.exe (assets/scripts/drone.lua), save, press F5.

function on_create(self)
    self.radius = self.radius or 6
    self.height = self.height or 3
    self.speed = self.speed or 0.6
    self.center = vec3(self.center_x or 0, 0, self.center_z or 0)
    self.angle = 0
    self.cooldown = 0
    self.base_light = self.entity.light_intensity
    log("drone ready:", self.entity.name, "radius", self.radius)
end

function on_update(self, dt)
    self.angle = self.angle + self.speed * dt
    local t = time()

    -- Circle + bob
    local offset = vec3(math.cos(self.angle) * self.radius, 0, math.sin(self.angle) * self.radius)
    local pos = self.center + offset
    pos.y = self.height + math.sin(t * 2.0) * 0.4
    self.entity.position = pos

    -- Face the direction of travel (the tangent of the circle)
    local tangent = vec3(-math.sin(self.angle), 0, math.cos(self.angle))
    self.entity:look_at(pos + tangent)

    -- Pulse the light
    self.entity.light_intensity = self.base_light * (0.8 + 0.2 * math.sin(t * 6.0))

    -- Chime when the player is near
    self.cooldown = math.max(0, self.cooldown - dt)
    local player = world.find("Player")
    if player and self.cooldown == 0 then
        local d = (player.position - pos):length()
        if d < 3.0 then
            audio.play_at("assets/audio/chime.wav", pos, 0.8)
            self.cooldown = 2.0
        end
    end
end
