#include "upstream/UpstreamStrokeOutput.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace margelo::nitro::inksignpdf {

namespace {

template <typename Mesh, typename Outlines, typename IndicesGetter>
std::size_t extractContours(const Mesh& mesh, const Outlines& outlines,
                            std::size_t sourceEnd, IndicesGetter getIndices,
                            StrokeContourCollection& output) {
  std::size_t capacityGrowth = 0;
  std::size_t used = 0;
  for (const auto& outline : outlines) {
    const auto& indices = getIndices(outline);
    if (indices.size() < 2) continue;
    // Reuse existing contours and their segment storage before growing.
    if (used == output.size()) {
      const auto capacity = output.capacity();
      output.emplace_back();
      if (output.capacity() != capacity) ++capacityGrowth;
    }
    StrokeContour& contour = output[used++];
    contour.sourceStart = 0;
    contour.sourceEnd = sourceEnd;
    contour.path.closed = true;
    auto& segments = contour.path.segments;
    segments.clear();
    if (segments.capacity() < indices.size()) {
      // Grow geometrically: a live stroke's outline grows on most frames.
      segments.reserve(std::max<std::size_t>(indices.size(), 2 * segments.capacity()));
      ++capacityGrowth;
    }
    for (std::size_t index = 0; index < indices.size(); ++index) {
      const auto firstIndex = indices[index];
      const auto secondIndex = indices[(index + 1) % indices.size()];
      if (firstIndex >= mesh.VertexCount() ||
          secondIndex >= mesh.VertexCount()) {
        throw std::logic_error("upstream outline references an invalid vertex");
      }
      const auto first = mesh.VertexPosition(firstIndex);
      const auto second = mesh.VertexPosition(secondIndex);
      const Vec2 p0{first.x, first.y};
      const Vec2 p3{second.x, second.y};
      const Vec2 delta{(p3.x - p0.x) / 3.0, (p3.y - p0.y) / 3.0};
      segments.push_back({
          .p0 = p0,
          .c1 = {p0.x + delta.x, p0.y + delta.y},
          .c2 = {p0.x + 2.0 * delta.x, p0.y + 2.0 * delta.y},
          .p3 = p3,
          .sourceStart = 0,
          .sourceEnd = sourceEnd,
      });
    }
  }
  output.resize(used);
  return capacityGrowth;
}

}  // namespace

std::size_t extractUpstreamContours(const UpstreamStrokeGeometry& geometry,
                                    std::size_t sourceEnd,
                                    StrokeContourCollection& output) {
  // The generated contours own their data, so these borrowed views do not
  // escape this synchronous extraction.
  return extractContours(
      geometry.mesh(), geometry.outlines(), sourceEnd,
      [](const auto& outline) { return outline.GetIndices(); }, output);
}

StrokeContourCollection extractUpstreamContours(
    const UpstreamStrokeGeometry::Snapshot& snapshot, std::size_t sourceEnd) {
  StrokeContourCollection result;
  extractContours(
      snapshot.mesh, snapshot.outlines, sourceEnd,
      [](const auto& outline) -> decltype(auto) { return (outline.indices); },
      result);
  return result;
}

StrokeContourCollection extractUpstreamContours(
    const UpstreamStrokeGeometry& geometry, std::size_t sourceEnd) {
  StrokeContourCollection result;
  extractUpstreamContours(geometry, sourceEnd, result);
  return result;
}

}  // namespace margelo::nitro::inksignpdf
