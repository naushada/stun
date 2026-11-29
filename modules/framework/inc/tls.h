// tls.h — a server-side TLS context (SSL_CTX): loads a PEM certificate/key,
// or generates a self-signed certificate when none is provided.

#pragma once

#include <string>

typedef struct ssl_ctx_st SSL_CTX;  // OpenSSL (global namespace)

namespace framework {

class TlsContext {
public:
    // If both paths are non-empty, load them; otherwise generate a self-signed
    // certificate.
    TlsContext(const std::string& cert_path, const std::string& key_path);
    ~TlsContext();
    TlsContext(const TlsContext&) = delete;
    TlsContext& operator=(const TlsContext&) = delete;

    bool valid() const;
    SSL_CTX* ctx() const;

private:
    SSL_CTX* ctx_ = nullptr;
};

}  // namespace framework
