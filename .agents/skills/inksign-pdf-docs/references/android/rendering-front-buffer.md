# Android rendering and front buffer

## PDF pages

- `PdfSessionWorker` serializes PDFium rendering into `ARGB_8888` bitmaps; the
  native bridge converts bitmap byte order. PDFium handles Y conversion;
  Android supplies positive display scale and tile offsets.
- Each native document session retains one render-page handle and its PDFium
  parsed-page/decoded-image cache. Changing the source page releases it;
  session close releases it before the document under the PDFium mutex.
  This native cache is separate from Android bitmap budgets and diagnostics.
- `ViewerCanvas` owns the full-page base cache, keyed by document generation,
  stable page ID, and geometry/orientation. Viewport and history changes reuse
  source pixels. See [cache lifetime](view-lifecycle.md#ownership).
- Base rasters preserve aspect ratio, capped at a 2048 px longest edge and 4 Mi pixels.
  The 32 MiB cache counts allocations and in-flight reservations, protects
  active/presented pages, and defers destinations when full. Navigation borrows
  bitmaps; eviction removes unpresented borrowers before recycling.
- Tiles have a separate device-based soft budget, capped at 48 MiB; visible
  tiles stay protected during trimming. Diagnostics count bitmap allocations
  and base reservations.
- Draw base → detailed tiles → module ink/text through the page transform.
  The base fills uncovered pan regions; zoom retains old detail until the new
  level covers the viewport. Destination acquisition follows the current pull
  and pauses during open handoff; editing retains active-page coverage.
- Grid tiles use 512 px cores with 2 px page-clamped bleed, clipped at shared
  core edges. Full-page previews have no bleed. Cache accounting uses allocated
  bitmap sizes.
- Latest viewport demand includes a two-tile prefetch margin. Dispatch one tile
  at a time, visible first, yielding to document operations between renders.
  Raster invalidation and coverage revision are separate: retain useful
  in-flight pan results; discard stale document/page results and obsolete demand.
  Attempt prefetch once per window, including successful results later evicted;
  missing visible tiles remain eligible.
- PDFium owns embedded fonts. An optional app fallback supplies immutable bytes
  for non-embedded requests; unsupported glyphs may remain missing. Otherwise,
  use PDFium's default provider. See [font ownership](view-lifecycle.md#fonts).

## Ink front buffer

- Translucent ink displays one complete committed or prediction snapshot.
  Opaque ink draws committed contours, then composites prediction behind them
  at 45% alpha (`DST_OVER`), fading prediction outside the committed shape.
  `LowLatencyInkPredictionPresentation` records this policy independently of
  which paths intersect the dirty region.
- Closed fill contours follow the [native geometry contract](../stroke-engine/geometry.md).
  Live frames draw cubics whose controls sit at their chord's thirds as lines;
  final frames, history and export retain every cubic.
- `PredictedInputBatch` anchors platform prediction on `RealSampleAdmission`'s
  latest admitted sample. It admits strictly later finite samples, clips
  prediction at 10 ms, and emits at most one interpolated boundary sample.
  A rejected sample invalidates the batch. Only valid nonempty prediction
  reaches the engine; see [native prediction and frames](../stroke-engine/prediction-frames.md).
- `InkStrokeFrameCodec` decodes NSEF v16 (8 floats per segment, no per-segment
  source ranges) straight into immutable `InkPathData` (primitive verb and
  coordinate arrays). Frame paths are shared, not copied, by the composition,
  history, and draw requests. Full diagnostics are decoded only while Perfetto
  is enabled; otherwise only validity and suppression are read.
- Front-buffer requests repaint the union of engine dirty regions since the
  last request. A Full frame, or hiding a visible prediction without an engine
  frame, falls back to the previous and current composition bounds.
- `applyMoveBatch` coordinates accepted moves. Translucent ink uses the fused
  real/prediction JNI operation; opaque ink reads the committed frame and,
  for usable prediction, calls again for its preview. Pen-down also replaces
  prediction separately. A prediction failure hides the preview without
  cancelling the real stroke. Terminal input produces the final history
  frame; ordinary `onDraw` excludes active ink.
- Prediction is presentation-only. A translucent predicted move leaves the
  retained committed contours behind the real stroke, so a move whose samples
  are all filtered while prediction is visible republishes the committed frame
  from the engine. Clear prediction before committed frames and on terminal input,
  cancellation, reset, replacement, presenter loss, mode change, or disposal.
- Input requires a presenter. Bound pending work and accept callbacks only for
  the current generation/sequence. A successful terminal frame commits its final
  outline through the core; synchronous change delivery installs durable rendering
  before transient cleanup and handoff. Delayed acknowledgements cannot restore
  retired contours.
- Core history changes carry page identity and mutation deltas. Active-page ink
  append/remove updates durable rendering incrementally; replacement/clear rebuilds
  affected layers. Nonactive changes invalidate presentation without switching pages.
- Page switches cancel active input/handoff and rebuild from page-local history.
  See [history and disposal](view-lifecycle.md#page-history-and-disposal).
