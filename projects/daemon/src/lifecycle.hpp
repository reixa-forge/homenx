#pragma once

#include <array>
#include <atomic>
#include <cstdint>

namespace switchu::daemon::lifecycle {

enum class Component : std::uint8_t {
    Daemon, HomeMenu, Application, Applet, Media, Count
};

enum class State : std::uint8_t {
    Unloaded, Loading, Active, Background, Suspended, Releasing
};

enum class Event : std::uint8_t {
    ComponentState, HomeForeground, HomeBackground, ApplicationStarted,
    ApplicationSuspended, ApplicationResumed, ApplicationExited,
    AppletLaunchRequested, AppletStarted, AppletReturned, Sleep, Wake,
    PrepareApplet, PrepareFailed, ResourceCheckpoint
};

struct Snapshot {
    std::array<State, static_cast<std::size_t>(Component::Count)> components{};
    bool homeForeground = false;
    bool applicationRunning = false;
    bool appletLaunchRequested = false;
    bool appletRunning = false;
    bool sleeping = false;
};

struct Record {
    std::uint64_t tick = 0;
    Event event = Event::ComponentState;
    Component component = Component::Daemon;
    State state = State::Unloaded;
    std::uint32_t detail = 0;
};

// Fixed-size, allocation-free state and event history for the daemon process.
// Callbacks and resource destruction intentionally remain owned by components.
class Manager {
public:
    static constexpr std::size_t Capacity = 128;

    Manager();
    bool transition(Component component, State state, std::uint64_t tick,
                    std::uint32_t detail = 0);
    void record(Event event, std::uint64_t tick, Component component,
                State state, std::uint32_t detail = 0);
    Snapshot snapshot() const;
    std::size_t copyHistory(Record* output, std::size_t capacity) const;

private:
    mutable std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
    Snapshot state_{};
    std::array<Record, Capacity> history_{};
    std::size_t head_ = 0;
    std::size_t count_ = 0;
};

Manager& manager();

} // namespace switchu::daemon::lifecycle
