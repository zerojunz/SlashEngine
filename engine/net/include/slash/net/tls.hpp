#pragma once

#include "slash/core/result.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace slash::net {

struct TlsOptions {
    enum class Mode : std::uint8_t { Client, ClientUnsafe, Server };

    Mode mode = Mode::Client;
    std::string trusted_chain;
    std::string common_name;
    std::string private_key;
    std::string certificate;

    static TlsOptions client(std::string trusted_chain = {}, std::string common_name = {}) {
        TlsOptions options;
        options.trusted_chain = std::move(trusted_chain);
        options.common_name = std::move(common_name);
        return options;
    }
    static TlsOptions client_unsafe() {
        TlsOptions options;
        options.mode = Mode::ClientUnsafe;
        return options;
    }
    static TlsOptions server(std::string private_key, std::string certificate) {
        TlsOptions options;
        options.mode = Mode::Server;
        options.private_key = std::move(private_key);
        options.certificate = std::move(certificate);
        return options;
    }
};

struct SelfSignedCertificate {
    std::string private_key;
    std::string certificate;
};
Result<SelfSignedCertificate>
generate_self_signed_certificate(std::string_view issuer_name = "CN=myserver,O=myorganisation,C=IT",
                                 std::string_view not_before = "20140101000000",
                                 std::string_view not_after = "20340101000000");

}
