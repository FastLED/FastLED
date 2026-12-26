"""Shutting a sketch down while it starts, and starting the next one."""

import pytest
from playwright.sync_api import Page

from ci.tests.test_wasm_react_frontend import (  # noqa: F401  (pytest fixtures)
    browser_page,
    built_dist,
    fresh_page,
    mock_server_url,
)
from ci.tests.test_wasm_ui_recording import sketch  # noqa: F401  (pytest fixture)


pytestmark = pytest.mark.slow

# Notes every message each worker is sent, and starts a sketch that is shut
# down and followed by another one at the moment `interrupt` chooses.
START_TWICE = """async (interrupt) => {
  const runtime = window.fastLEDRuntime;
  const post = Worker.prototype.postMessage;
  Worker.prototype.postMessage = function (message, ...rest) {
    (this.sent ??= []).push(message.type);
    return post.call(this, message, ...rest);
  };
  const attach = () => runtime.attachCanvas(document.createElement('canvas'));
  const fetchNow = window.fetch;
  let release = () => {};
  const loading = new Promise((reached) => {
    if (interrupt !== 'loading files') return reached();
    const gate = new Promise((open) => { release = open; });
    window.fetch = async (...args) => {
      window.fetch = fetchNow;
      reached();
      await gate;
      return fetchNow(...args);
    };
  });
  try {
    const first = attach();
    // A start that fails early never fetches a file.
    const reached = await Promise.race([loading.then(() => true), first.then(() => false)]);
    if (!reached) throw new Error(`the first start ended before ${interrupt}`);
    runtime.dispose();
    const second = attach();
    const worker = runtime.worker;
    if (interrupt === 'loading files') await second;
    release();
    await Promise.all([first, second]);
    return {
      kept: runtime.worker === worker,
      ready: runtime.isSketchReady,
      starts: worker.sent.filter((type) => type === 'start').length,
    };
  } finally {
    Worker.prototype.postMessage = post;
    window.fetch = fetchNow;
  }
}"""


@pytest.mark.parametrize("interrupt", ["initializing", "loading files"])
def test_a_shut_down_start_leaves_the_next_sketch_alone(
    sketch: Page,  # noqa: F811
    interrupt: str,
) -> None:
    assert sketch.evaluate(START_TWICE, interrupt) == {
        "kept": True,
        "ready": True,
        "starts": 1,
    }
