#pragma once
// Audio, powered by miniaudio. WAV, MP3 and FLAC; files load through the virtual file
// system (disk or baked into the .exe) and are decoded once and cached.
//
//   Audio::Play("assets/audio/jump.wav");                    // 2D one-shot (UI, the player)
//   Audio::PlayAt("assets/audio/thud.wav", hitPoint, 0.8f);  // 3D one-shot, quieter with distance
//
//   Entity fire = world.CreateEntity("Fire");
//   fire.Add<AudioSourceComponent>("assets/audio/fire_loop.wav", 1.0f, true); // looping 3D emitter
//
// The listener follows the primary camera automatically (World::Update).
// If the machine has no audio device, everything here quietly does nothing.

#include <glm/glm.hpp>

#include <memory>
#include <string>
#include <string_view>

namespace ember {

struct AudioSourceComponent {
    AudioSourceComponent() = default;
    AudioSourceComponent(std::string clipPath, float vol = 1.0f, bool looping = false)
        : clip(std::move(clipPath)), volume(vol), loop(looping) {}

    std::string clip;            // asset path
    float volume = 1.0f;
    bool loop = false;
    bool spatial = true;         // 3D: positioned at the entity, attenuated by distance
    bool playOnStart = true;
    float pitch = 1.0f;
    float minDistance = 1.5f;    // full volume inside this radius
    float maxDistance = 40.0f;   // stops getting quieter beyond this

    bool started = false;           // set once the engine has tried to start it
    std::shared_ptr<void> internal; // the playing miniaudio sound
};

struct AudioStats {
    unsigned voices = 0;  // sounds currently playing
    bool available = false;
};

class Audio {
public:
    static bool Init();   // called by Application
    static void Shutdown();
    static bool Available();

    static void Play(std::string_view clip, float volume = 1.0f, float pitch = 1.0f);
    static void PlayAt(std::string_view clip, glm::vec3 position, float volume = 1.0f, float pitch = 1.0f);

    static void SetListener(glm::vec3 position, glm::vec3 forward, glm::vec3 up = {0, 1, 0});
    static void SetMasterVolume(float volume);
    static float MasterVolume();

    static void Update(); // frees finished one-shots (called by World::Update)
    static void Diagnose(); // logs the device state and plays a test chime
    static AudioStats Stats();

    // Internal (World): start / move / stop an AudioSourceComponent's sound.
    static void StartSource(AudioSourceComponent& source, glm::vec3 position);
    static void UpdateSource(AudioSourceComponent& source, glm::vec3 position);
};

} // namespace ember
