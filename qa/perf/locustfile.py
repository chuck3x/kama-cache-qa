from __future__ import annotations

import random
import sys
from pathlib import Path

from locust import HttpUser, between, task

QA_ROOT = Path(__file__).resolve().parent.parent
if str(QA_ROOT) not in sys.path:
    sys.path.insert(0, str(QA_ROOT))

from common.cache_client import encode_cache_path


class CacheWorkloadUser(HttpUser):
    """Mixed read/write Locust workload reusing the shared route encoder."""

    wait_time = between(0.01, 0.05)
    keyspace = 500

    def on_start(self) -> None:
        # Warm a small set of hot keys so read traffic sees realistic hits.
        for i in range(20):
            key = f"hot_{i}"
            self.client.put(encode_cache_path(key), data=f"seed_{i}", name="/cache/[key] (warm)")

    @task(7)
    def get_hot_key(self) -> None:
        # 80% reads skew toward top 20% keys.
        if random.random() < 0.8:
            key = f"hot_{random.randint(0, 99)}"
        else:
            key = f"cold_{random.randint(0, self.keyspace)}"
        with self.client.get(encode_cache_path(key), name="/cache/[key] GET", catch_response=True) as resp:
            if resp.status_code in (200, 404):
                resp.success()
            else:
                resp.failure(f"Unexpected status: {resp.status_code}")

    @task(2)
    def put_key(self) -> None:
        key = f"hot_{random.randint(0, 99)}"
        self.client.put(
            encode_cache_path(key),
            data=f"payload_{random.randint(1, 10000)}",
            name="/cache/[key] PUT",
        )

    @task(1)
    def read_metrics(self) -> None:
        self.client.get("/metrics", name="/metrics GET")
