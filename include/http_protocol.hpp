#pragma once

#include "sharded_cache.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>

namespace kamacache {

struct HttpRequest {
    std::string method;
    std::string target;
    std::string path;
    std::string query;
    std::string version;
    std::unordered_map<std::string, std::string> headers; // lowercase keys
    std::unordered_map<std::string, std::string> query_params;
    std::string body;
};

struct HttpResponse {
    int status_code = 200;
    std::string reason = "OK";
    std::string content_type = "application/json; charset=utf-8";
    std::string body;

    std::string serialize() const;
};

enum class ParseStatus {
    OK,
    INCOMPLETE,
    BAD_REQUEST,
    PAYLOAD_TOO_LARGE,
};

constexpr size_t kDefaultMaxHeaderBytes = 16 * 1024;
constexpr size_t kDefaultMaxBodyBytes = 1024 * 1024; // 1 MiB

// Pure parsing helpers (unit-test friendly).
ParseStatus parse_http_request(std::string_view raw,
                               HttpRequest& out,
                               size_t max_header_bytes = kDefaultMaxHeaderBytes,
                               size_t max_body_bytes = kDefaultMaxBodyBytes);

bool url_decode(std::string_view in, std::string& out);

std::string json_escape(std::string_view in);

HttpResponse make_json_error(int status_code, std::string_view reason, std::string_view message);

HttpResponse dispatch_cache_request(const HttpRequest& req, ShardedCache<std::string, std::string>& cache);

} // namespace kamacache
