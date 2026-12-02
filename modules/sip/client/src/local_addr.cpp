#include "local_addr.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace sip::client {

std::optional<std::string> interface_ipv4(const std::string& name) {
    ifaddrs* ifs = nullptr;
    if (getifaddrs(&ifs) != 0) return std::nullopt;

    std::optional<std::string> result;
    for (const ifaddrs* p = ifs; p != nullptr && !result; p = p->ifa_next) {
        if (p->ifa_addr == nullptr || p->ifa_addr->sa_family != AF_INET) continue;
        if (name != p->ifa_name) continue;
        const auto* in = reinterpret_cast<const sockaddr_in*>(p->ifa_addr);
        char buf[INET_ADDRSTRLEN];
        if (inet_ntop(AF_INET, &in->sin_addr, buf, sizeof(buf)) != nullptr)
            result = std::string(buf);
    }
    freeifaddrs(ifs);
    return result;
}

std::optional<std::string> local_address_for(const std::string& host,
                                             const std::string& port) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || res == nullptr)
        return std::nullopt;

    std::optional<std::string> result;
    for (const addrinfo* ai = res; ai != nullptr && !result; ai = ai->ai_next) {
        if (ai->ai_family != AF_INET) continue;
        const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) continue;
        if (::connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) {
            sockaddr_in local{};
            socklen_t len = sizeof(local);
            if (getsockname(fd, reinterpret_cast<sockaddr*>(&local), &len) == 0) {
                char buf[INET_ADDRSTRLEN];
                if (inet_ntop(AF_INET, &local.sin_addr, buf, sizeof(buf)) != nullptr)
                    result = std::string(buf);
            }
        }
        ::close(fd);
    }
    freeaddrinfo(res);
    return result;
}

}  // namespace sip::client
