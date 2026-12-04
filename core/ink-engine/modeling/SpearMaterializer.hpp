#pragma once

#include "InkEngine.hpp"
#include "primitives/StrokePrimitives.hpp"
#include "ink/strokes/internal/brush_tip_state.h"
#include "modeling/SignatureStrokeStyle.hpp"

#include <span>
#include <vector>

namespace margelo::nitro::inksignpdf::detail {

struct StyledTipState {
  Vec2 center;
  double radius = 0.0;
};

// A read-only prefix (already fixed tips, kept only as geometric context)
// followed by the body the spear styles. The stroke ends at the body's end.
struct SpearPath {
  std::span<const ModeledPoint> prefix;
  std::span<const ModeledPoint> body;

  std::size_t size() const noexcept { return prefix.size() + body.size(); }
  const ModeledPoint& operator[](std::size_t index) const noexcept {
    return index < prefix.size() ? prefix[index]
                                 : body[index - prefix.size()];
  }
};

// Styles a stroke end as a spear. Live updates, prediction and finish all use
// this one evaluator, so a tip has the same radius, lateral shift and
// sampling whichever path produced it.
class SpearMaterializer {
 public:
  // Taper sub-states per taper distance, so the outline follows the profile
  // instead of straight hulls between sparse fast-stroke samples.
  static constexpr double kSubdivisionsPerTaper = 24.0;

  // Writes one styled tip per body point to `styled` and the upstream states
  // to `upstream`: each body tip, preceded by sub-states sampled on the exact
  // profile wherever the segment into it lies inside the taper. The segment
  // from the last prefix point into the body is sampled too, so the body
  // shape never depends on where the prefix ends. Sub-state count is bounded
  // by the taper resolution, not by segment length.
  void materialize(const SpearPath& path,
                   const SignatureStrokeStyle::Taper& taper, double floor,
                   double lateralBias, double minimumTangentSpan,
                   std::vector<StyledTipState>& styled,
                   std::vector<ink::strokes_internal::BrushTipState>& upstream,
                   InkStrokeWorkStats* stats);

 private:
  // Unit inner normal per body tip, zero for untapered tips and for tapered
  // tips without a reliable tangent. Shared by the body tips and the
  // sub-states between them, whose shift fades between unit and zero.
  // Sized only for strokes with a lateral shift.
  std::vector<Vec2> normals_;
};

}  // namespace margelo::nitro::inksignpdf::detail
