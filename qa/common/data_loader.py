from __future__ import annotations

from pathlib import Path
from typing import Any
import yaml

QA_ROOT = Path(__file__).resolve().parent.parent


def load_yaml(relative_path: str) -> Any:
    path = QA_ROOT / relative_path
    with path.open("r", encoding="utf-8") as fh:
        return yaml.safe_load(fh)
