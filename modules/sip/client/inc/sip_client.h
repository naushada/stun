// sip_client.h — minimal SIP user-agent client (REGISTER) over Sofia-SIP nua.

#pragma once

#include <memory>
#include <string>

namespace sip::client {

struct Config {
    std::string from;       // e.g. "sip:alice@example.com"
    std::string registrar;  // e.g. "sip:example.com"
    std::string contact;    // optional; empty = let Sofia-SIP choose (rport NATify)
    std::string local_url;  // UA local URL (e.g. "sip:alice@127.0.0.1:5090"); empty = default
};

struct SipClientImpl;  // opaque

class SipClient {
public:
    explicit SipClient(Config config);
    ~SipClient();
    SipClient(const SipClient&) = delete;
    SipClient& operator=(const SipClient&) = delete;

    bool valid() const;

    // Send REGISTER and run the event loop until a response arrives.
    // Returns true on a 2xx response.
    bool run();

    // Phase 3: send a MESSAGE with a text/plain body.
    bool message(const std::string& to, const std::string& body);

    // Phase 3: place a call (INVITE + ACK, then BYE). Returns true if the full
    // lifecycle completes with 2xx responses.
    bool call(const std::string& to);

private:
    bool invite(const std::string& to);
    bool bye();
    bool run_until(int expected_event);

    std::unique_ptr<SipClientImpl> impl_;
};

}  // namespace sip::client
