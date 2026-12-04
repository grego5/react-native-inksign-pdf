#pragma once

#include "InkEngine.hpp"

#include "input/CommittedCenterline.hpp"
#include "modeling/ContactLifecycle.hpp"
#include "modeling/SignatureBrushTipModeler.hpp"
#include "upstream/UpstreamStrokeGeometry.hpp"
#include "upstream/UpstreamStrokeOutput.hpp"

#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace margelo::nitro::inksignpdf {

namespace detail::engine {

enum class Operation { Update, End };

detail::CommittedCenterlineConfig centerlineConfig(const InkStrokeConfig& config);

InkStrokeStatus fromInputStatus(const detail::InputStatus& status);

std::optional<Vec2> recentRealDirection(
    const std::vector<detail::NormalizedInput>& points);

// Shortens a predicted suffix to `turnFactor` of its time lead past `base`,
// interpolating a boundary sample unless one already lies on the shortened
// lead. Returns false when no positive lead remains.
bool shortenPredictionLead(std::vector<detail::CenterlineState>& suffix,
                           const detail::CenterlineState& base,
                           double turnFactor);


}  // namespace detail::engine

struct InkEngine::Impl {
  explicit Impl(const InkStrokeConfig& config);

  detail::SignatureBrushTipModeler brush;
  detail::CommittedCenterline centerline;
  detail::ContactLifecycle contact;
  UpstreamStrokeGeometry upstream;
  detail::CommittedCenterlineUpdate centerlineUpdate;
  std::vector<InkStrokeDiagnosticSample> diagnosticSamples;
  bool diagnosticsEnabled = false;
  std::uint64_t revision = 0;
  // Stable frontier the brush last consumed. Stationary moves before the
  // first displacement advance the centerline frontier without a brush update.
  std::size_t brushConsumedStableCount = 0;
  InkStrokeWorkStats workStats;
  std::uint64_t modelDurationNanos = 0;
  std::uint64_t geometryDurationNanos = 0;
  // Volatile tip states of the latest real update. Prediction replaces the
  // upstream volatile tail; these restore the real tail without remodeling.
  std::vector<UpstreamStrokeGeometry::BrushTipState> realVolatileStates;
  bool upstreamShowsPrediction = false;
  InkStrokePredictionFrame predictionScratch;
  // Upstream damage since the last returned frame; full until the first.
  ink::Envelope pendingDirty;
  bool pendingDirtyFull = true;

  // `realDirection`, when given, receives the recent real direction the
  // snapshot evaluated for its validity flag.
  InkStrokePredictionDiagnostics diagnosticsSnapshot(
      std::size_t predictedModeledInputCount = 0,
      std::optional<Vec2>* realDirection = nullptr) const;
  void reset();
  InkStrokeStatus replacePredictedInputs(
      std::span<const InkStrokeInput> predictedInputs, double currentTime,
      InkStrokePredictionFrame& output);
  // Puts the real volatile tail back into upstream after a prediction.
  void restoreRealTail();
  // Every upstream mutation goes through here so its damage is recorded.
  template <typename Fixed, typename Volatile>
  void extendUpstream(const Fixed& fixedStates, const Volatile& volatileStates) {
    pendingDirty.Add(upstream.extend(fixedStates, volatileStates).region);
  }
  void markDirtyFull() { pendingDirtyFull = true; }
  // Moves the accumulated damage into a returned frame.
  InkStrokeDirtyBounds takeDirty();
  void publishContours(std::size_t committedPointCount,
                       std::size_t modeledPointStart, InkStrokeFrame& output);
};

}  // namespace margelo::nitro::inksignpdf
