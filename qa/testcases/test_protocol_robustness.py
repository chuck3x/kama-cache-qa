from __future__ import annotations

import socket
from concurrent.futures import ThreadPoolExecutor
from urllib.parse import urlparse

import allure
import pytest
import requests

from common.cache_client import CacheClient


def _send_raw_tcp(base_url: str, payload: bytes) -> bytes:
    parsed = urlparse(base_url)
    host = parsed.hostname or "127.0.0.1"
    port = parsed.port or 8080
    with socket.create_connection((host, port), timeout=3.0) as sock:
        sock.sendall(payload)
        sock.shutdown(socket.SHUT_WR)
        chunks: list[bytes] = []
        while True:
            data = sock.recv(4096)
            if not data:
                break
            chunks.append(data)
        return b"".join(chunks)


@allure.epic("KamaCache 服务质量保障")
@allure.feature("协议健壮性与并发稳定性")
class TestProtocolRobustness:
    @pytest.mark.robustness
    @allure.story("畸形请求、半包与超大请求体防御")
    @pytest.mark.parametrize(
        "raw, expected_status",
        [
            (b"GARBAGE_LINE\r\n\r\n", b"400 Bad Request"),
            (b"GET /health HTTP/2.0\r\n\r\n", b"400 Bad Request"),
            (b"PUT /cache/x HTTP/1.1\r\nContent-Length: 50\r\n\r\nshort", b"400 Bad Request"),
            (b"PUT /cache/big HTTP/1.1\r\nContent-Length: 99999999\r\n\r\n", b"413 Payload Too Large"),
            (b"GET /cache/bad%ZZ HTTP/1.1\r\n\r\n", b"400 Bad Request"),
        ],
        ids=["garbage", "http2_rejected", "incomplete_body", "oversized_body", "bad_percent_escape"],
    )
    def test_malformed_raw_packets(self, settings: dict, raw: bytes, expected_status: bytes) -> None:
        resp = _send_raw_tcp(settings["base_url"], raw)
        assert expected_status in resp

    @pytest.mark.robustness
    @allure.story("异常路径与不支持的 HTTP 方法")
    def test_http_error_routes_and_methods(self, settings: dict) -> None:
        base = settings["base_url"].rstrip("/")
        assert requests.post(f"{base}/health", timeout=5).status_code == 405
        assert requests.get(f"{base}/admin/clear", timeout=5).status_code == 405
        assert requests.put(f"{base}/cache/", data=b"x", timeout=5).status_code == 400
        assert requests.post(f"{base}/cache/foo", data=b"x", timeout=5).status_code == 405
        assert requests.get(f"{base}/unknown/route", timeout=5).status_code == 404

    @pytest.mark.robustness
    @allure.story("多线程并发读写烟雾测试")
    def test_concurrent_clients(self, settings: dict, client: CacheClient) -> None:
        base = settings["base_url"].rstrip("/")

        def worker(tid: int) -> None:
            local_client = CacheClient(base_url=base, timeout_sec=5.0)
            try:
                for i in range(40):
                    k = f"conc_{tid}_{i}"
                    v = f"val_{tid}_{i}"
                    assert local_client.put_key(k, v).status_code == 200
                    resp = local_client.get_key(k)
                    assert resp.status_code == 200
                    assert resp.json()["value"] == v
            finally:
                local_client.close()

        with ThreadPoolExecutor(max_workers=8) as pool:
            futures = [pool.submit(worker, t) for t in range(8)]
            for fut in futures:
                fut.result()

        assert client.health().status_code == 200
