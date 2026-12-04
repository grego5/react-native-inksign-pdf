# Prediction and frames

## Prediction contract

- Prediction starts from bounded real context and copied model state, using
  up to 64 compatible future samples; platform admission is documented in
  [Android prediction](../android/rendering-front-buffer.md#ink-front-buffer).
- Each real move clears prediction. A preview contains the replaceable real
  tail and predicted geometry, never new fixed states. Prediction cannot
  modify real width, seam checkpoints, history, undo/redo, export or replay.
- The engine suppresses prediction when `turnFactor < 0.25`. When
  `0.25 <= turnFactor < 0.95`, it multiplies modeled time lead by that factor,
  interpolating a boundary sample only when needed.
  `CommittedCenterlineUpdate::predictionBase` and the predicted suffix share
  the absolute input clock. Empty or incompatible prediction produces no preview.
- The engine retains the real volatile tip states and restores them when
  prediction is suppressed, empty or republished away.
- `updateBatchWithPrediction` (C: `ink_engine_mutate_batch_with_prediction`)
  applies real moves and evaluates prediction with one contour extraction.
  It returns a Prediction frame when preview geometry exists, otherwise a
  complete Committed frame with the suppression reason. A rejected prediction
  does not fail the real mutation. `republishRealContours` (C:
  `ink_engine_republish_real_contours`) publishes the Committed frame without
  new input. Final publication clears prediction.
- Frames follow the [outline geometry contract](geometry.md); platforms copy
  borrowed frames before the next engine call.

## Prediction diagnostics

- `predictedModeled*`, `modeledPrediction*` leads, `predictedMovingSpeed` and
  `fullModeledInputCount` describe model output before turn damping.
- `renderedPrediction*` describes the post-damping centerline endpoint when
  contours exist. The terminal cross-section is the last emitted tip's
  diameter perpendicular to final modeled velocity; it is absent at zero
  velocity. Left is velocity rotated +90 degrees in page coordinates.
  Android Perfetto reports modeled and rendered leads separately.

## Dirty regions

- Every successful live frame reports page-space `dirty` bounds (C API 10:
  `dirtyKind`, `dirtyMin`, `dirtyMax`): `Region` covers geometry removed or
  changed since the previous successful frame, from the upstream extruder's
  shape updates; `Unchanged` means nothing moved; `Full` means repaint the
  whole stroke.
- `begin`, `republishRealContours`, and final frames are `Full`. A failed
  mutation's changes (such as a removed prediction) carry into the next
  successful frame's region.
- A move rebuilds only the unstable suffix and prediction (whose live spear
  never reaches fixed tips), so its region stays near the newest segments. A finish that
  restarts upstream extrusion for the terminal taper publishes a `Full` region.
