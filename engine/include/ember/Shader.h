#pragma once

#include <glm/glm.hpp>

#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

namespace ember {

// A linked GLSL program (vertex + fragment). Uniform locations are cached.
class Shader {
public:
    // Paths go through the virtual file system (disk first, then embedded files).
    static std::unique_ptr<Shader> FromFiles(std::string_view vertexPath, std::string_view fragmentPath);
    static std::unique_ptr<Shader> FromSource(std::string_view vertexSrc, std::string_view fragmentSrc,
                                              std::string debugName = "inline");
    ~Shader();

    Shader(const Shader&) = delete;
    Shader& operator=(const Shader&) = delete;
    Shader(Shader&& other) noexcept;
    Shader& operator=(Shader&& other) noexcept; // used by hot reload

    void Bind() const;

    void Set(const std::string& name, int value);
    void Set(const std::string& name, float value);
    void Set(const std::string& name, const glm::vec2& value);
    void Set(const std::string& name, const glm::vec3& value);
    void Set(const std::string& name, const glm::vec4& value);
    void Set(const std::string& name, const glm::mat3& value);
    void Set(const std::string& name, const glm::mat4& value);

    bool HasUniform(const std::string& name);
    unsigned int Id() const { return m_program; }
    const std::string& Name() const { return m_name; }

private:
    Shader(unsigned int program, std::string name) : m_program(program), m_name(std::move(name)) {}
    int Location(const std::string& name);

    unsigned int m_program = 0;
    std::string m_name;
    std::unordered_map<std::string, int> m_locations;
};

} // namespace ember
