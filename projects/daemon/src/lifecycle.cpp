#include "lifecycle.hpp"

namespace switchu::daemon::lifecycle {
namespace {
class Guard {
public:
    explicit Guard(std::atomic_flag& flag) : flag_(flag) {
        while (flag_.test_and_set(std::memory_order_acquire)) {}
    }
    ~Guard() { flag_.clear(std::memory_order_release); }
private:
    std::atomic_flag& flag_;
};
}

Manager::Manager() {
    state_.components.fill(State::Unloaded);
    state_.components[static_cast<std::size_t>(Component::Daemon)] = State::Loading;
}

void Manager::record(Event event, std::uint64_t tick, Component component,
                     State state, std::uint32_t detail) {
    Guard guard(lock_);
    switch (event) {
        case Event::HomeForeground: state_.homeForeground = true; break;
        case Event::HomeBackground: state_.homeForeground = false; break;
        case Event::AppletLaunchRequested:
            state_.appletLaunchRequested = true;
            state_.components[static_cast<std::size_t>(Component::Applet)] = State::Loading;
            break;
        case Event::AppletStarted:
            state_.appletLaunchRequested = false;
            state_.appletRunning = true;
            state_.components[static_cast<std::size_t>(Component::Applet)] = State::Active;
            break;
        case Event::AppletReturned:
            state_.appletLaunchRequested = false;
            state_.appletRunning = false;
            state_.components[static_cast<std::size_t>(Component::Applet)] = State::Unloaded;
            break;
        case Event::Sleep: state_.sleeping = true; break;
        case Event::Wake: state_.sleeping = false; break;
        default: break;
    }
    history_[head_] = {tick, event, component, state, detail};
    head_ = (head_ + 1) % Capacity;
    if (count_ < Capacity) ++count_;
}

bool Manager::transition(Component component, State state, std::uint64_t tick,
                         std::uint32_t detail) {
    const auto index = static_cast<std::size_t>(component);
    if (index >= state_.components.size()) return false;
    Guard guard(lock_);
    if (state_.components[index] == state) return false;
    state_.components[index] = state;
    if (component == Component::Application)
        state_.applicationRunning = state == State::Active || state == State::Background ||
                                    state == State::Suspended || state == State::Releasing;
    history_[head_] = {tick, Event::ComponentState, component, state, detail};
    head_ = (head_ + 1) % Capacity;
    if (count_ < Capacity) ++count_;
    return true;
}

Snapshot Manager::snapshot() const {
    Guard guard(lock_);
    return state_;
}

std::size_t Manager::copyHistory(Record* output, std::size_t capacity) const {
    if (!output || !capacity) return 0;
    Guard guard(lock_);
    const std::size_t amount = count_ < capacity ? count_ : capacity;
    const std::size_t start = (head_ + Capacity - amount) % Capacity;
    for (std::size_t i = 0; i < amount; ++i)
        output[i] = history_[(start + i) % Capacity];
    return amount;
}

Manager& manager() {
    static Manager value;
    return value;
}
} // namespace switchu::daemon::lifecycle
