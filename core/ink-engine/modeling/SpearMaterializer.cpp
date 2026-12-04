#include "modeling/SpearMaterializer.hpp"

#include <algorithm>
#include <cmath>

namespace margelo::nitro::inksignpdf::detail {
namespace {
using UpstreamBrushTipState = ink::strokes_internal::BrushTipState;

UpstreamBrushTipState makeUpstreamState(Vec2 center, double radius) {
  const float diameter = static_cast<float>(2.0 * radius);
  return {
      .position = {.x = static_cast<float>(center.x),
                   .y = static_cast<float>(center.y)},
      .width = diameter,
      .height = diameter,
      .corner_rounding = 1.0f,
      .rotation = {},
      .slant = {},
      .pinch = 0.0f,
  };
}

template <typename T>
void reserveCounted(std::vector<T>& scratch, std::size_t required,
                    InkStrokeWorkStats* stats) {
  if (scratch.capacity() >= required) return;
  scratch.reserve(required);
  if (stats != nullptr) ++stats->scratchBufferGrowth;
}

// Neighbours searched on each side for a tangent chord. Fast strokes reach
// the span within a step or two; a tail confined below the span has no
// reliable direction, and the bound keeps the search O(1) per tip.
constexpr std::size_t kMaximumTangentSearchSteps = 32;

// Unit normal n = (-t.y, t.x) of the tangent at `index`, measured over at
// least `minimumSpan` of chord (growing symmetrically, prefix included) so
// sub-pixel sample noise does not steer the shift. Zero when no chord within
// the search reaches the span (or the stroke is shorter than it but
// non-degenerate, in which case its whole chord is used).
Vec2 innerNormal(const SpearPath& path, std::size_t index,
                 double minimumSpan) {
  const std::size_t last = path.size() - 1;
  std::size_t lo = index;
  std::size_t hi = index;
  Vec2 tangent{};
  double tangentLength = 0.0;
  for (std::size_t step = 0;; ++step) {
    tangent = {path[hi].point.x - path[lo].point.x,
               path[hi].point.y - path[lo].point.y};
    tangentLength = length(tangent);
    if (tangentLength >= minimumSpan || (lo == 0 && hi == last)) break;
    if (step == kMaximumTangentSearchSteps) return {};
    if (lo > 0) --lo;
    if (hi < last) ++hi;
  }
  if (!(tangentLength > 0.0)) return {};
  return {-tangent.y / tangentLength, tangent.x / tangentLength};
}

// Shift direction between two tips, scaled by how reliable it is: each tip's
// normal is unit length (reliable) or zero (no reliable tangent). Directions
// blend and the magnitudes interpolate, so the shift fades to a tip without a
// reliable tangent instead of jumping there. An untapered `from` carries no
// shift whatever its direction, so `to` applies across the segment.
Vec2 blendDisplacement(Vec2 from, bool fromTapered, Vec2 to, double t) {
  if (!fromTapered) return to;
  const double fromWeight = length(from);
  const double magnitude = fromWeight + t * (length(to) - fromWeight);
  const Vec2 blended{from.x + t * (to.x - from.x),
                     from.y + t * (to.y - from.y)};
  const double blendedLength = length(blended);
  if (!(blendedLength > 1e-9)) return {to.x * magnitude, to.y * magnitude};
  return {blended.x / blendedLength * magnitude,
          blended.y / blendedLength * magnitude};
}

}  // namespace

void SpearMaterializer::materialize(
    const SpearPath& path, const SignatureStrokeStyle::Taper& taper,
    double floor, double lateralBias, double minimumTangentSpan,
    std::vector<StyledTipState>& styled,
    std::vector<UpstreamBrushTipState>& upstream, InkStrokeWorkStats* stats) {
  const auto body = path.body;
  const std::size_t bodyStart = path.prefix.size();
  styled.clear();
  upstream.clear();
  if (body.empty()) return;
  const bool active = taper.active();
  const double step = taper.distance / kSubdivisionsPerTaper;
  const bool subdivide = active && std::isfinite(step) && step > 0.0;
  // Normals are only needed when the tapered run is shifted sideways.
  const bool shifted = active && lateralBias != 0.0;
  reserveCounted(styled, body.size(), stats);
  if (shifted) reserveCounted(normals_, body.size(), stats);
  // Sub-states are bounded by the taper resolution plus one entry state.
  reserveCounted(upstream,
                 body.size() + (subdivide ? static_cast<std::size_t>(
                                               kSubdivisionsPerTaper) + 2
                                          : 0),
                 stats);
  styled.resize(body.size());
  if (shifted) normals_.assign(body.size(), Vec2{});

  // Radius per body tip from its remaining arclength to the stroke end.
  const double end = body.back().runningLength;
  for (std::size_t offset = 0; offset < body.size(); ++offset) {
    const auto& point = body[offset];
    const double radius = active
        ? SignatureStrokeStyle::terminalRadiusAt(
              point.radius, end - point.runningLength, taper.distance,
              taper.strength, floor)
        : point.radius;
    styled[offset] = {point.point, radius};
  }
  if (stats != nullptr) stats->styleStatesProcessed += body.size();

  // Shift the contiguous tapered run ending at the lift toward the inner
  // side by `bias * (ordinary - tapered)`; |bias| <= 1 keeps every tip inside
  // its ordinary body circle, so only the outer edge is shaved.
  if (shifted) {
    for (std::size_t offset = body.size(); offset-- > 0;) {
      const double inset = body[offset].radius - styled[offset].radius;
      if (!(inset > 0.0)) break;
      const Vec2 normal =
          innerNormal(path, bodyStart + offset, minimumTangentSpan);
      normals_[offset] = normal;
      const double shift = lateralBias * inset;
      styled[offset].center = {body[offset].point.x + normal.x * shift,
                               body[offset].point.y + normal.y * shift};
    }
  }

  const double entry = end - taper.distance;
  for (std::size_t offset = 0; offset < body.size(); ++offset) {
    const std::size_t index = bodyStart + offset;
    const auto& to = path[index];
    if (subdivide && index > 0 && to.runningLength > entry) {
      const auto& from = path[index - 1];
      const double segment = to.runningLength - from.runningLength;
      // Only the part of the segment inside the taper is sampled.
      const double start = std::max(from.runningLength, entry);
      const double span = to.runningLength - start;
      if (segment > 0.0 && span > 0.0) {
        const auto pieces = static_cast<std::size_t>(std::min(
            std::ceil(span / step), kSubdivisionsPerTaper + 1.0));
        // A taper entry inside the segment gets its own (unshifted, ordinary)
        // state so the hull bends where the profile starts.
        const std::size_t first = start > from.runningLength ? 0 : 1;
        // Prefix tips are never tapered; a tapered body tip carries a shift.
        const bool fromTapered = offset > 0 &&
            body[offset - 1].radius - styled[offset - 1].radius > 0.0;
        const Vec2 fromNormal =
            shifted && offset > 0 ? normals_[offset - 1] : Vec2{};
        const Vec2 toNormal = shifted ? normals_[offset] : Vec2{};
        for (std::size_t piece = first; piece < pieces; ++piece) {
          const double along =
              start + span * static_cast<double>(piece) /
                          static_cast<double>(pieces);
          const double t = (along - from.runningLength) / segment;
          const double ordinary = from.radius + t * (to.radius - from.radius);
          const double radius = SignatureStrokeStyle::terminalRadiusAt(
              ordinary, end - along, taper.distance, taper.strength, floor);
          const Vec2 normal =
              blendDisplacement(fromNormal, fromTapered, toNormal, t);
          const double shift = lateralBias * (ordinary - radius);
          upstream.push_back(makeUpstreamState(
              {from.point.x + t * (to.point.x - from.point.x) +
                   normal.x * shift,
               from.point.y + t * (to.point.y - from.point.y) +
                   normal.y * shift},
              radius));
        }
      }
    }
    upstream.push_back(
        makeUpstreamState(styled[offset].center, styled[offset].radius));
  }
}

}  // namespace margelo::nitro::inksignpdf::detail
