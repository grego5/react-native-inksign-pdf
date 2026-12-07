# Input and modeling

## Boundary and input admission

- `InkEngine` owns synchronous page-space modeling and is independent of
  React Native, UIKit, Android, and PDF I/O. Platform callers copy borrowed
  frames and upstream views before the next engine operation.
- Input events are `Down`, `Move`, `Up`, or `Cancel` with finite page-space
  positions, monotonic timestamps, and optional stylus metadata.
- Stylus metadata follows Google Ink `StrokeInput`: pressure in `[0, 1]`; tilt
  in `[0, π/2]` from the surface normal (0 is perpendicular); orientation of
  the tip-to-end ray in `[0, 2π)` measured from page +x toward page +y. `-1`
  marks an unavailable axis; availability must stay constant within a stroke.
  Platform adapters convert native conventions before input reaches the engine.
- Admission enforces contact order, valid values, compatible stylus seams, and
  non-duplicate input. Configuration and display-to-page scale are frozen at
  `Down`; invalid configuration is rejected rather than silently corrected.
- Move/end batches are validated atomically. A rejected batch changes no engine
  state; an accepted batch is modeled once and produces one replacement.

## Centerline

- `CommittedCenterline` uses a centered smoothing window. It derives position,
  velocity, and acceleration from the same modeled trajectory and removes
  duplicate modeled positions.
- With smoothing, modeled samples closer than 0.35 logical display units
  (scaled by the display-to-page scale frozen at `Down`) merge into the
  previous state, so slow 360 Hz sub-pixel steps do not become separate
  velocity and turn samples. The latest raw contact is always kept exactly.
  Merging restarts from the last stable state, so incremental admission
  matches one complete rebuild. Zero smoothing keeps every raw position.
- Real input is retained. Updates preserve the immutable modeled prefix and
  rebuild only the recent unstable context, so work remains bounded by that
  context rather than total stroke length.
- The stable frontier advances monotonically. Published stable states are
  immutable and carry the source identity needed for replacement.

## Incremental replacement

- Replacement metadata identifies the stable input frontier and the current
  real suffix. At the seam, the engine restores a width checkpoint, submits
  the fixed prefix plus one complete volatile suffix, and publishes a complete
  contour snapshot.
- The brush seam is the stable frontier the brush last consumed, not the
  centerline's previously published frontier. Stationary moves before the first
  displacement can stabilize centerline inputs (any move at `smoothing = 0`, or
  a hold past three half-windows otherwise) without a brush update, so the
  first moving sample starts the brush from zero.
- A replacement before the accepted upstream frontier is an engine error; the
  stroke is not silently reset or replayed. Upstream geometry may produce more
  than one outline for an input sample; see [geometry.md](geometry.md).

## Contact lifecycle

- `Down` starts a provisional contact. A stationary release produces one
  canonical upstream dot contour.
- An `Up` that repeats the last position within 15 ms is a lift (Android
  reports `ACTION_UP` at the final move's position a few milliseconds later).
  It is left out of the smoothing and velocity windows, so a fast flick keeps
  its lift-off speed. After a longer gap the pen was held still: the
  trajectory ends at the `Up` time and its speed decays toward zero, as for a
  stop reported through stationary moves.
- `Cancel` clears input, width, geometry, frame, and revision state. Prediction
  remains disposable and presentation-only; see [prediction-frames.md](prediction-frames.md).
