#include "http_protocol.hpp"

#include <cctype>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <sstream>

namespace kamacache {
namespace {

std::string trim_ows(std::string_view sv) {
    size_t start = 0;
    while (start < sv.size() && (sv[start] == ' ' || sv[start] == '\t' || sv[start] == '\r')) {
        ++start;
    }
    size_t end = sv.size();
    while (end > start && (sv[end - 1] == ' ' || sv[end - 1] == '\t' || sv[end - 1] == '\r')) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char ch : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

bool is_valid_method(std::string_view method) {
    if (method.empty() || method.size() > 16) {
        return false;
    }
    for (char ch : method) {
        if (ch < 'A' || ch > 'Z') {
            return false;
        }
    }
    return true;
}

int hex_digit(char ch) {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return 10 + (ch - 'a');
    }
    if (ch >= 'A' && ch <= 'F') {
        return 10 + (ch - 'A');
    }
    return -1;
}

bool parse_strict_uint64(std::string_view sv, uint64_t& out) {
    if (sv.empty()) {
        return false;
    }
    uint64_t val = 0;
    for (char ch : sv) {
        if (ch < '0' || ch > '9') {
            return false;
        }
        const uint64_t digit = static_cast<uint64_t>(ch - '0');
        if (val > (std::numeric_limits<uint64_t>::max() - digit) / 10) {
            return false;
        }
        val = val * 10 + digit;
    }
    out = val;
    return true;
}

bool parse_query_params(std::string_view query, std::unordered_map<std::string, std::string>& params) {
    params.clear();
    if (query.empty()) {
        return true;
    }
    size_t pos = 0;
    while (pos <= query.size()) {
        const size_t amp = query.find('&', pos);
        const std::string_view pair = (amp == std::string_view::npos)
            ? query.substr(pos)
            : query.substr(pos, amp - pos);
        if (!pair.empty()) {
            const size_t eq = pair.find('=');
            std::string raw_k(eq == std::string_view::npos ? pair : pair.substr(0, eq));
            std::string raw_v(eq == std::string_view::npos ? std::string_view{} : pair.substr(eq + 1));
            std::string k;
            std::string v;
            if (!url_decode(raw_k, k) || !url_decode(raw_v, v)) {
                return false;
            }
            params[std::move(k)] = std::move(v);
        }
        if (amp == std::string_view::npos) {
            break;
        }
        pos = amp + 1;
    }
    return true;
}

} // namespace

std::string HttpResponse::serialize() const {
    std::ostringstream oss;
    oss << "HTTP/1.1 " << status_code << ' ' << reason << "\r\n"
        << "Content-Type: " << content_type << "\r\n"
        << "Content-Length: " << body.size() << "\r\n"
        << "Connection: close\r\n"
        << "\r\n"
        << body;
    return oss.str();
}

bool url_decode(std::string_view in, std::string& out) {
    out.clear();
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        const char ch = in[i];
        if (ch == '%') {
            if (i + 2 >= in.size()) {
                return false;
            }
            const int hi = hex_digit(in[i + 1]);
            const int lo = hex_digit(in[i + 2]);
            if (hi < 0 || lo < 0) {
                return false;
            }
            const unsigned char decoded = static_cast<unsigned char>((hi << 4) | lo);
            if (decoded == '\0') {
                return false;
            }
            out.push_back(static_cast<char>(decoded));
            i += 2;
        } else if (ch == '\0') {
            return false;
        } else {
            out.push_back(ch);
        }
    }
    return true;
}

std::string json_escape(std::string_view in) {
    std::ostringstream oss;
    for (unsigned char ch : in) {
        switch (ch) {
            case '"':
                oss << "\\\"";
                break;
            case '\\':
                oss << "\\\\";
                break;
            case '\b':
                oss << "\\b";
                break;
            case '\f':
                oss << "\\f";
                break;
            case '\n':
                oss << "\\n";
                break;
            case '\r':
                oss << "\\r";
                break;
            case '\t':
                oss << "\\t";
                break;
            default:
                if (ch < 0x20) {
                    oss << "\\u" << std::hex << std::setw(4) << std::setfill('0')
                        << static_cast<unsigned int>(ch) << std::dec;
                } else {
                    oss << static_cast<char>(ch);
                }
                break;
        }
    }
    return oss.str();
}

HttpResponse make_json_error(int status_code, std::string_view reason, std::string_view message) {
    HttpResponse resp;
    resp.status_code = status_code;
    resp.reason = std::string(reason);
    resp.body = std::string("{\"error\":\"") + json_escape(message) + "\"}";
    return resp;
}

ParseStatus parse_http_request(std::string_view raw,
                               HttpRequest& out,
                               size_t max_header_bytes,
                               size_t max_body_bytes) {
    out = HttpRequest{};

    const size_t header_end = raw.find("\r\n\r\n");
    if (header_end == std::string_view::npos) {
        if (raw.size() > max_header_bytes) {
            return ParseStatus::BAD_REQUEST;
        }
        return ParseStatus::INCOMPLETE;
    }
    if (header_end > max_header_bytes) {
        return ParseStatus::BAD_REQUEST;
    }

    const std::string_view header_block = raw.substr(0, header_end);
    const size_t line_end = header_block.find("\r\n");
    const std::string_view request_line = (line_end == std::string_view::npos)
        ? header_block
        : header_block.substr(0, line_end);

    const size_t sp1 = request_line.find(' ');
    if (sp1 == std::string_view::npos) {
        return ParseStatus::BAD_REQUEST;
    }
    const size_t sp2 = request_line.find(' ', sp1 + 1);
    if (sp2 == std::string_view::npos) {
        return ParseStatus::BAD_REQUEST;
    }
    if (request_line.find(' ', sp2 + 1) != std::string_view::npos) {
        return ParseStatus::BAD_REQUEST;
    }

    out.method = std::string(request_line.substr(0, sp1));
    out.target = std::string(request_line.substr(sp1 + 1, sp2 - sp1 - 1));
    out.version = std::string(request_line.substr(sp2 + 1));

    if (!is_valid_method(out.method) || out.target.empty() || out.target[0] != '/') {
        return ParseStatus::BAD_REQUEST;
    }
    if (out.version != "HTTP/1.0" && out.version != "HTTP/1.1") {
        return ParseStatus::BAD_REQUEST;
    }

    const size_t qmark = out.target.find('?');
    if (qmark == std::string::npos) {
        out.path = out.target;
        out.query.clear();
    } else {
        out.path = out.target.substr(0, qmark);
        out.query = out.target.substr(qmark + 1);
        if (!parse_query_params(out.query, out.query_params)) {
            return ParseStatus::BAD_REQUEST;
        }
    }

    // Parse headers
    if (line_end != std::string_view::npos) {
        size_t pos = line_end + 2;
        while (pos < header_block.size()) {
            const size_t next = header_block.find("\r\n", pos);
            const std::string_view line = (next == std::string_view::npos)
                ? header_block.substr(pos)
                : header_block.substr(pos, next - pos);
            const size_t colon = line.find(':');
            if (colon == std::string_view::npos || colon == 0) {
                return ParseStatus::BAD_REQUEST;
            }
            std::string key = to_lower_ascii(trim_ows(line.substr(0, colon)));
            std::string val = trim_ows(line.substr(colon + 1));
            out.headers[std::move(key)] = std::move(val);
            if (next == std::string_view::npos) {
                break;
            }
            pos = next + 2;
        }
    }

    // Content-Length handling
    size_t content_length = 0;
    if (auto cl_it = out.headers.find("content-length"); cl_it != out.headers.end()) {
        uint64_t parsed = 0;
        if (!parse_strict_uint64(cl_it->second, parsed)) {
            return ParseStatus::BAD_REQUEST;
        }
        if (parsed > max_body_bytes) {
            return ParseStatus::PAYLOAD_TOO_LARGE;
        }
        content_length = static_cast<size_t>(parsed);
    }

    const size_t body_start = header_end + 4;
    if (raw.size() - body_start < content_length) {
        return ParseStatus::INCOMPLETE;
    }

    out.body = std::string(raw.substr(body_start, content_length));
    return ParseStatus::OK;
}

HttpResponse dispatch_cache_request(const HttpRequest& req, ShardedCache<std::string, std::string>& cache) {
    if (req.path == "/health") {
        if (req.method != "GET") {
            return make_json_error(405, "Method Not Allowed", "only GET is allowed on /health");
        }
        std::ostringstream oss;
        oss << "{\"status\":\"ok\",\"policy\":\"" << policy_to_string(cache.policy())
            << "\",\"capacity\":" << cache.total_capacity()
            << ",\"shards\":" << cache.shard_count() << "}";
        return HttpResponse{200, "OK", "application/json; charset=utf-8", oss.str()};
    }

    if (req.path == "/metrics") {
        if (req.method != "GET") {
            return make_json_error(405, "Method Not Allowed", "only GET is allowed on /metrics");
        }
        const CacheStats st = cache.stats();
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(6)
            << "{\"policy\":\"" << policy_to_string(cache.policy())
            << "\",\"shards\":" << cache.shard_count()
            << ",\"size\":" << st.size
            << ",\"capacity\":" << st.capacity
            << ",\"hits\":" << st.hits
            << ",\"misses\":" << st.misses
            << ",\"hit_rate\":" << st.hit_rate()
            << ",\"puts\":" << st.puts
            << ",\"evictions\":" << st.evictions
            << ",\"expirations\":" << st.expirations
            << ",\"removes\":" << st.removes << "}";
        return HttpResponse{200, "OK", "application/json; charset=utf-8", oss.str()};
    }

    if (req.path == "/admin/purge") {
        if (req.method != "POST") {
            return make_json_error(405, "Method Not Allowed", "only POST is allowed on /admin/purge");
        }
        const size_t removed = cache.purge_expired();
        std::ostringstream oss;
        oss << "{\"status\":\"purged\",\"expired_removed\":" << removed << "}";
        return HttpResponse{200, "OK", "application/json; charset=utf-8", oss.str()};
    }

    if (req.path == "/admin/clear") {
        if (req.method != "POST") {
            return make_json_error(405, "Method Not Allowed", "only POST is allowed on /admin/clear");
        }
        cache.clear();
        return HttpResponse{200, "OK", "application/json; charset=utf-8", "{\"status\":\"cleared\"}"};
    }

    constexpr std::string_view kCachePrefix = "/cache/";
    if (req.path.compare(0, kCachePrefix.size(), kCachePrefix) == 0) {
        const std::string_view encoded_key = std::string_view(req.path).substr(kCachePrefix.size());
        if (encoded_key.empty()) {
            return make_json_error(400, "Bad Request", "cache key must not be empty");
        }
        std::string key;
        if (!url_decode(encoded_key, key) || key.empty()) {
            return make_json_error(400, "Bad Request", "invalid percent-encoding in cache key");
        }

        if (req.method == "PUT") {
            uint64_t ttl_ms = 0;
            if (auto ttl_it = req.query_params.find("ttl_ms"); ttl_it != req.query_params.end()) {
                if (!parse_strict_uint64(ttl_it->second, ttl_ms)) {
                    return make_json_error(400, "Bad Request", "ttl_ms must be a non-negative integer");
                }
                constexpr uint64_t kMaxTtlMs = 30ULL * 24 * 60 * 60 * 1000; // 30 days
                if (ttl_ms > kMaxTtlMs) {
                    return make_json_error(400, "Bad Request", "ttl_ms exceeds maximum allowed value");
                }
            }
            cache.put(key, req.body, std::chrono::milliseconds{static_cast<int64_t>(ttl_ms)});
            std::ostringstream oss;
            oss << "{\"status\":\"stored\",\"key\":\"" << json_escape(key)
                << "\",\"ttl_ms\":" << ttl_ms << "}";
            return HttpResponse{200, "OK", "application/json; charset=utf-8", oss.str()};
        }

        if (req.method == "GET") {
            std::string value;
            if (!cache.get(key, value)) {
                return make_json_error(404, "Not Found", "key not found");
            }
            std::ostringstream oss;
            oss << "{\"key\":\"" << json_escape(key)
                << "\",\"value\":\"" << json_escape(value) << "\"}";
            return HttpResponse{200, "OK", "application/json; charset=utf-8", oss.str()};
        }

        if (req.method == "DELETE") {
            if (!cache.remove(key)) {
                return make_json_error(404, "Not Found", "key not found");
            }
            std::ostringstream oss;
            oss << "{\"status\":\"deleted\",\"key\":\"" << json_escape(key) << "\"}";
            return HttpResponse{200, "OK", "application/json; charset=utf-8", oss.str()};
        }

        return make_json_error(405, "Method Not Allowed", "method not allowed on /cache/{key}");
    }

    return make_json_error(404, "Not Found", "route not found");
}

} // namespace kamacache
