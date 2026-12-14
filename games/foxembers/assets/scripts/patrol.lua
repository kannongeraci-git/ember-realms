-- patrol.lua: walks an animated character back and forth between two points, turning at each
-- end, and pauses to look around if the player gets close. Properties (scene file / Inspector):
--   from_x, from_z, to_x, to_z   the two ends of the walk
--   speed                        metres per second (the walk animation is played to match)
--
-- The entity this is attached to must be (or contain) a model with an animator that has
-- a walk clip. Clip names are properties too: walk_clip, idle_clip.

function on_create(self)
    self.a = vec3(self.from_x or -4, 0, self.from_z or 0)
    self.b = vec3(self.to_x or 4, 0, self.to_z or 0)
    self.speed = self.speed or 1.2
    self.walk_clip = self.walk_clip or "Walk"
    self.idle_clip = self.idle_clip or ""
    self.going_to_b = true
    self.wait = 0
    local p = self.entity.position
    self.y = p.y
    self.entity.position = vec3(self.a.x, self.y, self.a.z)
    self.entity:play_animation(self.walk_clip, 0)
end

function on_update(self, dt)
    local target = self.going_to_b and self.b or self.a
    local pos = self.entity.position
    local flat = vec3(target.x - pos.x, 0, target.z - pos.z)
    local dist = flat:length()

    -- Stop and idle while the player is close (if there's an idle clip)
    local player = world.find("Player")
    local near = player and (player.position - pos):length() < 2.0
    if near and self.idle_clip ~= "" then
        self.entity:play_animation(self.idle_clip, 0.3)
        self.entity.animation_speed = 1
        self.entity:look_at(vec3(player.position.x, pos.y, player.position.z))
        return
    end

    if dist < 0.1 then
        self.going_to_b = not self.going_to_b -- turn around
        return
    end

    self.entity:play_animation(self.walk_clip, 0.3)
    local step = math.min(dist, self.speed * dt)
    local dir = flat:normalized()
    self.entity.position = vec3(pos.x + dir.x * step, self.y, pos.z + dir.z * step)
    self.entity:look_at(vec3(target.x, self.y, target.z))
end
