#include "ember/Transform.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/matrix_decompose.hpp>

namespace ember {

glm::mat4 Transform::Matrix() const {
    glm::mat4 m = glm::translate(glm::mat4(1.0f), position);
    m *= glm::mat4_cast(rotation);
    return glm::scale(m, scale);
}

Transform Transform::FromMatrix(const glm::mat4& m) {
    Transform t;
    glm::vec3 skew;
    glm::vec4 perspective;
    glm::decompose(m, t.scale, t.rotation, t.position, skew, perspective);
    return t;
}

Transform& Transform::Rotate(float radians, const glm::vec3& axis) {
    rotation = glm::normalize(rotation * glm::angleAxis(radians, glm::normalize(axis)));
    return *this;
}

Transform& Transform::SetEulerDegrees(const glm::vec3& pitchYawRoll) {
    rotation = glm::quat(glm::radians(pitchYawRoll));
    return *this;
}

} // namespace ember
