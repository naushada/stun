// bridge.h — a small client of web-bridge on this machine (modules/web): the event
// stream (GET /events), the list (GET /peers) and the commands (POST /command).
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace oled {

class Bridge {
public:
    // `token` goes in X-Token when not empty.
    Bridge(int port, std::string token) : port_(port), token_(std::move(token)) {}
    ~Bridge() { close_stream(); }

    // Opens the event stream. False if the bridge is not there.
    bool open_stream();
    void close_stream();
    int stream_fd() const { return fd_; }
    // The lines that came on the stream ("data: ..." frames, without the prefix). `lost` is
    // set when the stream ended; the lines read before that are still returned.
    std::vector<std::string> read_lines(bool& lost);

    // The body of GET /peers, or "" if it cannot be had.
    std::string peers();
    // POST /command. True for a 2xx answer.
    bool command(const std::string& line);

private:
    int port_;
    std::string token_;
    int fd_ = -1;
    std::string buffer_;
    bool headers_done_ = false;

    int connect_to() const;
    std::string request(const std::string& method, const std::string& path, const std::string& body, int& status);
};

}  // namespace oled
