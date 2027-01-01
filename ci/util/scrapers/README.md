# FastLED Web Scrapers

This directory contains web scraping tools for testing and capturing screenshots from the online FastLED tool.

## Contents

- **`scrape_festival_stick.py`** - Main web scraping script that navigates to the online FastLED tool and captures screenshots
- **`run_fastled_scraper.py`** - Utility script that runs the scraper
- **`screenshots/`** - Directory containing captured screenshots with timestamps
- **`fastled_python_investigation.md`** - Comprehensive documentation of the investigation and implementation

## Quick Start

### Run from project root:
```bash
# Basic usage
uv run python ci/util/scrapers/scrape_festival_stick.py

# Through the utility script
uv run python ci/util/scrapers/run_fastled_scraper.py
```

The utility script accepts `--example`, `--headless` and `--timeout` but does not
pass them to the scraper yet. The scraper always opens a visible browser, so it
needs a display.

### Run from scrapers directory:
```bash
cd ci/util/scrapers
uv run python scrape_festival_stick.py
uv run python run_fastled_scraper.py --help
```

## Features

- **Automated browser navigation** to https://fastled.onrender.com/docs
- **Smart element detection** for FastLED interface components
- **Screenshot capture** with timestamp organization
- **File upload attempts** for FastLED examples
- **Error handling** with debug screenshots
- **Visible browser only**; headless mode is not implemented

## Requirements

The scrapers use the existing FastLED Python environment with:
- `playwright` for browser automation
- Python dependencies from `pyproject.toml`
- Automatic Playwright browser installation

## Integration

These scrapers are integrated with the FastLED CI infrastructure and complement the existing web testing in `ci/wasm_test.py`.

For detailed information, see `fastled_python_investigation.md`.
