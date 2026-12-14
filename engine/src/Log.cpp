#include "ember/Log.h"

#include <chrono>
#include <cstdio>
#include <mutex>

namespace ember {

namespace {
LogLevel g_minLevel = LogLevel::Trace;
std::mutex g_mutex;
std::function<void(LogLevel, std::string_view)> g_listener;
std::FILE* g_file = nullptr;

const char* LevelTag(LogLevel level) {
    switch (level) {
        case LogLevel::Trace: return "TRACE";
        case LogLevel::Info:  return "INFO ";
        case LogLevel::Warn:  return "WARN ";
        case LogLevel::Error: return "ERROR";
    }
    return "?????";
}

// ANSI colours; modern Windows Terminal and VS Code terminals support these.
const char* LevelColour(LogLevel level) {
    switch (level) {
        case LogLevel::Trace: return "\x1b[90m";
        case LogLevel::Info:  return "\x1b[32m";
        case LogLevel::Warn:  return "\x1b[33m";
        case LogLevel::Error: return "\x1b[31m";
    }
    return "";
}
} // namespace

void SetLogLevel(LogLevel minimum) { g_minLevel = minimum; }

void SetLogFile(const std::string& path) {
    std::lock_guard lock(g_mutex);
    if (g_file) std::fclose(g_file);
    g_file = path.empty() ? nullptr : std::fopen(path.c_str(), "w");
}

void SetLogListener(std::function<void(LogLevel, std::string_view)> listener) {
    std::lock_guard lock(g_mutex);
    g_listener = std::move(listener);
}

void LogWrite(LogLevel level, std::string_view message) {
    if (level < g_minLevel) return;

    using namespace std::chrono;
    static const auto start = steady_clock::now();
    const double seconds = duration<double>(steady_clock::now() - start).count();

    std::lock_guard lock(g_mutex);
    std::FILE* out = level >= LogLevel::Warn ? stderr : stdout;
    std::fprintf(out, "%s[%8.3f] %s\x1b[0m %.*s\n", LevelColour(level), seconds, LevelTag(level),
                 static_cast<int>(message.size()), message.data());
    std::fflush(out);
    if (g_file) {
        std::fprintf(g_file, "[%8.3f] %s %.*s\n", seconds, LevelTag(level), static_cast<int>(message.size()), message.data());
        std::fflush(g_file);
    }
    if (g_listener && level >= LogLevel::Info) g_listener(level, message);
}

} // namespace ember
