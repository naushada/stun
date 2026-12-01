#include "sip_client.h"

#include "sdp.h"
#include "sip_media.h"
#include "stun_client.h"

#include "log.h"

#include <sofia-sip/nua.h>
#include <sofia-sip/nua_tag.h>
#include <sofia-sip/sip.h>
#include <sofia-sip/sip_protos.h>
#include <sofia-sip/sip_status.h>
#include <sofia-sip/sip_tag.h>
#include <sofia-sip/su.h>
#include <sofia-sip/su_alloc.h>
#include <sofia-sip/su_wait.h>
#include <sofia-sip/url.h>

#include <utility>

namespace sip::client {

struct SipClientImpl {
    Config config;
    su_home_t home[1];
    url_t* url = nullptr;
    su_root_t* root = nullptr;
    nua_t* nua = nullptr;
    nua_handle_t* handle = nullptr;
    int expected_event = 0;
    int status = 0;
    bool done = false;
    std::string answer_sdp;  // SDP answer captured from the INVITE 200 OK
};

namespace {

void callback(nua_event_t event, int status, char const* /*phrase*/, nua_t* /*nua*/,
              nua_magic_t* magic, nua_handle_t* nh, nua_hmagic_t* /*hmagic*/,
              sip_t const* sip_msg, tagi_t /*tags*/[]) {
    auto* impl = static_cast<SipClientImpl*>(magic);

    if (event == nua_i_message) {
        // Incoming MESSAGE: respond 200 OK.
        if (nh) nua_respond(nh, SIP_200_OK, TAG_NULL());
    } else if (event == impl->expected_event) {
        impl->status = status;
        impl->done = true;
        if (event == nua_r_invite && status >= 200 && status < 300 && nh) {
            nua_ack(nh, TAG_NULL());
            // Capture the SDP answer body from the 200 OK.
            if (sip_msg && sip_msg->sip_payload) {
                impl->answer_sdp.assign(sip_msg->sip_payload->pl_data,
                                        sip_msg->sip_payload->pl_len);
            }
        }
        su_root_break(impl->root);
    } else if (event == nua_r_shutdown) {
        su_root_break(impl->root);
    }
}

}  // namespace

SipClient::SipClient(Config config) : impl_(std::make_unique<SipClientImpl>()) {
    impl_->config = std::move(config);
    su_home_init(impl_->home);
    impl_->root = su_root_create(nullptr);
    if (!impl_->root) return;

    // Bind the UA to a concrete local URL (avoids wildcard *:5060 and the
    // automatic outbound/NAT detection that comes with it).
    if (!impl_->config.local_url.empty())
        impl_->url = url_make(impl_->home, impl_->config.local_url.c_str());

    if (impl_->url)
        impl_->nua = nua_create(impl_->root, callback,
                                reinterpret_cast<nua_magic_t*>(impl_.get()),
                                NUTAG_URL(impl_->url),
                                NUTAG_MEDIA_ENABLE(0),
                                NUTAG_OUTBOUND("natify use_rport options_keepalive no_validate"),
                                TAG_NULL());
    else
        impl_->nua = nua_create(impl_->root, callback,
                                reinterpret_cast<nua_magic_t*>(impl_.get()),
                                NUTAG_MEDIA_ENABLE(0),
                                NUTAG_OUTBOUND("natify use_rport options_keepalive no_validate"),
                                TAG_NULL());
}

SipClient::~SipClient() {
    if (impl_->handle) {
        nua_handle_destroy(impl_->handle);
        impl_->handle = nullptr;
    }
    if (impl_->nua) {
        nua_shutdown(impl_->nua);
        su_root_run(impl_->root);  // process nua_r_shutdown
        nua_destroy(impl_->nua);
        impl_->nua = nullptr;
    }
    if (impl_->root) {
        su_root_destroy(impl_->root);
        impl_->root = nullptr;
    }
    su_home_deinit(impl_->home);
}

bool SipClient::valid() const {
    return impl_->root != nullptr && impl_->nua != nullptr;
}

bool SipClient::run_until(int expected_event) {
    impl_->expected_event = expected_event;
    impl_->done = false;
    impl_->status = 0;
    su_root_run(impl_->root);
    return impl_->done && impl_->status >= 200 && impl_->status < 300;
}

bool SipClient::run() {
    if (!valid()) return false;

    impl_->handle = nua_handle(impl_->nua, nullptr, TAG_NULL());
    if (!impl_->handle) return false;

    const char* from = impl_->config.from.c_str();
    const char* registrar = impl_->config.registrar.c_str();
    if (impl_->config.contact.empty()) {
        nua_register(impl_->handle, SIPTAG_FROM_STR(from), SIPTAG_TO_STR(registrar),
                     TAG_NULL());
    } else {
        nua_register(impl_->handle, SIPTAG_FROM_STR(from), SIPTAG_TO_STR(registrar),
                     SIPTAG_CONTACT_STR(impl_->config.contact.c_str()), TAG_NULL());
    }

    return run_until(nua_r_register);
}

bool SipClient::message(const std::string& to, const std::string& body) {
    if (!valid()) return false;

    impl_->handle = nua_handle(impl_->nua, nullptr, TAG_NULL());
    if (!impl_->handle) return false;

    sip_payload_t* payload = sip_payload_format(impl_->home, "%s", body.c_str());
    nua_message(impl_->handle, SIPTAG_TO_STR(to.c_str()),
                SIPTAG_CONTENT_TYPE_STR("text/plain"), SIPTAG_PAYLOAD(payload), TAG_NULL());
    return run_until(nua_r_message);
}

bool SipClient::invite(const std::string& to, const std::string& offer) {
    if (!valid()) return false;

    impl_->handle = nua_handle(impl_->nua, nullptr, TAG_NULL());
    if (!impl_->handle) return false;

    if (offer.empty()) {
        nua_invite(impl_->handle, SIPTAG_TO_STR(to.c_str()), TAG_NULL());
    } else {
        sip_payload_t* payload = sip_payload_format(impl_->home, "%s", offer.c_str());
        nua_invite(impl_->handle, SIPTAG_TO_STR(to.c_str()),
                   SIPTAG_CONTENT_TYPE_STR("application/sdp"),
                   SIPTAG_PAYLOAD(payload), TAG_NULL());
    }
    return run_until(nua_r_invite);
}

bool SipClient::bye() {
    if (!valid() || !impl_->handle) return false;
    nua_bye(impl_->handle, TAG_NULL());
    return run_until(nua_r_bye);
}

bool SipClient::call(const std::string& to) {
    // Create a local RTP session on an ephemeral port; the SDP offer advertises
    // its endpoint, and the peer's answer tells us where to send media.
    sip::media::MediaSession media(0);
    if (!media.valid()) return false;

    // Advertise the media endpoint. When STUN is enabled, prefer the reflexive
    // address of the RTP socket; otherwise use the configured media_addr (which
    // an rtpengine/Kamailio setup rewrites in the SDP).
    std::string offer_addr = impl_->config.media_addr.empty()
                                 ? "127.0.0.1"
                                 : impl_->config.media_addr;
    int offer_port = media.local_port();

    if (impl_->config.stun_enabled && !impl_->config.stun_server.empty()) {
        stun::client::Server server =
            stun::client::parse_server(impl_->config.stun_server, "3478");
        auto reflexive = stun::client::query_reflexive_address_from(
            media.rtp_socket(), server.host, server.port);
        if (reflexive) {
            offer_addr = reflexive->address;
            offer_port = reflexive->port;
        } else {
            SIP_LOG_WARNING("sip", "STUN failed; advertising %s:%d",
                             offer_addr.c_str(), offer_port);
        }
    }

    const std::string offer = sip::sdp::build_offer(offer_addr, offer_port);

    impl_->answer_sdp.clear();
    if (!invite(to, offer)) return false;

    std::string remote_addr;
    int remote_port = 0;
    if (sip::sdp::parse_answer(impl_->answer_sdp, remote_addr, remote_port)) {
        media.set_remote(remote_addr, remote_port);
        SIP_LOG_NOTICE("sip", "media negotiated: rtp %s:%d", remote_addr.c_str(),
                        remote_port);
    } else {
        SIP_LOG_WARNING("sip", "no SDP answer; media not set up");
    }

    return bye();
}

}  // namespace sip::client
