# Stroke styling

`SignatureBrushTipModeler` owns the immutable style for one continuous stroke.
The width bounds and display scale are fixed when the stroke begins; color is
handled by the platform renderer.

## Width

- Public widths are diameters in page units after platform conversion. Defaults
  are `minWidth = 2.0`, `maxWidth = 4.0`, and `smoothing = 0.4`.
- `VelocityWidthModel` converts movement speed into a radius and applies the
  change over traveled distance. A moving stroke starts at the minimum width,
  then widens or contracts smoothly toward its speed-dependent target.
- Direction changes attenuate the effective speed. The turn rate is measured
  against a reference direction once the pen has travelled at least one
  logical display unit and 5 ms; between measurements the last factor holds.
  This keeps digitizer quantization and alternating millisecond timestamps
  from reading as sharp turns, while real turns at writing speed still narrow.
- Pressure is recorded as input metadata and does not control width. Stationary
  dots use their own geometry path.
- Each materialized brush tip is fully round with equal width and height. The
  moving head is intrinsic to the first tip; there is no separate configurable
  start-cap object.

## Prediction and terminal taper

- Real width state and the unshifted modeled centerline are authoritative.
  Prediction copies width state; see [prediction and frames](prediction-frames.md).
- Stable tips become fixed at their ordinary radius and center. Live updates
  and prediction taper only the volatile suffix, limited to the arc length
  after the last fixed tip. Newly fixed tips return to ordinary width.
- Real styling uses the last valid moving speed; prediction uses its final
  modeled velocity. Taper strength rises by smoothstep from zero at 250
  logical display units/s to one at 2400. Speed-scaled distance is strength
  times seven maximum brush diameters, limited by available stroke length.
  Finish additionally limits distance to the last width trough when the
  final widening run expands by at least 2% within the maximum backtrack.
- With remaining-distance fraction `u` (0 at the tip, 1 at entry), radius is
  `floor + (ordinary - floor) * (1 - strength * (1 - u)^3)`, with
  `floor = min(0.25 * minimumRadius, ordinary)`. Attenuation joins the
  ordinary radius with zero slope and curvature; the tip retains a round cap.
- `SpearMaterializer` evaluates live, predicted, final and dot tips using the
  fixed prefix as read-only context. It samples only the tapered part of
  each segment, including the seam segment and an interior taper entry,
  at approximately 1/24 of the taper distance. Extra states are bounded by
  taper resolution; fixed states remain 1:1 with modeled points.
- Turning momentum uses real points over the last 300 logical display units,
  merging chords shorter than one unit and weighting signed turn angles
  by `exp(-remaining / window)`. Bias is
  `clamp(strength * tanh(weightedTurn / 0.5), -0.95, 0.95)`.
  Tapered centers shift along the inner normal by
  `bias * (ordinaryRadius - taperedRadius)`, staying inside the ordinary
  body circle. Tangents search at most 32 neighbors per side for a one-unit
  chord; absent a reliable chord, shift is zero, except for a nondegenerate
  whole-stroke chord within the search. Sub-states interpolate direction
  and shift strength. Straight flicks and slow stops stay symmetric.
- Finish restarts upstream extrusion when the selected taper reaches already
  fixed tips; the final frame is Full. Terminal diagnostics record bias and
  whether the final tip covers the unshifted lift contact
  (`lateralBias` and `exactContact`).
