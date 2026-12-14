#include "ember/Shader.h"
#include "ember/FileSystem.h"
#include "ember/Log.h"

#include <glad/gl.h>
#include <glm/gtc/type_ptr.hpp>

#include <vector>

namespace ember {

namespace {

GLuint Compile(GLenum stage, std::string_view source, const std::string& name) {
    GLuint shader = glCreateShader(stage);
    const char* src = source.data();
    const GLint len = static_cast<GLint>(source.size());
    glShaderSource(shader, 1, &src, &len);
    glCompileShader(shader);

    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        GLint logLen = 0;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &logLen);
        std::vector<char> log(std::max(logLen, 1));
        glGetShaderInfoLog(shader, logLen, nullptr, log.data());
        EMBER_ERROR("{} shader '{}' failed to compile:\n{}",
                    stage == GL_VERTEX_SHADER ? "Vertex" : "Fragment", name, log.data());
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

} // namespace

std::unique_ptr<Shader> Shader::FromFiles(std::string_view vertexPath, std::string_view fragmentPath) {
    auto vs = fs::ReadText(vertexPath);
    auto fsrc = fs::ReadText(fragmentPath);
    if (!vs || !fsrc) return nullptr;
    return FromSource(*vs, *fsrc, std::string(vertexPath));
}

std::unique_ptr<Shader> Shader::FromSource(std::string_view vertexSrc, std::string_view fragmentSrc,
                                           std::string debugName) {
    GLuint vs = Compile(GL_VERTEX_SHADER, vertexSrc, debugName);
    GLuint fs = Compile(GL_FRAGMENT_SHADER, fragmentSrc, debugName);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return nullptr;
    }

    GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint ok = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        GLint logLen = 0;
        glGetProgramiv(program, GL_INFO_LOG_LENGTH, &logLen);
        std::vector<char> log(std::max(logLen, 1));
        glGetProgramInfoLog(program, logLen, nullptr, log.data());
        EMBER_ERROR("Shader '{}' failed to link:\n{}", debugName, log.data());
        glDeleteProgram(program);
        return nullptr;
    }

    EMBER_TRACE("Shader '{}' compiled", debugName);
    return std::unique_ptr<Shader>(new Shader(program, std::move(debugName)));
}

Shader::~Shader() {
    if (m_program) glDeleteProgram(m_program);
}

Shader::Shader(Shader&& other) noexcept
    : m_program(other.m_program), m_name(std::move(other.m_name)), m_locations(std::move(other.m_locations)) {
    other.m_program = 0;
}

Shader& Shader::operator=(Shader&& other) noexcept {
    if (this != &other) {
        if (m_program) glDeleteProgram(m_program);
        m_program = other.m_program;
        m_name = std::move(other.m_name);
        m_locations = std::move(other.m_locations);
        other.m_program = 0;
    }
    return *this;
}

bool Shader::HasUniform(const std::string& name) {
    if (auto it = m_locations.find(name); it != m_locations.end()) return it->second >= 0;
    return glGetUniformLocation(m_program, name.c_str()) >= 0;
}

void Shader::Bind() const { glUseProgram(m_program); }

int Shader::Location(const std::string& name) {
    if (auto it = m_locations.find(name); it != m_locations.end()) return it->second;
    const int loc = glGetUniformLocation(m_program, name.c_str());
    if (loc < 0) EMBER_WARN("Shader '{}': uniform '{}' not found (unused or misspelled)", m_name, name);
    m_locations[name] = loc;
    return loc;
}

void Shader::Set(const std::string& n, int v) { glUniform1i(Location(n), v); }
void Shader::Set(const std::string& n, float v) { glUniform1f(Location(n), v); }
void Shader::Set(const std::string& n, const glm::vec2& v) { glUniform2fv(Location(n), 1, glm::value_ptr(v)); }
void Shader::Set(const std::string& n, const glm::vec3& v) { glUniform3fv(Location(n), 1, glm::value_ptr(v)); }
void Shader::Set(const std::string& n, const glm::vec4& v) { glUniform4fv(Location(n), 1, glm::value_ptr(v)); }
void Shader::Set(const std::string& n, const glm::mat3& v) {
    glUniformMatrix3fv(Location(n), 1, GL_FALSE, glm::value_ptr(v));
}
void Shader::Set(const std::string& n, const glm::mat4& v) {
    glUniformMatrix4fv(Location(n), 1, GL_FALSE, glm::value_ptr(v));
}

} // namespace ember
