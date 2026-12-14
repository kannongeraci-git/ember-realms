#pragma once
// Tiny CPU profiler: named scopes, averaged over a window of frames.
//
//   void Physics() { EMBER_PROFILE_SCOPE("Physics"); ... }
//   Profiler::Report();  // logs average ms per scope since the last report
//
// It measures CPU time only. Built with -DEMBER_TRACY=ON, every scope is also a Tracy zone and every
// frame a Tracy frame, so the Tracy profiler app can show the whole timeline live.

#include <chrono>
#include <string>

namespace ember {

class Profiler {
public:
    static void Add(const char* name, double milliseconds);
    static void EndFrame();      // called by Application once per frame
    static void Report();        // logs averages since the last Report() and resets
    static std::string Summary(); // same text, without logging or resetting
};

class ProfileScope {
public:
    explicit ProfileScope(const char* name) : m_name(name), m_start(std::chrono::steady_clock::now()) {}
    ~ProfileScope() {
        Profiler::Add(m_name,
                      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - m_start).count());
    }
    ProfileScope(const ProfileScope&) = delete;
    ProfileScope& operator=(const ProfileScope&) = delete;

private:
    const char* m_name;
    std::chrono::steady_clock::time_point m_start;
};

} // namespace ember

#define EMBER_PROFILE_CAT2(a, b) a##b
#define EMBER_PROFILE_CAT(a, b) EMBER_PROFILE_CAT2(a, b)
#ifdef EMBER_TRACY
#include <tracy/Tracy.hpp>
#define EMBER_PROFILE_SCOPE(name) \
    ZoneScopedN(name);            \
    ::ember::ProfileScope EMBER_PROFILE_CAT(_emberProfile, __LINE__)(name)
#define EMBER_FRAME_MARK() FrameMark
#else
#define EMBER_PROFILE_SCOPE(name) ::ember::ProfileScope EMBER_PROFILE_CAT(_emberProfile, __LINE__)(name)
#define EMBER_FRAME_MARK() ((void)0)
#endif
