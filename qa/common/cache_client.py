from __future__ import annotations

from urllib.parse import quote
import requests


def encode_cache_path(key: str) -> str:
    """Build URL-encoded /cache/{key} path shared by Pytest and Locust."""
    return f"/cache/{quote(key, safe='')}"


class CacheClient:
    """Reusable HTTP client wrapping all kama-cache-server endpoints."""

    def __init__(self, base_url: str, timeout_sec: float = 5.0) -> None:
        self.base_url = base_url.rstrip("/")
        self.timeout_sec = timeout_sec
        self.session = requests.Session()

    def close(self) -> None:
        self.session.close()

    def health(self) -> requests.Response:
        return self.session.get(f"{self.base_url}/health", timeout=self.timeout_sec)

    def metrics(self) -> requests.Response:
        return self.session.get(f"{self.base_url}/metrics", timeout=self.timeout_sec)

    def purge(self) -> requests.Response:
        return self.session.post(f"{self.base_url}/admin/purge", timeout=self.timeout_sec)

    def clear(self) -> requests.Response:
        return self.session.post(f"{self.base_url}/admin/clear", timeout=self.timeout_sec)

    def put_key(self, key: str, value: str, ttl_ms: int | str | None = None) -> requests.Response:
        params = {"ttl_ms": str(ttl_ms)} if ttl_ms is not None else None
        return self.session.put(
            f"{self.base_url}{encode_cache_path(key)}",
            params=params,
            data=value.encode("utf-8"),
            headers={"Content-Type": "text/plain; charset=utf-8"},
            timeout=self.timeout_sec,
        )

    def get_key(self, key: str) -> requests.Response:
        return self.session.get(
            f"{self.base_url}{encode_cache_path(key)}",
            timeout=self.timeout_sec,
        )

    def delete_key(self, key: str) -> requests.Response:
        return self.session.delete(
            f"{self.base_url}{encode_cache_path(key)}",
            timeout=self.timeout_sec,
        )
