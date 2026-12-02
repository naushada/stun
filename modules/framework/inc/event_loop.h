// event_loop.h — a small event loop over libevent: datagram read-notification
// events and periodic timers. Hides the event backend (epoll/kqueue/select/…)
// and platform details from the rest of the code.

#pragma once

#include <chrono>
#include <functional>
#include <memory>

struct event_base;  // libevent (global namespace)

namespace framework {

class EventLoop {
public:
    EventLoop();
    ~EventLoop();
    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    // Register a persistent read event on `fd`; `callback` is invoked with the
    // file descriptor each time it becomes readable. Replaces any prior event
    // for the same fd.
    void add_read(int fd, std::function<void(int)> callback);

    // Remove the read event for `fd` (safe to call when none is registered).
    void remove_read(int fd);

    // Register a periodic timer; `callback` fires every `interval`. Returns a
    // non-zero handle to pass to remove_timer() to cancel it.
    int add_timer(std::chrono::milliseconds interval, std::function<void()> callback);

    // Cancel a timer previously added with add_timer(). No-op for unknown handles.
    void remove_timer(int handle);

    // Run the loop until stop() is called (or, when `install_signal_handlers`
    // is true, SIGINT/SIGTERM is received). Worker-thread loops should pass
    // false: libevent signal events are process-global.
    void run(bool install_signal_handlers = true);

    // Run the loop for at most `timeout`, then return. A callback may call
    // stop() to return earlier.
    void run_for(std::chrono::milliseconds timeout);

    // Request the running loop to stop.
    void stop();

    // The underlying libevent base, for bufferevent/evconnlistener users.
    struct event_base* base();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace framework
