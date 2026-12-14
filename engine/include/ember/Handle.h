#pragma once
// Generational handles: small, copyable references to resources owned by a pool.
//
// A Handle<T> is {index, generation}. When a slot is freed its generation is bumped,
// so any old handle to that slot becomes detectably stale instead of pointing at
// whatever gets loaded there next (the classic dangling-pointer bug).

#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <vector>

namespace ember {

template <typename T>
struct Handle {
    static constexpr std::uint32_t kInvalid = std::numeric_limits<std::uint32_t>::max();

    std::uint32_t index = kInvalid;
    std::uint32_t generation = 0;

    bool IsValid() const { return index != kInvalid; }
    explicit operator bool() const { return IsValid(); }
    bool operator==(const Handle&) const = default;
};

template <typename T>
class ResourcePool {
public:
    Handle<T> Add(std::unique_ptr<T> resource) {
        std::uint32_t index;
        if (!m_free.empty()) {
            index = m_free.back();
            m_free.pop_back();
        } else {
            index = static_cast<std::uint32_t>(m_slots.size());
            m_slots.push_back({});
        }
        m_slots[index].resource = std::move(resource);
        ++m_alive;
        return {index, m_slots[index].generation};
    }

    T* Get(Handle<T> h) {
        if (!Owns(h)) return nullptr;
        return m_slots[h.index].resource.get();
    }
    const T* Get(Handle<T> h) const {
        if (!Owns(h)) return nullptr;
        return m_slots[h.index].resource.get();
    }

    bool Remove(Handle<T> h) {
        if (!Owns(h)) return false;
        Slot& s = m_slots[h.index];
        s.resource.reset();
        ++s.generation; // invalidates every outstanding copy of this handle
        m_free.push_back(h.index);
        --m_alive;
        return true;
    }

    void Clear() {
        for (std::uint32_t i = 0; i < m_slots.size(); ++i)
            if (m_slots[i].resource) Remove({i, m_slots[i].generation});
    }

    std::size_t Count() const { return m_alive; }

private:
    struct Slot {
        std::unique_ptr<T> resource;
        std::uint32_t generation = 1;
    };

    bool Owns(Handle<T> h) const {
        return h.index < m_slots.size() && m_slots[h.index].generation == h.generation &&
               m_slots[h.index].resource != nullptr;
    }

    std::vector<Slot> m_slots;
    std::vector<std::uint32_t> m_free;
    std::size_t m_alive = 0;
};

} // namespace ember

template <typename T>
struct std::hash<ember::Handle<T>> {
    std::size_t operator()(const ember::Handle<T>& h) const noexcept {
        return (std::size_t(h.generation) << 32) ^ h.index;
    }
};
