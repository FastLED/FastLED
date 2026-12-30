"""Check driver selection in the symbols of a freshly linked sketch."""

from collections.abc import Collection

from ci.util.paths import PROJECT_ROOT


# On C6 the default PARLIO driver handles both clockless and clocked strips.
_PARLIO_ONLY = {
    (PROJECT_ROOT / "examples" / name).resolve() for name in ("Blink", "Apa102")
}
_OTHER_DRIVERS = {
    "rmt_new_tx_channel": "RMT",
    "spi_bus_initialize": "SPI",
}


def requires_parlio_only(board: str, example: str) -> bool:
    """Match repository sketches, including absolute paths from batch builds."""
    return (
        board == "esp32c6"
        and (PROJECT_ROOT / "examples" / example).resolve() in _PARLIO_ONLY
    )


def linked_drivers_error(
    symbols: Collection[str], board: str, example: str
) -> str | None:
    """Report missing or unused drivers for the default build (#5803)."""
    if not requires_parlio_only(board, example):
        return None
    if "parlio_new_tx_unit" not in symbols:
        return "does not link the PARLIO driver"
    extra: list[str] = [
        name for symbol, name in _OTHER_DRIVERS.items() if symbol in symbols
    ]
    if extra:
        return f"links {' and '.join(extra)}, but uses only PARLIO"
    return None
