from __future__ import annotations

import os
import sys
from pathlib import Path
import pytest

QA_ROOT = Path(__file__).resolve().parent
if str(QA_ROOT) not in sys.path:
    sys.path.insert(0, str(QA_ROOT))

from common.cache_client import CacheClient
from common.data_loader import load_yaml


@pytest.fixture(scope="session")
def settings() -> dict:
    cfg = load_yaml("config/settings.yaml")
    env_url = os.getenv("CACHE_BASE_URL")
    if env_url:
        cfg["base_url"] = env_url
    return cfg


@pytest.fixture(scope="session")
def client(settings: dict):
    c = CacheClient(base_url=settings["base_url"], timeout_sec=float(settings["timeout_sec"]))
    resp = c.health()
    assert resp.status_code == 200, f"Cache server not ready at {settings['base_url']}: {resp.text}"
    yield c
    c.close()


@pytest.fixture(autouse=True)
def reset_cache(client: CacheClient):
    """Ensure every test starts from a clean cache state."""
    resp = client.clear()
    assert resp.status_code == 200
    yield
