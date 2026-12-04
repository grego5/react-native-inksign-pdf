#include "engine/InkEngineInternal.hpp"

#include "tracing/PerfettoTrace.hpp"
#include <utility>

namespace margelo::nitro::inksignpdf {

void InkEngine::Impl::restoreRealTail() {
  if (!upstreamShowsPrediction) return;
  extendUpstream(absl::Span<const UpstreamStrokeGeometry::BrushTipState>(),
                 realVolatileStates);
  upstreamShowsPrediction = false;
}

void InkEngine::Impl::publishContours(
    std::size_t committedPointCount, std::size_t modeledPointStart,
    InkStrokeFrame& output) {
  detail::ScopedPerfettoTrace trace("InkSign/C++ contour publication");
  workStats.contourCapacityGrowth +=
      extractUpstreamContours(upstream, committedPointCount, output.contours);
  ++workStats.contourExtractions;
  output.type = InkStrokeFrameType::Committed;
  output.committedPointCount = committedPointCount;
  output.modeledPointStart = modeledPointStart;
  ++revision;
  output.revision = revision;
  detail::perfettoCounter("InkSign C++ contour count", output.contours.size());
  std::size_t segmentCount = 0;
  for (const auto& contour : output.contours)
    segmentCount += contour.path.segments.size();
  detail::perfettoCounter("InkSign C++ segment count", segmentCount);
}


}  // namespace margelo::nitro::inksignpdf
