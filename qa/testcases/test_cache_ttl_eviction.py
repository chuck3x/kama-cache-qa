from __future__ import annotations

import time
import allure
import pytest

from common.cache_client import CacheClient
from common.data_loader import load_yaml

CASES = load_yaml("data/cache_cases.yaml")


@allure.epic("KamaCache 服务质量保障")
@allure.feature("TTL 过期与管理接口")
class TestCacheTtlAndAdmin:
    @pytest.mark.regression
    @allure.story("惰性过期：超过 ttl_ms 后 GET 返回 404 且 expirations +1")
    @allure.severity(allure.severity_level.CRITICAL)
    def test_lazy_expiration(self, client: CacheClient) -> None:
        assert client.put_key("ttl_lazy", "temp", ttl_ms=150).status_code == 200
        assert client.get_key("ttl_lazy").status_code == 200

        time.sleep(0.22)
        assert client.get_key("ttl_lazy").status_code == 404
        assert client.metrics().json()["expirations"] == 1

    @pytest.mark.regression
    @allure.story("主动清理：/admin/purge 移除所有过期键")
    @allure.severity(allure.severity_level.NORMAL)
    def test_admin_purge_expired(self, client: CacheClient) -> None:
        assert client.put_key("exp_1", "v1", ttl_ms=100).status_code == 200
        assert client.put_key("exp_2", "v2", ttl_ms=100).status_code == 200
        assert client.put_key("keep", "vk", ttl_ms=10000).status_code == 200

        time.sleep(0.18)
        purge_resp = client.purge()
        assert purge_resp.status_code == 200
        assert purge_resp.json()["expired_removed"] == 2
        assert client.get_key("keep").status_code == 200

    @pytest.mark.regression
    @allure.story("非法 ttl_ms 参数返回 400")
    @pytest.mark.parametrize(
        "case",
        CASES["invalid_ttl_cases"],
        ids=[c["id"] for c in CASES["invalid_ttl_cases"]],
    )
    def test_invalid_ttl_rejected(self, client: CacheClient, case: dict) -> None:
        resp = client.put_key("bad_ttl", "v", ttl_ms=case["ttl_ms"])
        assert resp.status_code == 400

    @pytest.mark.regression
    @allure.story("/admin/clear 清空数据并重置统计")
    def test_admin_clear_resets_state(self, client: CacheClient) -> None:
        assert client.put_key("c1", "v1").status_code == 200
        assert client.get_key("c1").status_code == 200
        assert client.clear().status_code == 200

        metrics = client.metrics().json()
        assert metrics["size"] == 0
        assert metrics["hits"] == 0
        assert metrics["puts"] == 0
