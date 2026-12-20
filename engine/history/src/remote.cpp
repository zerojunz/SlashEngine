#include "slash/history/remote.hpp"

#include "slash/core/sha256.hpp"
#include "slash/core/text.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/process.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <set>
#include <system_error>
#include <thread>
#include <utility>

#if !defined(__EMSCRIPTEN__)
#include "slash/platform/certificates.hpp"

#include <httplib.h>
#if defined(CPPHTTPLIB_MBEDTLS_SUPPORT)
#include <mbedtls/x509_crt.h>
#endif
#endif

namespace slash::history {
namespace {

bool is_writer_char(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' ||
           c == '_' || c == '-';
}

bool is_lower_hex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

bool is_absolute_path(std::string_view path) {
    return path.starts_with('/') || path.starts_with('\\') || (path.size() > 1 && path[1] == ':');
}

std::string strip_trailing_slashes(std::string path) {
    while (path.size() > 1 && (path.ends_with('/') || path.ends_with('\\'))) {
        if (path.size() == 3 && path[1] == ':') {
            break;
        }
        path.pop_back();
    }
    return path;
}

std::string resolve_path(std::string_view raw) {
    std::error_code ec;
    const std::filesystem::path input(raw);
    std::filesystem::path resolved = std::filesystem::weakly_canonical(input, ec);
    if (ec) {
        resolved = input.lexically_normal();
    }
    return strip_trailing_slashes(resolved.generic_string());
}

struct ParsedHttpUrl {
    std::string scheme;
    std::string host;
    int port = 80;
    std::string base_path;
    std::string base_url;
};

Result<ParsedHttpUrl> parse_http_url(std::string_view raw) {
    if (!std::ranges::all_of(raw, [](char c) {
            const auto code = static_cast<unsigned char>(c);
            return code > 0x20U && code != 0x7FU;
        })) {
        return make_error(ErrorCode::InvalidArgument,
                          "history server URL \"" + std::string(raw) + "\" is not valid");
    }
    const std::size_t scheme_end = raw.find("://");
    if (scheme_end == std::string_view::npos) {
        return make_error(ErrorCode::InvalidArgument,
                          "history server URL \"" + std::string(raw) + "\" is not valid");
    }
    ParsedHttpUrl out;
    out.scheme = std::string(raw.substr(0, scheme_end));
    if (out.scheme != "http" && out.scheme != "https") {
        return make_error(ErrorCode::InvalidArgument, "history server URL \"" + std::string(raw) +
                                                          "\" must use http:// or https://");
    }
    const std::string_view rest = raw.substr(scheme_end + 3);
    if (rest.find_first_of("?#") != std::string_view::npos) {
        return make_error(ErrorCode::InvalidArgument,
                          "history server URL \"" + std::string(raw) +
                              "\" must not contain a query or fragment");
    }
    const std::size_t path_start = rest.find('/');
    const std::string_view authority = rest.substr(0, path_start);
    if (authority.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "history server URL \"" + std::string(raw) + "\" has no host");
    }
    if (path_start != std::string_view::npos) {
        out.base_path = std::string(rest.substr(path_start));
        while (!out.base_path.empty() && out.base_path.ends_with('/')) {
            out.base_path.pop_back();
        }
    }
    std::string_view port_text;
    if (authority.starts_with('[')) {
        const std::size_t close = authority.find(']');
        if (close == std::string_view::npos) {
            return make_error(ErrorCode::InvalidArgument, "history server URL \"" +
                                                              std::string(raw) +
                                                              "\" has an unclosed '[' in its host");
        }
        out.host = std::string(authority.substr(1, close - 1));
        if (close + 1 < authority.size()) {
            if (authority[close + 1] != ':') {
                return make_error(ErrorCode::InvalidArgument,
                                  "history server URL \"" + std::string(raw) + "\" is not valid");
            }
            port_text = authority.substr(close + 2);
        }
    } else {
        const std::size_t colon = authority.rfind(':');
        out.host = std::string(authority.substr(0, colon));
        if (colon != std::string_view::npos) {
            port_text = authority.substr(colon + 1);
            if (port_text.empty()) {
                return make_error(ErrorCode::InvalidArgument, "history server URL \"" +
                                                                  std::string(raw) +
                                                                  "\" has an empty port");
            }
        }
    }
    if (out.host.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "history server URL \"" + std::string(raw) + "\" has no host");
    }
    out.port = out.scheme == "https" ? 443 : 80;
    if (!port_text.empty()) {
        int parsed_port = 0;
        const auto [end, ec] =
            std::from_chars(port_text.data(), port_text.data() + port_text.size(), parsed_port);
        if (ec != std::errc() || end != port_text.data() + port_text.size() || parsed_port <= 0 ||
            parsed_port > 65535) {
            return make_error(ErrorCode::InvalidArgument, "history server URL \"" +
                                                              std::string(raw) +
                                                              "\" has an invalid port");
        }
        out.port = parsed_port;
    }
    std::string trimmed(raw);
    while (trimmed.size() > scheme_end + 3 && trimmed.ends_with('/')) {
        trimmed.pop_back();
    }
    out.base_url = std::move(trimmed);
    return out;
}

bool is_retryable_status(int status) noexcept {
    return status == 502 || status == 503 || status == 504;
}

Error http_status_error(std::string_view server_url, const HttpReply& reply) {
    std::string detail;
    if (auto parsed = json::parse(reply.body); parsed && parsed.value().is_object()) {
        if (const json::Value* err = parsed.value().find("error"); err != nullptr) {
            if (err->is_string()) {
                detail = err->as_string();
            } else if (err->is_object()) {
                if (const json::Value* msg = err->find("message");
                    msg != nullptr && msg->is_string()) {
                    detail = msg->as_string();
                }
            }
        }
    }
    if (detail.empty() && reply.body.find('\0') == std::string::npos) {
        detail = reply.body.substr(0, 300);
    }
    ErrorCode code = ErrorCode::PlatformFailure;
    if (reply.status == 400 || reply.status == 413 || reply.status == 422) {
        code = ErrorCode::InvalidArgument;
    } else if (reply.status == 401 || reply.status == 403) {
        code = ErrorCode::PermissionDenied;
    } else if (reply.status == 404) {
        code = ErrorCode::NotFound;
    } else if (reply.status == 409) {
        code = ErrorCode::Conflict;
    }
    std::string message = "history server " + std::string(server_url) + " answered HTTP " +
                          std::to_string(reply.status);
    if (!detail.empty()) {
        message += ": " + detail;
    }
    return make_error(code, std::move(message));
}

#if !defined(__EMSCRIPTEN__)

std::string host_for_url(const std::string& host) {
    return host.find(':') != std::string::npos ? "[" + host + "]" : host;
}

#if defined(__APPLE__) && defined(CPPHTTPLIB_MBEDTLS_SUPPORT)
bool apple_trusts(const mbedtls_x509_crt* leaf, const std::string& host) {
    std::vector<std::span<const std::uint8_t>> chain;
    for (const mbedtls_x509_crt* item = leaf; item != nullptr; item = item->next) {
        chain.emplace_back(item->raw.p, item->raw.len);
    }
    return platform::system_trusts(chain, host);
}
#endif

std::string android_ca_dir() {
#if defined(__ANDROID__)
    for (const char* dir :
         {"/apex/com.android.conscrypt/cacerts", "/system/etc/security/cacerts"}) {
        if (platform::exists(dir)) {
            return dir;
        }
    }
#endif
    return {};
}

std::string reach_error(const std::string& url, httplib::Error error, bool untrusted) {
    if (untrusted) {
        error = httplib::Error::SSLServerVerification;
    }
    switch (error) {
    case httplib::Error::SSLServerVerification:
        return "can't reach " + url +
               ": its certificate is not trusted; if a proxy or private server signs it, set "
               "SSL_CERT_FILE to a PEM file of the certificates to trust";
    case httplib::Error::SSLServerHostnameVerification:
        return "can't reach " + url + ": its certificate is for another host";
    case httplib::Error::SSLLoadingCerts:
        return "can't reach " + url + ": the certificates to trust could not be loaded";
    default:
        return "can't reach " + url + ": " + httplib::to_string(error);
    }
}

Result<HttpReply> default_http_transport(const HttpCall& call) {
    auto parsed = parse_http_url(call.url);
    if (!parsed) {
        return parsed.error();
    }
    const ParsedHttpUrl& target = parsed.value();
    const bool secure = target.scheme == "https";
    httplib::Client client(target.scheme + "://" + host_for_url(target.host) + ":" +
                           std::to_string(target.port));
    const int timeout = std::max(1, call.timeout_seconds);
    client.set_connection_timeout(std::chrono::seconds(std::min(timeout, 10)));
    client.set_read_timeout(std::chrono::seconds(timeout));
    client.set_write_timeout(std::chrono::seconds(timeout));

    const auto untrusted = std::make_shared<bool>(false);
    if (secure) {
        const std::string ca_file = platform::environment_variable("SSL_CERT_FILE");
        if (!ca_file.empty()) {
            client.set_ca_cert_path(ca_file);
        } else if (const std::string dir = android_ca_dir(); !dir.empty()) {
            client.set_ca_cert_path("", dir);
        } else {
#if defined(__APPLE__) && defined(CPPHTTPLIB_MBEDTLS_SUPPORT)
            client.set_server_certificate_verifier(
                [host = target.host, untrusted](const httplib::tls::VerifyContext& context) {
                    if (context.depth > 0) {
                        return true;
                    }
                    *untrusted =
                        !apple_trusts(static_cast<const mbedtls_x509_crt*>(context.cert), host);
                    return !*untrusted;
                });
#endif
        }
    }

    httplib::Headers headers;
    if (!call.bearer_token.empty()) {
        headers.emplace("Authorization", "Bearer " + call.bearer_token);
    }
    const std::string path = target.base_path.empty() ? "/" : target.base_path;
    const httplib::Result result = client.Post(path, headers, call.body, "application/json");
    if (!result) {
        return make_error(ErrorCode::PlatformFailure,
                          reach_error(call.url, result.error(), *untrusted));
    }
    return HttpReply{.status = result->status, .body = result->body};
}

#else

Result<HttpReply> default_http_transport(const HttpCall& call) {
    return make_error(ErrorCode::PlatformFailure,
                      "can't reach " + call.url +
                          ": HTTP history remote is not available on the "
                          "web");
}

#endif

class HttpRemote final : public Remote {
public:
    HttpRemote(std::string base_url, std::string token, int timeout_seconds, int max_retries,
               HttpTransport transport)
        : base_url_(std::move(base_url)), token_(std::move(token)),
          timeout_seconds_(timeout_seconds), max_retries_(std::max(0, max_retries)),
          transport_(std::move(transport)) {}

    HttpRemote(const HttpRemote&) = delete;
    HttpRemote& operator=(const HttpRemote&) = delete;
    HttpRemote(HttpRemote&&) = delete;
    HttpRemote& operator=(HttpRemote&&) = delete;
    ~HttpRemote() override = default;

    [[nodiscard]] const std::string& where() const override { return base_url_; }

    Result<std::map<std::string, std::int64_t>> heads() override {
        auto reply = call("heads", json::Value(json::Object{}), true);
        if (!reply) {
            return reply.error();
        }
        const json::Value* heads_val = reply.value().find("heads");
        if (heads_val == nullptr || !heads_val->is_object()) {
            return bad_reply("missing \"heads\" object");
        }
        std::map<std::string, std::int64_t> out;
        for (const auto& [writer, count] : heads_val->as_object()) {
            if (!parse_writer_key(writer)) {
                return bad_reply("invalid writer key in heads: " + writer);
            }
            if (!count.is_int() || count.as_int() < 0) {
                return bad_reply("head count for \"" + writer + "\" must be a non-negative int");
            }
            out.insert_or_assign(writer, count.as_int());
        }
        return out;
    }

    Result<RemoteLines> lines(std::string_view writer, std::int64_t after,
                              std::size_t limit) override {
        const std::optional<Writer> parsed = parse_writer_key(writer);
        if (!parsed) {
            return make_error(ErrorCode::InvalidArgument,
                              "invalid history writer key \"" + std::string(writer) + "\"");
        }
        if (after < 0) {
            return make_error(ErrorCode::InvalidArgument,
                              "history lines offset \"after\" must be non-negative");
        }
        const std::size_t clamped =
            limit == 0 ? kDefaultLinesPerRequest : std::min(limit, kMaxLinesPerRequest);
        const json::Value req(json::Object{
            {"writer", parsed->key()},
            {"after", after},
            {"limit", static_cast<std::int64_t>(clamped)},
        });
        auto reply = call("lines", req, true);
        if (!reply) {
            return reply.error();
        }
        const json::Value* writer_val = reply.value().find("writer");
        const json::Value* lines_val = reply.value().find("lines");
        const json::Value* total_val = reply.value().find("total");
        const json::Value* more_val = reply.value().find("more");
        if (lines_val == nullptr || !lines_val->is_array() || total_val == nullptr ||
            !total_val->is_int() || more_val == nullptr || !more_val->is_bool()) {
            return bad_reply("invalid lines response shape");
        }
        if (writer_val != nullptr &&
            (!writer_val->is_string() || writer_val->as_string() != parsed->key())) {
            return bad_reply("lines response writer does not match request");
        }
        const auto page_size = static_cast<std::int64_t>(lines_val->as_array().size());
        if (lines_val->as_array().size() > clamped || total_val->as_int() < after + page_size) {
            return bad_reply("lines response count exceeds request bounds");
        }
        RemoteLines result;
        result.writer = parsed->key();
        result.after = after;
        result.total = total_val->as_int();
        result.more = more_val->as_bool();
        result.lines = lines_val->as_array();
        return result;
    }

    Result<std::vector<std::string>> missing(std::span<const std::string> hashes) override {
        if (hashes.size() > kMaxObjectsPerRequest) {
            return make_error(ErrorCode::InvalidArgument,
                              "too many object hashes in history missing request");
        }
        json::Array list;
        list.reserve(hashes.size());
        for (const std::string& hash : hashes) {
            if (!is_valid_object_hash(hash)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "invalid history object hash \"" + hash + "\"");
            }
            list.emplace_back(hash);
        }
        auto reply = call("missing", json::Value(json::Object{{"objects", std::move(list)}}), true);
        if (!reply) {
            return reply.error();
        }
        const json::Value* missing_val = reply.value().find("missing");
        if (missing_val == nullptr || !missing_val->is_array()) {
            return bad_reply("missing \"missing\" array");
        }
        std::vector<std::string> out;
        out.reserve(missing_val->as_array().size());
        for (const json::Value& item : missing_val->as_array()) {
            if (!item.is_string() || !is_valid_object_hash(item.as_string())) {
                return bad_reply("invalid object hash in \"missing\" response");
            }
            out.push_back(item.as_string());
        }
        return out;
    }

    Result<RemotePutResult> put(std::string_view writer, const std::vector<json::Value>& lines,
                                const std::map<std::string, std::string>& objects,
                                std::optional<std::int64_t> expected_after) override {
        const std::optional<Writer> parsed = parse_writer_key(writer);
        if (!parsed) {
            return make_error(ErrorCode::InvalidArgument,
                              "invalid history writer key \"" + std::string(writer) + "\"");
        }
        if (expected_after.has_value() && *expected_after < 0) {
            return make_error(ErrorCode::InvalidArgument,
                              "history put \"after\" must be non-negative");
        }
        if (lines.size() > kMaxLinesPerRequest) {
            return make_error(ErrorCode::InvalidArgument, "too many lines in history put request");
        }
        if (objects.size() > kMaxObjectsPerRequest) {
            return make_error(ErrorCode::InvalidArgument,
                              "too many objects in history put request");
        }
        for (const json::Value& line : lines) {
            if (!line.is_object()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "every line in a history put request must be a JSON object");
            }
        }
        std::size_t total_object_bytes = 0;
        json::Object encoded_objects;
        for (const auto& [hash, bytes] : objects) {
            if (!is_valid_object_hash(hash)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "invalid history object hash \"" + hash + "\"");
            }
            if (bytes.size() > kMaxObjectBytes) {
                return make_error(ErrorCode::InvalidArgument,
                                  "history object " + hash + " exceeds maximum allowed size");
            }
            if (total_object_bytes > kMaxRequestBodyBytes - bytes.size()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "history put objects exceed maximum request size");
            }
            total_object_bytes += bytes.size();
            encoded_objects[hash] = base64_encode(bytes);
        }
        json::Array line_array;
        line_array.reserve(lines.size());
        for (const json::Value& line : lines) {
            line_array.push_back(line);
        }
        json::Object body{
            {"writer", parsed->key()},
            {"lines", std::move(line_array)},
            {"objects", json::Value(std::move(encoded_objects))},
        };
        if (expected_after.has_value()) {
            body["after"] = *expected_after;
        }
        auto reply = call("put", json::Value(std::move(body)), false);
        if (!reply) {
            return reply.error();
        }
        const json::Value* stored = reply.value().find("stored");
        const json::Value* appended = reply.value().find("appended");
        const json::Value* total = reply.value().find("total");
        if (stored == nullptr || !stored->is_int() || appended == nullptr || !appended->is_int() ||
            total == nullptr || !total->is_int()) {
            return bad_reply("invalid put response shape");
        }
        return RemotePutResult{
            .stored = stored->as_int(),
            .appended = appended->as_int(),
            .total = total->as_int(),
        };
    }

    Result<std::string> object(std::string_view hash) override {
        if (!is_valid_object_hash(hash)) {
            return make_error(ErrorCode::InvalidArgument,
                              "invalid history object hash \"" + std::string(hash) + "\"");
        }
        auto reply = call("object", json::Value(json::Object{{"hash", std::string(hash)}}), true);
        if (!reply) {
            return reply.error();
        }
        const json::Value* data = reply.value().find("data");
        if (data == nullptr || !data->is_string()) {
            return bad_reply("missing base64 \"data\" string");
        }
        auto decoded = base64_decode(data->as_string());
        if (!decoded) {
            return bad_reply("object \"data\" is not valid base64");
        }
        if (decoded->size() > kMaxObjectBytes) {
            return bad_reply("object " + std::string(hash) + " exceeds maximum allowed size");
        }
        if (sha256_hex(*decoded) != hash) {
            return bad_reply("object " + std::string(hash) +
                             " failed SHA-256 integrity verification");
        }
        return std::move(*decoded);
    }

private:
    Result<json::Value> call(std::string_view op, const json::Value& body, bool idempotent) const {
        const HttpCall request{
            .method = "POST",
            .url = base_url_ + "/v1/history/" + std::string(op),
            .body = json::write(body, json::Style::Compact),
            .bearer_token = token_,
            .timeout_seconds = timeout_seconds_,
        };
        const int max_retries = idempotent ? max_retries_ : 0;
        for (int attempt = 0;; ++attempt) {
            auto sent = transport_ ? transport_(request) : default_http_transport(request);
            if (!sent) {
                if (attempt >= max_retries) {
                    return sent.error();
                }
            } else if (sent.value().status >= 200 && sent.value().status < 300) {
                auto parsed = json::parse(sent.value().body);
                if (!parsed || !parsed.value().is_object()) {
                    return bad_reply("response body is not a JSON object");
                }
                return std::move(parsed).value();
            } else if (!is_retryable_status(sent.value().status) || attempt >= max_retries) {
                return http_status_error(base_url_, sent.value());
            }
            const auto delay = std::chrono::milliseconds(50 << attempt);
            std::this_thread::sleep_for(delay);
        }
    }

    [[nodiscard]] Error bad_reply(const std::string& detail) const {
        return make_error(ErrorCode::PlatformFailure,
                          "history server " + base_url_ + " sent an invalid reply: " + detail);
    }

    std::string base_url_;
    std::string token_;
    int timeout_seconds_ = 30;
    int max_retries_ = 2;
    HttpTransport transport_;
};

Result<std::unique_ptr<Remote>> open_http_remote(const Settings& settings,
                                                 const RemoteOptions& options) {
    auto parsed = parse_http_url(settings.server);
    if (!parsed) {
        return parsed.error();
    }
    std::string token = options.token_override;
    if (token.empty()) {
        std::string env_name = settings.token_env;
        if (env_name.empty()) {
            env_name = "SLASH_HISTORY_TOKEN";
        }
        token = platform::environment_variable(env_name);
        if (token.empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              "history server " + parsed.value().base_url +
                                  " needs its bearer token in " + env_name);
        }
    }
    return std::unique_ptr<Remote>(
        std::make_unique<HttpRemote>(std::move(parsed).value().base_url, std::move(token),
                                     options.timeout_seconds > 0 ? options.timeout_seconds : 30,
                                     options.max_retries, options.transport));
}

class FolderRemote final : public Remote {
public:
    explicit FolderRemote(Store store) : owned_(std::move(store)), store_(&*owned_) {}
    explicit FolderRemote(Store* store) : store_(store) {}

    FolderRemote(const FolderRemote&) = delete;
    FolderRemote& operator=(const FolderRemote&) = delete;
    FolderRemote(FolderRemote&&) = delete;
    FolderRemote& operator=(FolderRemote&&) = delete;
    ~FolderRemote() override = default;

    [[nodiscard]] const std::string& where() const override { return store_->dir(); }

    Result<std::map<std::string, std::int64_t>> heads() override {
        auto listed = store_->writers();
        if (!listed) {
            return listed.error();
        }
        std::map<std::string, std::int64_t> out;
        for (const Writer& writer : listed.value()) {
            if (!is_valid_writer_component(writer.machine) ||
                !is_valid_writer_component(writer.session)) {
                continue;
            }
            auto entries = store_->read_log(writer);
            if (!entries) {
                return entries.error();
            }
            out.insert_or_assign(writer.key(), static_cast<std::int64_t>(entries.value().size()));
        }
        return out;
    }

    Result<RemoteLines> lines(std::string_view writer, std::int64_t after,
                              std::size_t limit) override {
        const std::optional<Writer> parsed = parse_writer_key(writer);
        if (!parsed) {
            return make_error(ErrorCode::InvalidArgument,
                              "invalid history writer key \"" + std::string(writer) + "\"");
        }
        if (after < 0) {
            return make_error(ErrorCode::InvalidArgument,
                              "history lines offset \"after\" must be non-negative");
        }
        const std::size_t clamped =
            limit == 0 ? kDefaultLinesPerRequest : std::min(limit, kMaxLinesPerRequest);
        auto all = store_->read_log(*parsed);
        if (!all) {
            return all.error();
        }
        const std::vector<json::Value>& entries = all.value();
        const auto total = static_cast<std::int64_t>(entries.size());
        const auto start = static_cast<std::size_t>(std::min<std::int64_t>(after, total));
        const std::size_t end = std::min(entries.size(), start + clamped);

        RemoteLines result;
        result.writer = parsed->key();
        result.after = after;
        result.total = total;
        result.more = end < entries.size();
        result.lines.reserve(end - start);
        for (std::size_t i = start; i < end; ++i) {
            result.lines.push_back(entries[i]);
        }
        return result;
    }

    Result<std::vector<std::string>> missing(std::span<const std::string> hashes) override {
        if (hashes.size() > kMaxObjectsPerRequest) {
            return make_error(ErrorCode::InvalidArgument,
                              "too many object hashes in history missing request");
        }
        std::vector<std::string> out;
        std::set<std::string_view> seen;
        for (const std::string& hash : hashes) {
            if (!is_valid_object_hash(hash)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "invalid history object hash \"" + hash + "\"");
            }
            if (!seen.insert(hash).second) {
                continue;
            }
            if (!store_->has(hash)) {
                out.push_back(hash);
            }
        }
        return out;
    }

    Result<RemotePutResult> put(std::string_view writer, const std::vector<json::Value>& lines,
                                const std::map<std::string, std::string>& objects,
                                std::optional<std::int64_t> expected_after) override {
        const std::optional<Writer> parsed = parse_writer_key(writer);
        if (!parsed) {
            return make_error(ErrorCode::InvalidArgument,
                              "invalid history writer key \"" + std::string(writer) + "\"");
        }
        if (expected_after.has_value() && *expected_after < 0) {
            return make_error(ErrorCode::InvalidArgument,
                              "history put \"after\" must be non-negative");
        }
        if (lines.size() > kMaxLinesPerRequest) {
            return make_error(ErrorCode::InvalidArgument, "too many lines in history put request");
        }
        if (objects.size() > kMaxObjectsPerRequest) {
            return make_error(ErrorCode::InvalidArgument,
                              "too many objects in history put request");
        }
        for (const json::Value& line : lines) {
            if (!line.is_object()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "every line in a history put request must be a JSON object");
            }
        }
        std::size_t total_object_bytes = 0;
        for (const auto& [hash, bytes] : objects) {
            if (!is_valid_object_hash(hash)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "invalid history object hash \"" + hash + "\"");
            }
            if (bytes.size() > kMaxObjectBytes) {
                return make_error(ErrorCode::InvalidArgument,
                                  "history object " + hash + " exceeds maximum allowed size");
            }
            if (total_object_bytes > kMaxRequestBodyBytes - bytes.size()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "history put objects exceed maximum request size");
            }
            total_object_bytes += bytes.size();
            if (sha256_hex(bytes) != hash) {
                return make_error(ErrorCode::InvalidArgument,
                                  "history object " + hash + " does not match its SHA-256 hash");
            }
        }

        if (expected_after.has_value()) {
            auto current_log = store_->read_log(*parsed);
            if (!current_log) {
                return current_log.error();
            }
            const auto current_total = static_cast<std::int64_t>(current_log.value().size());
            if (current_total != *expected_after) {
                return make_error(ErrorCode::Conflict,
                                  "history writer \"" + parsed->key() + "\" is at line " +
                                      std::to_string(current_total) + ", expected " +
                                      std::to_string(*expected_after));
            }
        }

        std::int64_t stored = 0;
        for (const auto& [hash, bytes] : objects) {
            const bool already_present = store_->has(hash);
            auto kept = store_->put(bytes);
            if (!kept) {
                return kept.error();
            }
            if (!already_present) {
                ++stored;
            }
        }

        std::int64_t appended = 0;
        for (const json::Value& line : lines) {
            auto written = store_->append(*parsed, line);
            if (!written) {
                return written.error();
            }
            ++appended;
        }

        auto after_log = store_->read_log(*parsed);
        if (!after_log) {
            return after_log.error();
        }
        return RemotePutResult{
            .stored = stored,
            .appended = appended,
            .total = static_cast<std::int64_t>(after_log.value().size()),
        };
    }

    Result<std::string> object(std::string_view hash) override {
        if (!is_valid_object_hash(hash)) {
            return make_error(ErrorCode::InvalidArgument,
                              "invalid history object hash \"" + std::string(hash) + "\"");
        }
        if (!store_->has(hash)) {
            return make_error(ErrorCode::NotFound,
                              "history object " + std::string(hash) + " was not found");
        }
        return store_->get(hash);
    }

private:
    std::optional<Store> owned_;
    Store* store_ = nullptr;
};

}

bool is_valid_writer_component(std::string_view part) {
    if (part.empty() || part.size() > kMaxWriterComponentBytes || part == "." || part == "..") {
        return false;
    }
    return std::ranges::all_of(part, is_writer_char);
}

std::optional<Writer> parse_writer_key(std::string_view key) {
    const std::size_t slash = key.find('/');
    if (slash == std::string_view::npos || key.find('/', slash + 1) != std::string_view::npos) {
        return std::nullopt;
    }
    const std::string_view machine = key.substr(0, slash);
    const std::string_view session = key.substr(slash + 1);
    if (!is_valid_writer_component(machine) || !is_valid_writer_component(session)) {
        return std::nullopt;
    }
    return Writer{std::string(machine), std::string(session)};
}

bool is_valid_object_hash(std::string_view hash) {
    constexpr std::size_t kHashLength = 64;
    return hash.size() == kHashLength && std::ranges::all_of(hash, is_lower_hex);
}

Result<std::unique_ptr<Remote>> open_folder_remote(const std::string& dir,
                                                   const std::string& local_store_dir) {
    if (dir.empty()) {
        return make_error(ErrorCode::InvalidArgument, "history remote folder path is empty");
    }
    const std::string resolved_dir = resolve_path(dir);
    if (!local_store_dir.empty()) {
        const std::string resolved_local = resolve_path(local_store_dir);
        if (resolved_dir == resolved_local) {
            return make_error(ErrorCode::InvalidArgument,
                              "history remote folder must differ from the local history store");
        }
    }
    auto store = Store::open(resolved_dir);
    if (!store) {
        return store.error();
    }
    return std::unique_ptr<Remote>(std::make_unique<FolderRemote>(std::move(store).value()));
}

Result<json::Value> answer_history_request(Store& store, std::string_view op,
                                           const json::Value& body) {
    if (!body.is_object()) {
        return make_error(ErrorCode::InvalidArgument, "request body must be a JSON object");
    }
    FolderRemote remote(&store);
    if (op == "heads") {
        auto result = remote.heads();
        if (!result) {
            return result.error();
        }
        json::Object heads_obj;
        for (const auto& [writer, count] : result.value()) {
            heads_obj[writer] = count;
        }
        return json::Value(json::Object{{"heads", json::Value(std::move(heads_obj))}});
    }
    if (op == "lines") {
        const json::Value* writer = body.find("writer");
        if (writer == nullptr || !writer->is_string()) {
            return make_error(ErrorCode::InvalidArgument, "\"writer\" must be a string");
        }
        std::int64_t after = 0;
        if (const json::Value* after_val = body.find("after"); after_val != nullptr) {
            if (!after_val->is_int()) {
                return make_error(ErrorCode::InvalidArgument, "\"after\" must be an integer");
            }
            after = after_val->as_int();
        }
        std::size_t limit = kDefaultLinesPerRequest;
        if (const json::Value* limit_val = body.find("limit"); limit_val != nullptr) {
            if (!limit_val->is_int() || limit_val->as_int() < 0) {
                return make_error(ErrorCode::InvalidArgument,
                                  "\"limit\" must be a non-negative integer");
            }
            limit = static_cast<std::size_t>(limit_val->as_int());
        }
        auto result = remote.lines(writer->as_string(), after, limit);
        if (!result) {
            return result.error();
        }
        json::Array line_array;
        line_array.reserve(result.value().lines.size());
        for (json::Value& line : result.value().lines) {
            line_array.push_back(std::move(line));
        }
        return json::Value(json::Object{
            {"writer", std::move(result.value().writer)},
            {"after", result.value().after},
            {"lines", std::move(line_array)},
            {"total", result.value().total},
            {"more", result.value().more},
        });
    }
    if (op == "missing") {
        const json::Value* list = body.find("objects");
        if (list == nullptr || !list->is_array()) {
            return make_error(ErrorCode::InvalidArgument, "\"objects\" must be an array");
        }
        std::vector<std::string> hashes;
        hashes.reserve(list->as_array().size());
        for (const json::Value& item : list->as_array()) {
            if (!item.is_string()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "every item in \"objects\" must be a string hash");
            }
            hashes.push_back(item.as_string());
        }
        auto result = remote.missing(hashes);
        if (!result) {
            return result.error();
        }
        json::Array missing_array;
        missing_array.reserve(result.value().size());
        for (std::string& hash : result.value()) {
            missing_array.emplace_back(std::move(hash));
        }
        return json::Value(json::Object{{"missing", std::move(missing_array)}});
    }
    if (op == "put") {
        const json::Value* writer = body.find("writer");
        if (writer == nullptr || !writer->is_string()) {
            return make_error(ErrorCode::InvalidArgument, "\"writer\" must be a string");
        }
        std::vector<json::Value> line_vec;
        if (const json::Value* lines_val = body.find("lines"); lines_val != nullptr) {
            if (!lines_val->is_array()) {
                return make_error(ErrorCode::InvalidArgument, "\"lines\" must be an array");
            }
            if (lines_val->as_array().size() > kMaxLinesPerRequest) {
                return make_error(ErrorCode::InvalidArgument,
                                  "too many lines in history put request");
            }
            line_vec = lines_val->as_array();
        }
        std::map<std::string, std::string> objects;
        if (const json::Value* objs_val = body.find("objects"); objs_val != nullptr) {
            if (!objs_val->is_object()) {
                return make_error(ErrorCode::InvalidArgument, "\"objects\" must be an object");
            }
            if (objs_val->as_object().size() > kMaxObjectsPerRequest) {
                return make_error(ErrorCode::InvalidArgument,
                                  "too many objects in history put request");
            }
            constexpr std::size_t kMaxEncodedBytes = ((kMaxObjectBytes + 2) / 3) * 4;
            for (const auto& [hash, encoded] : objs_val->as_object()) {
                if (!is_valid_object_hash(hash)) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "invalid history object hash \"" + hash + "\"");
                }
                if (!encoded.is_string()) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "object \"" + hash + "\" must be a base64 string");
                }
                if (encoded.as_string().size() > kMaxEncodedBytes) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "history object " + hash + " exceeds maximum allowed size");
                }
                auto decoded = base64_decode(encoded.as_string());
                if (!decoded) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "object \"" + hash + "\" is not valid base64");
                }
                objects.insert_or_assign(hash, std::move(*decoded));
            }
        }
        std::optional<std::int64_t> expected_after;
        if (const json::Value* after_val = body.find("after"); after_val != nullptr) {
            if (!after_val->is_int() || after_val->as_int() < 0) {
                return make_error(ErrorCode::InvalidArgument,
                                  "\"after\" must be a non-negative integer");
            }
            expected_after = after_val->as_int();
        }
        auto result = remote.put(writer->as_string(), line_vec, objects, expected_after);
        if (!result) {
            return result.error();
        }
        return json::Value(json::Object{
            {"appended", result.value().appended},
            {"stored", result.value().stored},
            {"total", result.value().total},
        });
    }
    if (op == "object") {
        const json::Value* hash = body.find("hash");
        if (hash == nullptr || !hash->is_string()) {
            return make_error(ErrorCode::InvalidArgument, "\"hash\" must be a string");
        }
        auto result = remote.object(hash->as_string());
        if (!result) {
            return result.error();
        }
        return json::Value(json::Object{
            {"hash", hash->as_string()},
            {"data", base64_encode(result.value())},
        });
    }
    return make_error(ErrorCode::NotFound, "unknown history operation \"" + std::string(op) + "\"");
}

Result<std::unique_ptr<Remote>> open_remote(const Settings& settings,
                                            const RemoteOptions& options) {
    if (settings.server.empty()) {
        return std::unique_ptr<Remote>{};
    }
    if (settings.server.starts_with("http://") || settings.server.starts_with("https://")) {
        if (!options.allow_network) {
            return make_error(ErrorCode::PermissionDenied, "the history server " + settings.server +
                                                               " needs the network capability");
        }
        return open_http_remote(settings, options);
    }
    std::string path = settings.server;
    if (path.starts_with("~/")) {
#if defined(_WIN32)
        const std::string home = platform::environment_variable("USERPROFILE");
#else
        const std::string home = platform::environment_variable("HOME");
#endif
        if (home.empty()) {
            return make_error(ErrorCode::NotFound, "the history remote folder \"" + path +
                                                       "\" is in the home folder, but HOME is not "
                                                       "set");
        }
        path = home + path.substr(1);
    } else if (!is_absolute_path(path) && !options.project_root.empty()) {
        std::string root = options.project_root;
        if (root.back() != '/' && root.back() != '\\') {
            root += '/';
        }
        path = root + path;
    }
    return open_folder_remote(path, options.local_store_dir);
}

namespace {

void add_valid_hash(const json::Value& value, std::set<std::string>& seen,
                    std::vector<std::string>& out) {
    if (!value.is_string()) {
        return;
    }
    const std::string& text = value.as_string();
    if (is_valid_object_hash(text) && seen.insert(text).second) {
        out.push_back(text);
    }
}

void collect_object_refs(const json::Value& value, std::set<std::string>& seen,
                         std::vector<std::string>& out) {
    if (value.is_object()) {
        if (const json::Value* ref = value.find("$object"); ref != nullptr) {
            add_valid_hash(*ref, seen, out);
        }
        for (const auto& [key, child] : value.as_object()) {
            (void)key;
            collect_object_refs(child, seen, out);
        }
        return;
    }
    if (value.is_array()) {
        for (const json::Value& item : value.as_array()) {
            collect_object_refs(item, seen, out);
        }
    }
}

Result<void> push_writer(Store& store, Remote& remote, const Writer& writer,
                         std::int64_t remote_head, SyncReport& report) {
    auto local_lines_res = store.read_log(writer);
    if (!local_lines_res) {
        return local_lines_res.error();
    }
    const std::vector<json::Value>& local_lines = local_lines_res.value();
    const std::string key = writer.key();
    bool retried_conflict = false;

    while (static_cast<std::int64_t>(local_lines.size()) > remote_head) {
        const auto start = static_cast<std::size_t>(remote_head);
        const std::size_t candidate_end = std::min(local_lines.size(), start + kMaxLinesPerRequest);

        std::vector<std::string> candidate_hashes;
        std::set<std::string> candidate_hash_set;
        for (std::size_t i = start; i < candidate_end; ++i) {
            for (const std::string& hash : collect_referenced_hashes(local_lines[i])) {
                if (store.has(hash) && candidate_hash_set.insert(hash).second) {
                    candidate_hashes.push_back(hash);
                }
            }
        }

        std::set<std::string> missing_set;
        for (std::size_t offset = 0; offset < candidate_hashes.size();
             offset += kMaxObjectsPerRequest) {
            const std::size_t count =
                std::min(kMaxObjectsPerRequest, candidate_hashes.size() - offset);
            auto missing_res = remote.missing(
                std::span<const std::string>(candidate_hashes.data() + offset, count));
            if (!missing_res) {
                return missing_res.error();
            }
            for (std::string& hash : missing_res.value()) {
                missing_set.insert(std::move(hash));
            }
        }

        std::size_t next_line = start;
        while (next_line < candidate_end) {
            std::vector<json::Value> chunk_lines;
            std::map<std::string, std::string> chunk_objects;
            std::set<std::string> chunk_obj_hashes;
            std::size_t chunk_bytes = 0;

            for (std::size_t i = next_line; i < candidate_end; ++i) {
                std::vector<std::string> line_needed;
                std::set<std::string> line_needed_seen;
                for (const std::string& hash : collect_referenced_hashes(local_lines[i])) {
                    if (missing_set.contains(hash) && !chunk_obj_hashes.contains(hash) &&
                        line_needed_seen.insert(hash).second) {
                        line_needed.push_back(hash);
                    }
                }

                if (chunk_lines.empty()) {
                    std::size_t loaded_for_line = 0;
                    for (const std::string& hash : line_needed) {
                        auto bytes_res = store.get(hash);
                        if (!bytes_res) {
                            return bytes_res.error();
                        }
                        const std::size_t obj_size = bytes_res.value().size();
                        if (obj_size > kMaxObjectBytes) {
                            return make_error(ErrorCode::InvalidArgument,
                                              "history object " + hash +
                                                  " exceeds maximum allowed size");
                        }
                        if (!chunk_objects.empty() &&
                            (chunk_objects.size() >= kMaxObjectsPerRequest ||
                             obj_size > kMaxRawObjectBatchBytes ||
                             chunk_bytes > kMaxRawObjectBatchBytes - obj_size)) {
                            break;
                        }
                        chunk_bytes += obj_size;
                        chunk_obj_hashes.insert(hash);
                        chunk_objects.insert_or_assign(hash, std::move(bytes_res).value());
                        ++loaded_for_line;
                    }
                    if (loaded_for_line == line_needed.size()) {
                        chunk_lines.push_back(local_lines[i]);
                    } else {
                        break;
                    }
                } else {
                    if (chunk_objects.size() + line_needed.size() > kMaxObjectsPerRequest) {
                        break;
                    }
                    std::map<std::string, std::string> line_objects;
                    std::size_t added_bytes = 0;
                    bool fits = true;
                    for (const std::string& hash : line_needed) {
                        auto bytes_res = store.get(hash);
                        if (!bytes_res) {
                            return bytes_res.error();
                        }
                        const std::size_t obj_size = bytes_res.value().size();
                        if (obj_size > kMaxObjectBytes) {
                            return make_error(ErrorCode::InvalidArgument,
                                              "history object " + hash +
                                                  " exceeds maximum allowed size");
                        }
                        if (added_bytes > kMaxRawObjectBatchBytes ||
                            obj_size > kMaxRawObjectBatchBytes - added_bytes ||
                            chunk_bytes > kMaxRawObjectBatchBytes - (added_bytes + obj_size)) {
                            fits = false;
                            break;
                        }
                        added_bytes += obj_size;
                        line_objects.insert_or_assign(hash, std::move(bytes_res).value());
                    }
                    if (!fits) {
                        break;
                    }
                    chunk_bytes += added_bytes;
                    for (auto& [hash, bytes] : line_objects) {
                        chunk_obj_hashes.insert(hash);
                        chunk_objects.insert_or_assign(hash, std::move(bytes));
                    }
                    chunk_lines.push_back(local_lines[i]);
                }
            }

            if (chunk_lines.empty() && chunk_objects.empty()) {
                return make_error(ErrorCode::PlatformFailure,
                                  "history push could not make progress for writer \"" + key +
                                      "\"");
            }

            auto put_res = remote.put(key, chunk_lines, chunk_objects, remote_head);
            if (!put_res) {
                if (put_res.error().code == ErrorCode::Conflict && !retried_conflict) {
                    retried_conflict = true;
                    auto refreshed = remote.heads();
                    if (!refreshed) {
                        return refreshed.error();
                    }
                    const auto found = refreshed.value().find(key);
                    remote_head = found == refreshed.value().end() ? 0 : found->second;
                    break;
                }
                return put_res.error();
            }

            retried_conflict = false;
            report.pushed_lines += put_res.value().appended;
            report.pushed_objects += put_res.value().stored;
            for (const std::string& hash : chunk_obj_hashes) {
                missing_set.erase(hash);
            }
            if (!chunk_lines.empty()) {
                if (put_res.value().total <= remote_head) {
                    return make_error(ErrorCode::PlatformFailure,
                                      "history server did not advance writer \"" + key +
                                          "\" after put");
                }
                remote_head = put_res.value().total;
                next_line = static_cast<std::size_t>(remote_head);
            }
        }
    }
    return {};
}

std::mutex& pull_append_mutex() {
    static std::mutex mutex;
    return mutex;
}

Result<void> pull_writer(Store& store, Remote& remote, const std::string& writer_key,
                         const Writer& writer, std::int64_t remote_head,
                         const std::string& pull_lock_path, SyncReport& report) {
    auto local_lines_res = store.read_log(writer);
    if (!local_lines_res) {
        return local_lines_res.error();
    }
    auto local_count = static_cast<std::int64_t>(local_lines_res.value().size());
    if (remote_head <= local_count) {
        return {};
    }

    const std::string lock_path =
        pull_lock_path.empty() ? store.dir() + "/remote.lock" : pull_lock_path;

    while (local_count < remote_head) {
        const std::int64_t page_start = local_count;
        auto page_res = remote.lines(writer_key, page_start, kDefaultLinesPerRequest);
        if (!page_res) {
            return page_res.error();
        }
        const RemoteLines& page = page_res.value();
        if (page.lines.empty()) {
            break;
        }
        for (const json::Value& line : page.lines) {
            if (!line.is_object()) {
                return make_error(ErrorCode::PlatformFailure,
                                  "history server returned a non-object log line");
            }
        }

        std::vector<std::string> missing_hashes;
        std::set<std::string> seen_hashes;
        for (const json::Value& line : page.lines) {
            for (const std::string& hash : collect_referenced_hashes(line)) {
                if (!store.has(hash) && seen_hashes.insert(hash).second) {
                    missing_hashes.push_back(hash);
                }
            }
        }

        for (const std::string& hash : missing_hashes) {
            auto obj_res = remote.object(hash);
            if (!obj_res) {
                if (obj_res.error().code == ErrorCode::NotFound) {
                    continue;
                }
                return obj_res.error();
            }
            if (sha256_hex(obj_res.value()) != hash) {
                return make_error(ErrorCode::PlatformFailure,
                                  "history object " + hash +
                                      " failed SHA-256 integrity verification");
            }
            auto kept = store.put(obj_res.value());
            if (!kept) {
                return kept.error();
            }
            ++report.pulled_objects;
        }

        {
            std::error_code ec;
            const auto parent = std::filesystem::path(lock_path).parent_path();
            if (!parent.empty()) {
                std::filesystem::create_directories(parent, ec);
            }
            const std::scoped_lock guard(pull_append_mutex());
            auto file_lock = platform::lock_file(lock_path);
            if (!file_lock) {
                return file_lock.error();
            }
            auto current_res = store.read_log(writer);
            if (!current_res) {
                return current_res.error();
            }
            const auto already = static_cast<std::int64_t>(current_res.value().size());
            const auto page_size = static_cast<std::int64_t>(page.lines.size());
            const std::int64_t skip = std::max<std::int64_t>(0, already - page_start);
            for (std::int64_t idx = skip; idx < page_size; ++idx) {
                auto appended = store.append(writer, page.lines[static_cast<std::size_t>(idx)]);
                if (!appended) {
                    return appended.error();
                }
                ++report.pulled_lines;
            }
            local_count = std::max(already, page_start + page_size);
        }

        if (!page.more) {
            break;
        }
    }
    return {};
}

}

std::vector<std::string> collect_referenced_hashes(const json::Value& line) {
    std::vector<std::string> out;
    std::set<std::string> seen;
    if (line.is_object()) {
        if (const json::Value* files = line.find("files"); files != nullptr && files->is_object()) {
            for (const auto& [path, edit] : files->as_object()) {
                (void)path;
                if (edit.is_array()) {
                    for (const json::Value& elem : edit.as_array()) {
                        add_valid_hash(elem, seen, out);
                    }
                } else if (edit.is_object()) {
                    if (const json::Value* before = edit.find("before"); before != nullptr) {
                        add_valid_hash(*before, seen, out);
                    }
                    if (const json::Value* after = edit.find("after"); after != nullptr) {
                        add_valid_hash(*after, seen, out);
                    }
                }
            }
        }
    }
    collect_object_refs(line, seen, out);
    return out;
}

Result<SyncReport> sync_with_remote(Store& store, Remote& remote, const SyncOptions& options) {
    SyncReport report;
    report.remote = remote.where();

    if (options.push) {
        auto remote_heads_res = remote.heads();
        if (!remote_heads_res) {
            return remote_heads_res.error();
        }
        const auto& remote_heads = remote_heads_res.value();

        auto local_writers_res = store.writers();
        if (!local_writers_res) {
            return local_writers_res.error();
        }
        for (const Writer& writer : local_writers_res.value()) {
            if (!is_valid_writer_component(writer.machine) ||
                !is_valid_writer_component(writer.session)) {
                continue;
            }
            if (options.own_writer.has_value() && writer.machine != options.own_writer->machine) {
                continue;
            }
            const auto found = remote_heads.find(writer.key());
            const std::int64_t remote_head = found == remote_heads.end() ? 0 : found->second;
            auto pushed = push_writer(store, remote, writer, remote_head, report);
            if (!pushed) {
                return pushed.error();
            }
        }
    }

    if (options.pull) {
        auto remote_heads_res = remote.heads();
        if (!remote_heads_res) {
            return remote_heads_res.error();
        }
        for (const auto& [writer_key, remote_head] : remote_heads_res.value()) {
            const std::optional<Writer> writer = parse_writer_key(writer_key);
            if (!writer) {
                return make_error(ErrorCode::PlatformFailure,
                                  "invalid history writer key from remote: " + writer_key);
            }
            auto pulled = pull_writer(store, remote, writer_key, *writer, remote_head,
                                      options.pull_lock_path, report);
            if (!pulled) {
                return pulled.error();
            }
        }
    }

    return report;
}

}
