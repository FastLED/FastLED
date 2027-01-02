# What target-aware verification can establish

[Research scope and pilot results](https://github.com/FastLED/FastLED/issues/5565#issuecomment-7880779194). FastLED owns the behavioral contracts; fbuild provisions the targets. These are local experiments, not new CI or release gates.

| Priority and decision | What the check adds beyond existing tests | Assumptions, effort and cost |
|---|---|---|
| 1. Adopt arithmetic checks locally | AVR and ESP32 power ratio: all eight decisions, including rare rounding boundaries missed by sampling | Z3 integer model plus compiler probes; low cost, manual review on source digest drift. Solver measured ~0.69 s, 51 MiB peak RSS. |
| 2. Adopt bounded recovery checks locally | ESP32 RMT4: explore timeout and pin reuse orders absent from source checks | Small Python state space, conditional on progress and SDK behavior. Budget 1 s for the latch model. |
| 3. Adopt build record comparison; reject analysis commands as production evidence | AVR/ESP32: distinguish compiler and flag changes from source changes, beyond binary size comparisons | Low-cost local jq and binutils inspection of trusted artifacts. Missing original inputs remain unknown. |
| 4. Defer functional equivalence | AVR/ESP optimized kernels: check rounding across inputs and macro combinations beyond pixel vectors | Medium effort for a bit-vector comparison per configuration; assembly needs ISA semantics. Runtime unknown. |
| 5. Defer protocol timing | ESP32: explore timer wrap and delayed interrupts beyond source-level latch tests | A timed model needs a measured jitter envelope and physical low intervals. High bench cost. |
| 6. Defer DMA ownership | DMA targets: identify early reuse across cancellation orders missed by descriptor tests | High effort for bounded frame, descriptor and device models. Runtime unknown. |
| 7. Defer resource proofs | Linker measurements on embedded targets do not bound stack or live buffers | High maintenance for bounded recursion, ISR nesting, SDK frames and queue depth. Runtime unknown. |

**Next step:** run `bash tools/verify-power` in FastLED on relevant arithmetic edits with a 10 s warm wall budget including probes (it reads the `uno` and `esp32dev` compilers from `.build/fbuild/<board>/build_info.json`, so build both first). A solver timeout is **unknown**, not a pass. The [pilot](https://github.com/FastLED/FastLED/issues/5565#issuecomment-7884035296) proved the digest-guarded translation under its assumptions, not arbitrary C++ or generated machine code. Changing the final comparison from `>=` to `>` gives 84 instead of 85 for `(1, 3)`. Review the translation, specification, verifier and target probes before reusing that result.

## Which evidence survives a rebuild?

Use `bash tools/target-record uno` and `bash tools/target-record esp32dev` on trusted local artifacts. Keep raw records local. The following are prior measurements, not guarantees for later toolchains.

- [Manifest comparison](https://github.com/FastLED/FastLED/issues/5568#issuecomment-7880795154): the analysis exports use Clang and omit AVR `-flto` or Xtensa `-mlongcalls`. Native GCC commands, analysis exports and syntax probes answer different questions. Mixed board metadata was rejected. Compiler drift requires new binary evidence even if the source digest matches.
- [Traced builds](https://github.com/FastLED/FastLED/issues/5577#issuecomment-7881908699): unchanged runs were object-level no-ops, not proven cache restores. A transitive implementation edit changed both objects without changing command hashes; revisit both binaries and the model. An unused ESP32-only define changed the command but not the object; recheck that target's build evidence, not unrelated arithmetic. A [mock receipt](https://github.com/FastLED/FastLED/issues/5577#issuecomment-7881373171) bound object, ordered arguments, compiler and transitive inputs. Without a receipt from the original producer, provenance is unknown.
- [Wrapper edit](https://github.com/FastLED/FastLED/issues/5588#issuecomment-7882365651): on Uno and esp32dev, warm builds missed a retained marker added to `src/fl/build/src.cpp`; clean builds compiled the wrapper and retained the marker. [Isolated library controls](https://github.com/FastLED/FastLED/issues/5590#issuecomment-7882484482) separated source discovery from fingerprint invalidation in fbuild 2.5.59 (`15f5cc67a65a`). Test normal and nested `build` source directories independently after warming each project. Edits must match a fresh link, while generated-output-only changes should remain hits. Exclude actual output roots, not every directory named `build`. This research does not fix upstream caching.

## RMT4: reset timing is not completion identity

`uv run python tools/rmt4_latch.py` explores two pins and one slot to depth 10 (591 states, 1,079 edges in the pilot). The early-release counterexample is submit → timeout → tick → premature release. Progress requires time to advance, polling to continue, and transmission to complete or abort. Even correct reset holds cannot distinguish an old completion from a current one.

### Implementation and SDK boundary

For `esp32dev_idf44`, the inspected `espressif32@4.4.0` cache resolved Arduino 2.0.3 (`3.20003.220626`), IDF header 4.4.1 and `libapp_update.a` version `v4.4.1-1-gb8050b365e`. This identifies one classic ESP32 SDK, not all builds.

- [FastLED RMT4 driver](../src/platforms/esp/32/drivers/rmt/rmt_4/channel_driver_rmt4.cpp.hpp) submits asynchronously with `rmt_write_sample`, polls `rmt_wait_tx_done` by channel and starts a reset hold on success. Abort stops, disconnects, uninstalls and frees the allocation. The model assumes successful teardown even though the driver does not check all return values.
- [IDF driver](https://github.com/espressif/esp-idf/blob/b8050b365ea0ecb2f5a6a743bbea537abd6b3083/components/driver/rmt.c) lines 750–769, 1049–1064, 1166–1178 and 1267–1289: install gives a binary semaphore; submission takes it. The ISR snapshots TX_END, looks up the current channel object, gives its semaphore and clears status. Poll takes and restores the token. There is no submission ID.
- Lines 947–1014 and 1089–1108: asynchronous uninstall skips waiting for completion, masks interrupts and deletes the semaphore and object. Only the last channel deregisters the ISR. Interrupt allocation affinity and blocking cross-core free do not establish a per-channel join when another channel stays installed. Same-core serialization could exclude the paused-ISR witness; universal serialization is **unknown**.
- [Stop](https://github.com/espressif/esp-idf/blob/b8050b365ea0ecb2f5a6a743bbea537abd6b3083/components/hal/esp32/include/hal/rmt_ll.h#L88-L94) resets the read pointer. IDF driver lines 248–268 clear TX_END before enabling and starting B. This clears pending status, not an ISR's previous snapshot. Whether stop excludes every later status assertion for A is **unknown**.

### Replay

Run `uv run python tools/rmt4_completion.py`. One other channel keeps the ISR installed. Enumerate interleavings of one timeout and slot reuse, a prefix or all of A's status → snapshot → give, optional genuine B completion and one poll (at most 12 atomic actions). The ISR can pause before object lookup, not after. Counts are schedules, not probabilities.

| Assumptions | False B completion / schedules |
|---|---:|
| Neither | 13 / 110 |
| Drain snapshots before deletion only | 1 / 56 |
| No new A status after stop only | 10 / 77 |
| Both | 0 / 32, including 16 genuine completions |

**Counterexample:** timeout → raw A → stop → snapshot A → mask → delete → install → take B → start B → give A → poll B succeeds. With drain alone, A can instead assert after B starts.

**Bounded pass** only with both assumptions. This is not an observed device failure. Stale pointers, refill races, failed teardown and physical timing are out of model. On the bench, keep a second channel active, force timeout and same-slot reuse, trace ISR entry/status, semaphore delivery and poll against actual TX end, and separately capture each pin's low interval after success and abort. Record core affinity and SDK revision.
