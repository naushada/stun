#include "tls.h"

#define OPENSSL_SUPPRESS_DEPRECATED
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

namespace framework {

namespace {

bool load_certificate(SSL_CTX* ctx, const std::string& cert, const std::string& key) {
    if (SSL_CTX_use_certificate_chain_file(ctx, cert.c_str()) != 1) return false;
    if (SSL_CTX_use_PrivateKey_file(ctx, key.c_str(), SSL_FILETYPE_PEM) != 1) return false;
    return SSL_CTX_check_private_key(ctx) == 1;
}

bool generate_self_signed(SSL_CTX* ctx) {
    EVP_PKEY* pkey = nullptr;
    EVP_PKEY_CTX* pctx = EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, nullptr);
    if (!pctx) return false;
    if (EVP_PKEY_keygen_init(pctx) <= 0 || EVP_PKEY_CTX_set_rsa_keygen_bits(pctx, 2048) <= 0 ||
        EVP_PKEY_keygen(pctx, &pkey) <= 0) {
        EVP_PKEY_CTX_free(pctx);
        return false;
    }
    EVP_PKEY_CTX_free(pctx);

    X509* x509 = X509_new();
    if (!x509) {
        EVP_PKEY_free(pkey);
        return false;
    }
    ASN1_INTEGER_set(X509_get_serialNumber(x509), 1);
    X509_gmtime_adj(X509_get_notBefore(x509), 0);
    X509_gmtime_adj(X509_get_notAfter(x509), 60 * 60 * 24 * 365);  // 1 year
    X509_set_pubkey(x509, pkey);

    // OpenSSL 3.4+ returns const X509_NAME* from X509_get_subject_name(); the
    // underlying name is still the cert's own (mutable) object.
    X509_NAME* name = const_cast<X509_NAME*>(X509_get_subject_name(x509));
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
                               reinterpret_cast<const unsigned char*>("turn.local"), -1, -1, 0);
    X509_set_issuer_name(x509, name);

    bool ok = X509_sign(x509, pkey, EVP_sha256()) > 0 &&
              SSL_CTX_use_certificate(ctx, x509) == 1 &&
              SSL_CTX_use_PrivateKey(ctx, pkey) == 1;

    X509_free(x509);
    EVP_PKEY_free(pkey);
    return ok;
}

}  // namespace

TlsContext::TlsContext(const std::string& cert_path, const std::string& key_path) {
    ctx_ = SSL_CTX_new(TLS_server_method());
    if (!ctx_) return;

    bool ok = (!cert_path.empty() && !key_path.empty())
                  ? load_certificate(ctx_, cert_path, key_path)
                  : generate_self_signed(ctx_);
    if (!ok) {
        SSL_CTX_free(ctx_);
        ctx_ = nullptr;
    }
}

TlsContext::~TlsContext() {
    if (ctx_) SSL_CTX_free(ctx_);
}

bool TlsContext::valid() const {
    return ctx_ != nullptr;
}

SSL_CTX* TlsContext::ctx() const {
    return ctx_;
}

}  // namespace framework
