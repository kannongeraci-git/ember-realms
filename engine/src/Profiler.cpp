#include "ember/Profiler.h"
#include "ember/Log.h"

#include <format>
#include <vector>

namespace ember {

namespace {
struct Entry {
    const char* name;
    double totalMs = 0.0;
};
std::vector<Entry> g_entries; // first-seen order, which is roughly frame order
std::size_t g_frames = 0;
} // namespace

void Profiler::Add(const char* name, double ms) {
    for (Entry& e : g_entries)
        if (e.name == name) { // string literals: pointer compare is enough and fast
            e.totalMs += ms;
            return;
        }
    g_entries.push_back({name, ms});
}

void Profiler::EndFrame() { ++g_frames; }

std::string Profiler::Summary() {
    if (g_frames == 0) return "no frames";
    std::string out = std::format("CPU ms/frame over {} frames:", g_frames);
    for (const Entry& e : g_entries) out += std::format(" | {} {:.2f}", e.name, e.totalMs / double(g_frames));
    return out;
}

void Profiler::Report() {
    EMBER_INFO("{}", Summary());
    g_entries.clear();
    g_frames = 0;
}

} // namespace ember
