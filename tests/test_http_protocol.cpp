#include "http_protocol.hpp"
#include "sharded_cache.hpp"

#include <gtest/gtest.h>

#include <string>

using kamacache::HttpRequest;
using kamacache::HttpResponse;
using kamacache::ParseStatus;
using kamacache::PolicyType;
using kamacache::ShardedCache;
using kamacache::dispatch_cache_request;
using kamacache::json_escape;
using kamacache::parse_http_request;
using kamacache::url_decode;

TEST(HttpProtocolTest, ParsesValidPutRequestWithQueryAndBody) {
    const std::string raw =
        "PUT /cache/user%201?ttl_ms=5000 HTTP/1.1\r\n"
        "Host: localhost:8080\r\n"
        "Content-Length: 11\r\n"
        "\r\n"
        "hello world";

    HttpRequest req;
    ASSERT_EQ(parse_http_request(raw, req), ParseStatus::OK);
    EXPECT_EQ(req.method, "PUT");
    EXPECT_EQ(req.path, "/cache/user%201");
    ASSERT_EQ(req.query_params.count("ttl_ms"), 1u);
    EXPECT_EQ(req.query_params.at("ttl_ms"), "5000");
    EXPECT_EQ(req.body, "hello world");
}

TEST(HttpProtocolTest, DetectsIncompletePackets) {
    HttpRequest req;
    EXPECT_EQ(parse_http_request("GET /health HTTP/1.1\r\nHost: a", req), ParseStatus::INCOMPLETE);

    const std::string partial_body =
        "PUT /cache/k HTTP/1.1\r\n"
        "Content-Length: 10\r\n"
        "\r\n"
        "1234";
    EXPECT_EQ(parse_http_request(partial_body, req), ParseStatus::INCOMPLETE);
}

TEST(HttpProtocolTest, RejectsMalformedAndOversizedRequests) {
    HttpRequest req;
    EXPECT_EQ(parse_http_request("BADREQUESTLINE\r\n\r\n", req), ParseStatus::BAD_REQUEST);
    EXPECT_EQ(parse_http_request("get /health HTTP/1.1\r\n\r\n", req), ParseStatus::BAD_REQUEST);
    EXPECT_EQ(parse_http_request("GET health HTTP/1.1\r\n\r\n", req), ParseStatus::BAD_REQUEST);
    EXPECT_EQ(parse_http_request("GET /health HTTP/2.0\r\n\r\n", req), ParseStatus::BAD_REQUEST);
    EXPECT_EQ(parse_http_request("GET /health HTTP/1.1\r\nContent-Length: -5\r\n\r\n", req),
              ParseStatus::BAD_REQUEST);
    EXPECT_EQ(parse_http_request("GET /health HTTP/1.1\r\nContent-Length: abc\r\n\r\n", req),
              ParseStatus::BAD_REQUEST);
    EXPECT_EQ(parse_http_request("GET /health HTTP/1.1\r\nBrokenHeader\r\n\r\n", req),
              ParseStatus::BAD_REQUEST);

    const std::string too_big =
        "PUT /cache/big HTTP/1.1\r\n"
        "Content-Length: 100\r\n"
        "\r\n";
    EXPECT_EQ(parse_http_request(too_big, req, 1024, 10), ParseStatus::PAYLOAD_TOO_LARGE);

    const std::string big_header(200, 'A');
    EXPECT_EQ(parse_http_request(big_header, req, 64, 1024), ParseStatus::BAD_REQUEST);
}

TEST(HttpProtocolTest, UrlDecodeAndJsonEscape) {
    std::string out;
    ASSERT_TRUE(url_decode("a%20b%2Fc", out));
    EXPECT_EQ(out, "a b/c");
    EXPECT_FALSE(url_decode("bad%2", out));
    EXPECT_FALSE(url_decode("bad%ZZ", out));
    EXPECT_FALSE(url_decode("null%00byte", out));

    EXPECT_EQ(json_escape("a\"b\\c\n\t"), "a\\\"b\\\\c\\n\\t");
}

TEST(HttpDispatchTest, EndToEndRoutesAndErrors) {
    ShardedCache<std::string, std::string> cache(8, 2, PolicyType::LRU);

    HttpRequest req;
    req.method = "GET";
    req.path = "/health";
    EXPECT_EQ(dispatch_cache_request(req, cache).status_code, 200);

    req.method = "POST";
    req.path = "/health";
    EXPECT_EQ(dispatch_cache_request(req, cache).status_code, 405);

    req.method = "PUT";
    req.path = "/cache/";
    EXPECT_EQ(dispatch_cache_request(req, cache).status_code, 400);

    req.method = "PUT";
    req.path = "/cache/foo";
    req.query_params["ttl_ms"] = "-1";
    EXPECT_EQ(dispatch_cache_request(req, cache).status_code, 400);

    req.query_params.clear();
    req.body = "line1\n\"line2\"";
    EXPECT_EQ(dispatch_cache_request(req, cache).status_code, 200);

    req.method = "GET";
    req.body.clear();
    const HttpResponse get_ok = dispatch_cache_request(req, cache);
    EXPECT_EQ(get_ok.status_code, 200);
    EXPECT_NE(get_ok.body.find("line1\\n\\\"line2\\\""), std::string::npos);

    req.method = "POST";
    req.path = "/cache/foo";
    EXPECT_EQ(dispatch_cache_request(req, cache).status_code, 405);

    req.method = "DELETE";
    req.path = "/cache/foo";
    EXPECT_EQ(dispatch_cache_request(req, cache).status_code, 200);
    EXPECT_EQ(dispatch_cache_request(req, cache).status_code, 404);

    req.method = "GET";
    req.path = "/nonexistent";
    EXPECT_EQ(dispatch_cache_request(req, cache).status_code, 404);
}
