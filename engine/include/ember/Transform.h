#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace ember {

// Position / rotation / scale. Rotation is a quaternion (no gimbal lock, interpolates cleanly).
struct Transform {
    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f}; // identity (w, x, y, z)
    glm::vec3 scale{1.0f};

    // Local matrix = T * R * S (scale first, then rotate, then move).
    glm::mat4 Matrix() const;

    // Builds a Transform from any affine matrix (used for glTF nodes given as matrices).
    static Transform FromMatrix(const glm::mat4& m);

    // Helpers
    Transform& Rotate(float radians, const glm::vec3& axis); // rotate in local space
    Transform& SetEulerDegrees(const glm::vec3& pitchYawRoll);
    glm::vec3 Forward() const { return rotation * glm::vec3(0, 0, -1); }
    glm::vec3 Right() const { return rotation * glm::vec3(1, 0, 0); }
    glm::vec3 Up() const { return rotation * glm::vec3(0, 1, 0); }
};

} // namespace ember
