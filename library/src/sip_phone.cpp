#include "sip_phone.h"

#include "config_loader.h"
#include "log.h"
#include "sip_client.h"

#include <fcntl.h>
#include <unistd.h>

#include <chrono>
#include <future>
#include <memory>
#include <thread>
#include <utility>

namespace {

using namespace std::chrono_literals;

// A clean stop (QUIT: hang up, unregister) normally takes well under a second.
constexpr auto kQuitWait = 3s;
constexpr auto kStartWait = 10s;

bool make_pipe(int fds[2]) {
    if (::pipe(fds) != 0) return false;
    for (int i = 0; i < 2; ++i) {
        ::fcntl(fds[i], F_SETFD, FD_CLOEXEC);
#ifdef F_SETNOSIGPIPE
        // writing to a pipe nobody reads any more must fail with EPIPE, not kill the app
        ::fcntl(fds[i], F_SETNOSIGPIPE, 1);
#endif
    }
    return true;
}

void close_fd(int& fd) {
    if (fd >= 0) ::close(fd);
    fd = -1;
}

}  // namespace

struct sip_phone {
    // the caller's ends
    int command_write = -1;
    int event_read = -1;
    // the client's ends
    int command_read = -1;
    int event_write = -1;
    int stop_read = -1;
    int stop_write = -1;

    sip::client::Config config;  // handed to the client thread at start
    std::thread worker;
    std::future<void> finished;

    ~sip_phone() {
        close_fd(command_write);
        close_fd(event_read);
        close_fd(command_read);
        close_fd(event_write);
        close_fd(stop_read);
        close_fd(stop_write);
    }
};

extern "C" {

sip_phone* sip_phone_start(const char* config_path) {
    if (!config_path) return nullptr;
    logging::init_from_env();

    auto config = sip::client::load_config_file(config_path);
    if (!config) return nullptr;

    auto phone = std::make_unique<sip_phone>();
    phone->config = std::move(*config);
    int commands[2], events[2], stop[2];
    if (!make_pipe(commands) || !make_pipe(events) || !make_pipe(stop)) return nullptr;
    phone->command_read = commands[0];
    phone->command_write = commands[1];
    phone->event_read = events[0];
    phone->event_write = events[1];
    phone->stop_read = stop[0];
    phone->stop_write = stop[1];
    ::fcntl(phone->stop_write, F_SETFL, O_NONBLOCK);

    std::promise<bool> started;
    std::promise<void> finished;
    auto started_future = started.get_future();
    phone->finished = finished.get_future();
    sip_phone* const self = phone.get();

    // The client is created on its own thread: Sofia's event loop belongs to the
    // thread that runs it.
    phone->worker = std::thread([self, started = std::move(started),
                                 finished = std::move(finished)]() mutable {
        sip::client::SipClient client(std::move(self->config));
        started.set_value(client.valid());
        if (client.valid()) client.control(self->command_read, self->event_write, self->stop_read);
        // The client has gone: close its ends, so the reader sees end of file.
        // Only this thread touches them until sip_phone_stop has joined it.
        close_fd(self->event_write);
        close_fd(self->command_read);
        finished.set_value();
    });

    if (started_future.wait_for(kStartWait) != std::future_status::ready ||
        !started_future.get()) {
        SIP_LOG_ERROR("sip", "phone: the SIP client did not start");
        phone->worker.join();
        return nullptr;
    }
    return phone.release();
}

int sip_phone_command_fd(const sip_phone* phone) { return phone ? phone->command_write : -1; }

int sip_phone_event_fd(const sip_phone* phone) { return phone ? phone->event_read : -1; }

void sip_phone_stop(sip_phone* phone) {
    if (!phone) return;
    const char quit[] = "QUIT\n";
    if (::write(phone->command_write, quit, sizeof(quit) - 1) < 0) {
        // the client is already gone: nothing to tell it
    }
    if (phone->finished.wait_for(kQuitWait) != std::future_status::ready) {
        const char byte = 1;  // it did not leave by itself: the stop pipe ends the loop
        if (::write(phone->stop_write, &byte, 1) < 0) {
            // as above
        }
    }
    if (phone->worker.joinable()) phone->worker.join();
    delete phone;
}

}  // extern "C"
