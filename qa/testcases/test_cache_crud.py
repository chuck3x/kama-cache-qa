from __future__ import annotations

import allure
import pytest
from jsonschema import validate

from common.cache_client import CacheClient
from common.data_loader import load_yaml

CASES = load_yaml("data/cache_cases.yaml")

HEALTH_SCHEMA = {
    "type": "object",
    "required": ["status", "policy", "capacity", "shards"],
    "properties": {
        "status": {"const": "ok"},
        "policy": {"enum": ["lru", "lfu", "arc"]},
        "capacity": {"type": "integer", "minimum": 0},
        "shards": {"type": "integer", "minimum": 1},
    },
}

METRICS_SCHEMA = {
    "type": "object",
    "required": [
        "policy",
        "shards",
        "size",
        "capacity",
        "hits",
        "misses",
        "hit_rate",
        "puts",
        "evictions",
        "expirations",
        "removes",
    ],
    "properties": {
        "policy": {"enum": ["lru", "lfu", "arc"]},
        "shards": {"type": "integer", "minimum": 1},
        "size": {"type": "integer", "minimum": 0},
        "capacity": {"type": "integer", "minimum": 0},
        "hits": {"type": "integer", "minimum": 0},
        "misses": {"type": "integer", "minimum": 0},
        "hit_rate": {"type": "number", "minimum": 0.0, "maximum": 1.0},
        "puts": {"type": "integer", "minimum": 0},
        "evictions": {"type": "integer", "minimum": 0},
        "expirations": {"type": "integer", "minimum": 0},
        "removes": {"type": "integer", "minimum": 0},
    },
}


@allure.epic("KamaCache 服务质量保障")
@allure.feature("基础健康检查与指标接口")
class TestServiceEndpoints:
    @pytest.mark.smoke
    @allure.story("健康检查 Schema 校验")
    @allure.severity(allure.severity_level.BLOCKER)
    def test_health_schema(self, client: CacheClient) -> None:
        resp = client.health()
        assert resp.status_code == 200
        validate(instance=resp.json(), schema=HEALTH_SCHEMA)

    @pytest.mark.smoke
    @allure.story("指标接口 Schema 与计数器联动")
    @allure.severity(allure.severity_level.CRITICAL)
    def test_metrics_schema_and_counters(self, client: CacheClient) -> None:
        assert client.put_key("m1", "v1").status_code == 200
        assert client.get_key("m1").status_code == 200
        assert client.get_key("m_missing").status_code == 404
        assert client.delete_key("m1").status_code == 200

        resp = client.metrics()
        assert resp.status_code == 200
        body = resp.json()
        validate(instance=body, schema=METRICS_SCHEMA)
        assert body["puts"] == 1
        assert body["hits"] == 1
        assert body["misses"] == 1
        assert body["removes"] == 1
        assert body["size"] == 0
        assert body["hit_rate"] == pytest.approx(0.5, abs=1e-6)


@allure.epic("KamaCache 服务质量保障")
@allure.feature("核心 KV CRUD 接口")
class TestCacheCrud:
    @pytest.mark.smoke
    @pytest.mark.regression
    @allure.story("参数化写入/读取/覆盖/删除")
    @allure.severity(allure.severity_level.CRITICAL)
    @pytest.mark.parametrize(
        "case",
        CASES["valid_kv_cases"],
        ids=[c["id"] for c in CASES["valid_kv_cases"]],
    )
    def test_put_get_overwrite_delete(self, client: CacheClient, case: dict) -> None:
        key = case["key"]
        value = case["value"]

        with allure.step(f"PUT 写入键 {key}"):
            put_resp = client.put_key(key, value)
            assert put_resp.status_code == 200
            assert put_resp.json()["key"] == key

        with allure.step(f"GET 读取并校验值"):
            get_resp = client.get_key(key)
            assert get_resp.status_code == 200
            assert get_resp.json() == {"key": key, "value": value}

        with allure.step("覆盖写入新值并校验"):
            new_val = value + "_updated"
            assert client.put_key(key, new_val).status_code == 200
            assert client.get_key(key).json()["value"] == new_val

        with allure.step("DELETE 删除并确认返回 404"):
            assert client.delete_key(key).status_code == 200
            assert client.delete_key(key).status_code == 404
            assert client.get_key(key).status_code == 404
