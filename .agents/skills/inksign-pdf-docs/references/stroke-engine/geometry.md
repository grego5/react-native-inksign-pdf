# Outline geometry

## Output contract

- `UpstreamStrokeGeometry` is the production geometry owner. It extrudes brush
  tips, handles closure/intersections/taper, and may produce multiple outlines
  for one input sample.
- Upstream extrusion runs with a display brush epsilon of up to 0.1 logical
  display units, capped below the configured minimum terminal diameter for thin
  strokes. Sub-pixel tip steps on dense slow strokes coalesce and nearly
  collinear outline points merge, so straight edges publish longer chords.
- `StrokeContour` transports closed, ordered cubic paths with source coverage.
  Published cubics are authoritative for live rendering, history, replay, and
  export; construction-only tangent or arc data is not another representation.
- Live, prediction, and final frames use detached complete contour snapshots.
  Platform adapters copy them before the next engine call and do not rebuild
  caps, joins, taper, or smoothing.
- Frames reuse contour and segment storage across publications (geometric
  growth, reported as `contourCapacityGrowth`). The C ABI frame view aliases a
  single contour's segments without copying; frames on the C path omit modeled
  points (`setFrameModeledPointsEnabled(false)`).

## Diagnostics

`StartupEnvelopeEvaluator` is linked only into test/replay tooling. It measures
published cubics at selected sections and reports `NoViolationAtSections`,
`Violation`, or `Unsupported`; it does not build or repair production geometry
and cannot certify a continuous silhouette.

Incremental updates keep a stable prefix and replace only the volatile suffix.
Every published revision replaces the complete active contour snapshot, and
prediction advances only copied real state.
