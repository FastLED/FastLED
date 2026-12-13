"""Typed JSON access, so parsed payloads are never ``Any``.

``json.loads`` returns ``Any``, which basedpyright's ``reportAny`` bans in
``ci/`` (see ci/lint/basedpyright_any.py). Parse with :func:`load_json`, then read
fields through the ``get_*`` helpers, which narrow with ``isinstance`` and
fall back to an empty value instead of raising. Convert to a dataclass at the
boundary rather than passing raw dicts around.
"""

from __future__ import annotations

import json
from typing import TypeAlias, cast


# Quoted so the recursive alias works on Python 3.10.
JsonValue: TypeAlias = (
    "None | bool | int | float | str | list[JsonValue] | dict[str, JsonValue]"
)
JsonObject: TypeAlias = "dict[str, JsonValue]"


def load_json(text: str) -> JsonValue:
    """Parse JSON text; invalid or empty input yields None."""
    if not text.strip():
        return None
    try:
        return cast(JsonValue, json.loads(text))
    except json.JSONDecodeError:
        return None


def as_object(value: JsonValue) -> JsonObject:
    """The value if it is a JSON object, else an empty one."""
    return value if isinstance(value, dict) else {}


def get_object(obj: JsonObject, key: str) -> JsonObject:
    return as_object(obj.get(key))


def get_str(obj: JsonObject, key: str, default: str = "") -> str:
    value = obj.get(key)
    return value if isinstance(value, str) else default


def get_bool(obj: JsonObject, key: str, default: bool = False) -> bool:
    value = obj.get(key)
    return value if isinstance(value, bool) else default


def get_str_list(obj: JsonObject, key: str) -> list[str]:
    value = obj.get(key)
    if not isinstance(value, list):
        return []
    return [v for v in value if isinstance(v, str)]
