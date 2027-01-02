// Emscripten --js-library side file for FastLED WASM bindings.
//
// These functions were previously embedded via EM_ASM/EM_JS which caused
// wasm-dependent ASM_CONST offset tables in the JS glue output, making it
// impossible to cache the JS glue across sketch rebuilds.
//
// By moving them here, the JS glue is 100% deterministic for a given set of
// link flags, enabling fast incremental linking (wasm-ld only + cached JS).

addToLibrary({
  js_post_ui_elements: function(jsonStrPtr) {
    try {
      var jsonStr = UTF8ToString(jsonStrPtr);
      var uiElements = JSON.parse(jsonStr);
      postMessage({
        type: 'ui_elements_add',
        payload: { elements: uiElements }
      });
    } catch (error) {
      console.error('Error posting UI message from worker:', error);
    }
  },

  // Fetch runs on its dedicated helper pthread, never a main-thread proxy.
  js_fetch_async__deps: ['malloc', 'free', '$UTF8ToString', '$lengthBytesUTF8', '$stringToUTF8',
    'js_fetch_success_callback', 'js_fetch_error_callback'],
  js_fetch_async: function(requestId, urlPtr, methodPtr, headersPtr, bodyPtr, bodySize,
                           timeoutMs, bodyLimit, headerLimit) {
    var finished = false;
    var timer;
    var controller;
    // Numeric, fixed diagnostics: no URL, credentials, or server data in errors.
    function fail(code) {
      if (finished) return;
      finished = true;
      clearTimeout(timer);
      _js_fetch_error_callback(requestId, code);
    }
    try {
      controller = new AbortController();
      timer = setTimeout(function() {
        fail(2);
        controller.abort();
      }, timeoutMs > 0 ? timeoutMs : 5000);
      var headers = [];
      var fields = UTF8ToString(headersPtr).split('\n');
      for (var i = 0; i + 1 < fields.length; i += 2) headers.push([fields[i], fields[i + 1]]);
      var options = { method: UTF8ToString(methodPtr), headers: headers,
        signal: controller.signal, redirect: 'error' };
      // Copy borrowed WASM memory before returning from the synchronous proxy.
      if (bodySize) options.body = HEAPU8.slice(bodyPtr, bodyPtr + bodySize);
      fetch(UTF8ToString(urlPtr), options).then(async function(response) {
        if (finished) return;
        if (response.type === 'opaqueredirect' || response.type === 'opaque' || !response.status) {
          throw new Error('opaque');
        }
        var metadata = '', metadataBytes = 0, tooLarge = false;
        response.headers.forEach(function(value, name) {
          var count = lengthBytesUTF8(name) + lengthBytesUTF8(value) + 2;
          if (count > headerLimit - metadataBytes) { tooLarge = true; return; }
          metadataBytes += count;
          metadata += name + '\n' + value + '\n';
        });
        if (tooLarge || lengthBytesUTF8(response.statusText) > headerLimit) {
          controller.abort(); fail(3); return;
        }
        // Stream and bound decoded bytes; arrayBuffer() would allocate unbounded memory.
        var chunks = [], size = 0;
        if (response.body) {
          var reader = response.body.getReader();
          while (!finished) {
            var chunk = await reader.read();
            if (finished) return;
            if (chunk.done) break;
            if (chunk.value.byteLength > bodyLimit - size) {
              controller.abort(); fail(3); return;
            }
            size += chunk.value.byteLength;
            chunks.push(chunk.value);
          }
        }
        if (finished) return;
        var textPtr = 0, metadataPtr = 0, bytesPtr = 0;
        try {
          var textSize = lengthBytesUTF8(response.statusText) + 1;
          var metadataSize = lengthBytesUTF8(metadata) + 1;
          textPtr = _malloc(textSize);
          metadataPtr = _malloc(metadataSize);
          bytesPtr = _malloc(size || 1);
          if (!textPtr || !metadataPtr || !bytesPtr) { fail(4); return; }
          stringToUTF8(response.statusText, textPtr, textSize);
          stringToUTF8(metadata, metadataPtr, metadataSize);
          var offset = bytesPtr;
          chunks.forEach(function(chunk) { HEAPU8.set(chunk, offset); offset += chunk.byteLength; });
          finished = true;
          clearTimeout(timer);
          // C++ copies all borrowed buffers into its mailbox synchronously.
          _js_fetch_success_callback(requestId, response.status, textPtr, textSize - 1,
            metadataPtr, metadataSize - 1, bytesPtr, size);
        } finally {
          if (bytesPtr) _free(bytesPtr);
          if (metadataPtr) _free(metadataPtr);
          if (textPtr) _free(textPtr);
        }
      }).catch(function() { fail(1); });
    } catch (error) {
      fail(1);
      if (controller) controller.abort();
    }
  },
});
