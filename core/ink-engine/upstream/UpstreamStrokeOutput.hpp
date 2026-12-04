#pragma once

#include "primitives/StrokeOutline.hpp"
#include "upstream/UpstreamStrokeGeometry.hpp"

#include <cstddef>

namespace margelo::nitro::inksignpdf {

// Converts an owned upstream mesh/outline snapshot into the native path
// transport. This is a representation adapter only; it does not construct or
// repair geometry.
StrokeContourCollection extractUpstreamContours(
    const UpstreamStrokeGeometry::Snapshot& snapshot, std::size_t sourceEnd);

StrokeContourCollection extractUpstreamContours(
    const UpstreamStrokeGeometry& geometry, std::size_t sourceEnd);

// Refills output in place, reusing its contours and their segment storage.
// Returns how many contour or segment vectors had to grow.
std::size_t extractUpstreamContours(const UpstreamStrokeGeometry& geometry,
                                    std::size_t sourceEnd,
                                    StrokeContourCollection& output);

}  // namespace margelo::nitro::inksignpdf
