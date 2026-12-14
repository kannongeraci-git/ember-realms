#include "ember/Audio.h"
#include "ember/FileSystem.h"
#include "ember/Log.h"

#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_ENCODING      // we only play sounds
#define MA_NO_GENERATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include <miniaudio.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <cstring>
#include <list>
#include <string>
#include <vector>

namespace ember {

namespace {

// --- A miniaudio VFS that reads through Ember's virtual file system --------------------
// miniaudio asks for files by path; we hand it an in-memory copy (from disk or the .exe).
struct MemoryFile {
    std::vector<std::uint8_t> bytes;
    std::size_t cursor = 0;
};

ma_result VfsOpen(ma_vfs*, const char* path, ma_uint32 mode, ma_vfs_file* file) {
    if (mode & MA_OPEN_MODE_WRITE) return MA_ACCESS_DENIED;
    auto bytes = fs::ReadBytes(path);
    if (!bytes) return MA_DOES_NOT_EXIST;
    *file = new MemoryFile{std::move(*bytes), 0};
    return MA_SUCCESS;
}
ma_result VfsOpenW(ma_vfs*, const wchar_t*, ma_uint32, ma_vfs_file*) { return MA_NOT_IMPLEMENTED; }
ma_result VfsClose(ma_vfs*, ma_vfs_file file) {
    delete static_cast<MemoryFile*>(file);
    return MA_SUCCESS;
}
ma_result VfsRead(ma_vfs*, ma_vfs_file file, void* dst, size_t size, size_t* read) {
    auto* f = static_cast<MemoryFile*>(file);
    const size_t n = std::min(size, f->bytes.size() - f->cursor);
    std::memcpy(dst, f->bytes.data() + f->cursor, n);
    f->cursor += n;
    if (read) *read = n;
    return n == 0 && size > 0 ? MA_AT_END : MA_SUCCESS;
}
ma_result VfsWrite(ma_vfs*, ma_vfs_file, const void*, size_t, size_t*) { return MA_ACCESS_DENIED; }
ma_result VfsSeek(ma_vfs*, ma_vfs_file file, ma_int64 offset, ma_seek_origin origin) {
    auto* f = static_cast<MemoryFile*>(file);
    ma_int64 base = origin == ma_seek_origin_start ? 0 : origin == ma_seek_origin_current ? ma_int64(f->cursor) : ma_int64(f->bytes.size());
    const ma_int64 pos = base + offset;
    if (pos < 0 || pos > ma_int64(f->bytes.size())) return MA_BAD_SEEK;
    f->cursor = size_t(pos);
    return MA_SUCCESS;
}
ma_result VfsTell(ma_vfs*, ma_vfs_file file, ma_int64* cursor) {
    *cursor = ma_int64(static_cast<MemoryFile*>(file)->cursor);
    return MA_SUCCESS;
}
ma_result VfsInfo(ma_vfs*, ma_vfs_file file, ma_file_info* info) {
    info->sizeInBytes = static_cast<MemoryFile*>(file)->bytes.size();
    return MA_SUCCESS;
}

struct State {
    ma_vfs_callbacks vfs{VfsOpen, VfsOpenW, VfsClose, VfsRead, VfsWrite, VfsSeek, VfsTell, VfsInfo};
    ma_engine engine{};
    bool ready = false;
    std::list<ma_sound> oneShots; // std::list: sounds must not move in memory while playing
};
State* g = nullptr;

void ApplyCommon(ma_sound& s, float volume, float pitch) {
    ma_sound_set_volume(&s, volume);
    ma_sound_set_pitch(&s, pitch);
}

} // namespace

bool Audio::Init() {
    if (g) return g->ready;
    g = new State();
    ma_engine_config cfg = ma_engine_config_init();
    cfg.pResourceManagerVFS = &g->vfs;
    const ma_result r = ma_engine_init(&cfg, &g->engine);
    if (r != MA_SUCCESS) {
        EMBER_WARN("Audio unavailable ({}); continuing without sound", ma_result_description(r));
        return false;
    }
    g->ready = true;

    // Say exactly which backend and output device we got, so "no sound" can be diagnosed from the log.
    ma_device* device = ma_engine_get_device(&g->engine);
    char name[256] = "unknown";
    if (device) ma_device_get_name(device, ma_device_type_playback, name, sizeof(name), nullptr);
    const ma_backend backend = device && device->pContext ? device->pContext->backend : ma_backend_null;
    EMBER_INFO("Audio ready: {} via {} on \"{}\" ({} Hz, {} channels, device {})", "miniaudio",
               ma_get_backend_name(backend), name, ma_engine_get_sample_rate(&g->engine), ma_engine_get_channels(&g->engine),
               device && ma_device_get_state(device) == ma_device_state_started ? "running" : "NOT running");
    if (backend == ma_backend_null)
        EMBER_WARN("Audio: no real output device found; using the silent 'null' backend");
    return true;
}

void Audio::Shutdown() {
    if (!g) return;
    if (g->ready) {
        for (auto& s : g->oneShots) ma_sound_uninit(&s);
        g->oneShots.clear();
        ma_engine_uninit(&g->engine);
    }
    delete g;
    g = nullptr;
}

bool Audio::Available() { return g && g->ready; }

void Audio::Play(std::string_view clip, float volume, float pitch) {
    if (!Available()) return;
    auto& s = g->oneShots.emplace_back();
    // DECODE: decode the whole file once; the resource manager then shares that data.
    if (ma_result r = ma_sound_init_from_file(&g->engine, std::string(clip).c_str(), MA_SOUND_FLAG_DECODE, nullptr, nullptr, &s);
        r != MA_SUCCESS) {
        g->oneShots.pop_back();
        EMBER_WARN("Audio: could not play {}: {}", clip, ma_result_description(r));
        return;
    }
    ma_sound_set_spatialization_enabled(&s, MA_FALSE);
    ApplyCommon(s, volume, pitch);
    ma_sound_start(&s);
}

void Audio::PlayAt(std::string_view clip, glm::vec3 p, float volume, float pitch) {
    if (!Available()) return;
    auto& s = g->oneShots.emplace_back();
    if (ma_result r = ma_sound_init_from_file(&g->engine, std::string(clip).c_str(), MA_SOUND_FLAG_DECODE, nullptr, nullptr, &s);
        r != MA_SUCCESS) {
        g->oneShots.pop_back();
        EMBER_WARN("Audio: could not play {}: {}", clip, ma_result_description(r));
        return;
    }
    ma_sound_set_position(&s, p.x, p.y, p.z);
    ma_sound_set_min_distance(&s, 1.5f);
    ma_sound_set_max_distance(&s, 50.0f);
    ApplyCommon(s, volume, pitch);
    ma_sound_start(&s);
}

void Audio::SetListener(glm::vec3 p, glm::vec3 f, glm::vec3 up) {
    if (!Available()) return;
    ma_engine_listener_set_position(&g->engine, 0, p.x, p.y, p.z);
    ma_engine_listener_set_direction(&g->engine, 0, f.x, f.y, f.z);
    ma_engine_listener_set_world_up(&g->engine, 0, up.x, up.y, up.z);
}

void Audio::SetMasterVolume(float v) {
    if (Available()) ma_engine_set_volume(&g->engine, std::clamp(v, 0.0f, 4.0f));
}
float Audio::MasterVolume() { return Available() ? ma_engine_get_volume(&g->engine) : 0.0f; }

void Audio::Update() {
    if (!Available()) return;
    for (auto it = g->oneShots.begin(); it != g->oneShots.end();) {
        if (ma_sound_at_end(&*it)) {
            ma_sound_uninit(&*it);
            it = g->oneShots.erase(it);
        } else {
            ++it;
        }
    }
}

void Audio::Diagnose() {
    if (!g || !g->ready) {
        EMBER_WARN("Audio test: audio is not available (see the 'Audio' line at startup)");
        return;
    }
    ma_device* device = ma_engine_get_device(&g->engine);
    EMBER_INFO("Audio test: device {}, master volume {:.2f}, {} one-shot voice(s) playing; playing a chime now",
               device && ma_device_get_state(device) == ma_device_state_started ? "running" : "NOT running",
               ma_engine_get_volume(&g->engine), g->oneShots.size());
    Play("assets/audio/chime.wav", 1.0f);
}

AudioStats Audio::Stats() {
    AudioStats s;
    s.available = Available();
    if (s.available) s.voices = unsigned(g->oneShots.size());
    return s;
}

void Audio::StartSource(AudioSourceComponent& src, glm::vec3 p) {
    src.started = true;
    if (!Available() || src.clip.empty()) return;
    auto* sound = new ma_sound();
    if (ma_result r = ma_sound_init_from_file(&g->engine, src.clip.c_str(), MA_SOUND_FLAG_DECODE, nullptr, nullptr, sound);
        r != MA_SUCCESS) {
        EMBER_WARN("Audio: could not play {}: {}", src.clip, ma_result_description(r));
        delete sound;
        return;
    }
    EMBER_INFO("Audio: playing {} ({}{}, volume {:.2f})", src.clip, src.loop ? "looping, " : "", src.spatial ? "3D" : "2D", src.volume);
    ma_sound_set_looping(sound, src.loop ? MA_TRUE : MA_FALSE);
    ma_sound_set_spatialization_enabled(sound, src.spatial ? MA_TRUE : MA_FALSE);
    ma_sound_set_min_distance(sound, src.minDistance);
    ma_sound_set_max_distance(sound, src.maxDistance);
    ma_sound_set_position(sound, p.x, p.y, p.z);
    ApplyCommon(*sound, src.volume, src.pitch);
    ma_sound_start(sound);
    // The deleter runs when the component goes away (entity destroyed, scene cleared).
    src.internal = std::shared_ptr<void>(sound, [](void* s) {
        if (Available()) ma_sound_uninit(static_cast<ma_sound*>(s));
        delete static_cast<ma_sound*>(s);
    });
}

void Audio::UpdateSource(AudioSourceComponent& src, glm::vec3 p) {
    if (!Available() || !src.internal) return;
    auto* sound = static_cast<ma_sound*>(src.internal.get());
    ma_sound_set_position(sound, p.x, p.y, p.z);
    ma_sound_set_volume(sound, src.volume);
}

} // namespace ember
