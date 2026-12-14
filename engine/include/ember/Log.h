#pragma once
// Minimal leveled logger built on std::format.
//   EMBER_INFO("Loaded {} meshes in {:.2f} ms", count, ms);

#include <format>
#include <functional>
#include <string>
#include <string_view>

namespace ember {

enum class LogLevel { Trace, Info, Warn, Error };

void LogWrite(LogLevel level, std::string_view message);
void SetLogLevel(LogLevel minimum);

// Also append every line (no colour codes) to a file, e.g. a log next to the game for bug reports.
// Pass an empty path to stop. The file is truncated when opened.
void SetLogFile(const std::string& path);

// Receives every log line as well (the editor's Console panel uses this). Pass {} to remove.
void SetLogListener(std::function<void(LogLevel, std::string_view)> listener);

template <typename... Args>
void Log(LogLevel level, std::format_string<Args...> fmt, Args&&... args) {
    LogWrite(level, std::format(fmt, std::forward<Args>(args)...));
}

} // namespace ember

#define EMBER_TRACE(...) ::ember::Log(::ember::LogLevel::Trace, __VA_ARGS__)
#define EMBER_INFO(...)  ::ember::Log(::ember::LogLevel::Info,  __VA_ARGS__)
#define EMBER_WARN(...)  ::ember::Log(::ember::LogLevel::Warn,  __VA_ARGS__)
#define EMBER_ERROR(...) ::ember::Log(::ember::LogLevel::Error, __VA_ARGS__)
