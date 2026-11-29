#include "sip_client.h"

#include <sofia-sip/nua.h>
#include <sofia-sip/nua_tag.h>
#include <sofia-sip/sip.h>
#include <sofia-sip/sip_tag.h>
#include <sofia-sip/su.h>
#include <sofia-sip/su_wait.h>

#include <utility>

namespace sip::client {

struct SipClientImpl {
    Config config;
    su_root_t* root = nullptr;
    nua_t* nua = nullptr;
    nua_handle_t* handle = nullptr;
    int status = 0;
    bool done = false;
};

namespace {

void callback(nua_event_t event, int status, char const* /*phrase*/, nua_t* /*nua*/,
              nua_magic_t* magic, nua_handle_t* /*nh*/, nua_hmagic_t* /*hmagic*/,
              sip_t const* /*sip*/, tagi_t /*tags*/[]) {
    auto* impl = static_cast<SipClientImpl*>(magic);
    if (event == nua_i_register) {
        impl->status = status;
        impl->done = true;
        su_root_break(impl->root);
    } else if (event == nua_r_shutdown) {
        su_root_break(impl->root);
    }
}

}  // namespace

SipClient::SipClient(Config config) : impl_(std::make_unique<SipClientImpl>()) {
    impl_->config = std::move(config);
    impl_->root = su_root_create(nullptr);
    if (!impl_->root) return;
    impl_->nua = nua_create(impl_->root, callback,
                            reinterpret_cast<nua_magic_t*>(impl_.get()), TAG_NULL());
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
}

bool SipClient::valid() const {
    return impl_->root != nullptr && impl_->nua != nullptr;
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

    su_root_run(impl_->root);
    return impl_->done && impl_->status >= 200 && impl_->status < 300;
}

}  // namespace sip::client
