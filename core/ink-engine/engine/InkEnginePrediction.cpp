#include "engine/InkEngineInternal.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <span>

#include "tracing/PerfettoTrace.hpp"

namespace margelo::nitro::inksignpdf {
namespace {

using SteadyClock = std::chrono::steady_clock;

std::uint64_t elapsedNanos(SteadyClock::time_point start) {
  return static_cast<std::uint64_t>(std::chrono::duration_cast<
      std::chrono::nanoseconds>(SteadyClock::now() - start).count());
}

void setDirectionalLead(InkStrokePredictionDiagnostics& diagnostics,
                        Vec2 direction, Vec2 point, double time,
                        double& temporalLead, double& longitudinalLead,
                        double& lateralError) {
  if ((diagnostics.validityFlags & InkStrokeDiagnosticLatestRealRaw) == 0) return;
  const Vec2 delta = detail::subtract(point, diagnostics.latestRealRawInput);
  temporalLead = time - diagnostics.latestRealRawTime;
  longitudinalLead = detail::dot(delta, direction);
  lateralError = std::abs(delta.x * direction.y - delta.y * direction.x);
}

void populatePlatformPredictionDiagnostics(
    InkStrokePredictionDiagnostics& diagnostics,
    std::span<const InkStrokeInput> predictedInputs,
    std::size_t acceptedInputCount, double currentTime,
    std::optional<Vec2> direction) {
  diagnostics.queuedPredictedInputCount = predictedInputs.size();
  diagnostics.processedPredictedInputCount = acceptedInputCount;
  if (acceptedInputCount == 0) return;
  const InkStrokeInput& latest = predictedInputs[acceptedInputCount - 1];
  diagnostics.validityFlags |= InkStrokeDiagnosticLatestPlatformPredictedRaw;
  diagnostics.latestPlatformPredictedRawInput = latest.position;
  diagnostics.latestPlatformPredictedRawTime = latest.time;
  diagnostics.inputAgeAtReplacement = currentTime - diagnostics.latestRealRawTime;
  if (direction) setDirectionalLead(
      diagnostics, *direction, latest.position, latest.time,
      diagnostics.platformPredictionTemporalLead,
      diagnostics.platformPredictionLongitudinalLead,
      diagnostics.platformPredictionLateralError);
}

// Model output before engine damping: its endpoint, speed and counts.
void populateModeledPredictionDiagnostics(
    const std::vector<detail::CenterlineState>& predictedSuffix,
    InkStrokePredictionDiagnostics& diagnostics, std::optional<Vec2> direction,
    const detail::SignatureStrokeStyle& style) {
  if (predictedSuffix.empty()) return;
  const auto& endpoint = predictedSuffix.back();
  diagnostics.predictedMovingSpeed = detail::length(endpoint.velocity);
  diagnostics.predictedNormalizedSpeed =
      style.normalizedSpeed(diagnostics.predictedMovingSpeed);
  diagnostics.validityFlags |= InkStrokeDiagnosticPredictedModeledEndpoint;
  diagnostics.predictedModeledEndpoint = endpoint.position;
  diagnostics.predictedModeledTime = endpoint.time;
  if (direction) setDirectionalLead(
      diagnostics, *direction, endpoint.position, endpoint.time,
      diagnostics.modeledPredictionTemporalLead,
      diagnostics.modeledPredictionLongitudinalLead,
      diagnostics.modeledPredictionLateralError);
}

// The published prediction, after turn damping shortened its lead. Only a
// frame with geometry has a rendered endpoint and terminal cross-section: the
// last emitted tip's diameter across the suffix's final direction of travel.
void populateRenderedPredictionDiagnostics(
    const std::vector<detail::CenterlineState>& publishedSuffix,
    const UpstreamStrokeGeometry::BrushTipState& terminalTip,
    InkStrokePredictionFrame& frame, std::optional<Vec2> direction) {
  if (publishedSuffix.empty() || frame.contours.empty()) return;
  auto& diagnostics = frame.diagnostics;
  const auto& endpoint = publishedSuffix.back();
  diagnostics.validityFlags |= InkStrokeDiagnosticRenderedPredictionEndpoint;
  diagnostics.renderedPredictionEndpoint = endpoint.position;
  diagnostics.renderedPredictionTime = endpoint.time;
  if (direction) setDirectionalLead(
      diagnostics, *direction, endpoint.position, endpoint.time,
      diagnostics.renderedPredictionTemporalLead,
      diagnostics.renderedPredictionLongitudinalLead,
      diagnostics.renderedPredictionLateralError);
  const double speed = detail::length(endpoint.velocity);
  if (!(speed > 0.0)) return;
  // Left of travel is the tangent rotated by +90 degrees.
  const double radius = 0.5 * static_cast<double>(terminalTip.width);
  const Vec2 offset{-endpoint.velocity.y / speed * radius,
                    endpoint.velocity.x / speed * radius};
  const Vec2 center{terminalTip.position.x, terminalTip.position.y};
  diagnostics.validityFlags |= InkStrokeDiagnosticTerminalCrossSection;
  diagnostics.terminalLeftEndpoint = {center.x + offset.x, center.y + offset.y};
  diagnostics.terminalRightEndpoint = {center.x - offset.x, center.y - offset.y};
}

}  // namespace

namespace detail::engine {

bool shortenPredictionLead(std::vector<detail::CenterlineState>& suffix,
                           const detail::CenterlineState& base,
                           double turnFactor) {
  if (suffix.empty()) return false;
  const double fullLead = suffix.back().time - base.time;
  const double maxLead = fullLead * turnFactor;
  if (!(maxLead > 0.0)) return false;
  std::size_t keep = 0;
  while (keep < suffix.size() && suffix[keep].time - base.time <= maxLead) {
    ++keep;
  }
  const double targetTime = base.time + maxLead;
  // A kept sample exactly on the shortened lead already ends the batch;
  // capping the next one there would repeat it with the same time.
  if (keep > 0 && suffix[keep - 1].time >= targetTime) {
    suffix.resize(keep);
    return true;
  }
  if (keep == suffix.size()) return true;
  const auto& prev = keep > 0 ? suffix[keep - 1] : base;
  const auto& next = suffix[keep];
  const double span = next.time - prev.time;
  const double t = span > 0.0
      ? std::clamp((targetTime - prev.time) / span, 0.0, 1.0)
      : 0.0;
  detail::CenterlineState capped = next;
  capped.position = detail::lerp(prev.position, next.position, t);
  capped.velocity = detail::lerp(prev.velocity, next.velocity, t);
  capped.acceleration = detail::lerp(prev.acceleration, next.acceleration, t);
  capped.time = targetTime;
  if (prev.pressure >= 0.0 && next.pressure >= 0.0)
    capped.pressure = prev.pressure + (next.pressure - prev.pressure) * t;
  if (prev.tilt >= 0.0 && next.tilt >= 0.0)
    capped.tilt = prev.tilt + (next.tilt - prev.tilt) * t;
  if (prev.orientation >= 0.0 && next.orientation >= 0.0)
    capped.orientation =
        prev.orientation + (next.orientation - prev.orientation) * t;
  suffix.resize(keep);
  suffix.push_back(capped);
  return true;
}

}  // namespace detail::engine

InkStrokeStatus InkEngine::Impl::replacePredictedInputs(
    std::span<const InkStrokeInput> predictedInputs, double currentTime,
    InkStrokePredictionFrame& output) {
  // output.contours keeps its capacity for the in-place extraction below.
  output.diagnostics = {};
  output.dirty = {};
  if (!contact.active()) {
    output.contours.clear();
    output.diagnostics.suppressionReason = InkStrokePredictionSuppressionReason::Inactive;
    return {InkStrokeStatusCode::NotInProgress, "Prediction requires an active stroke."};
  }
  std::size_t acceptedInputCount = 0;
  const auto modelStart = SteadyClock::now();
  const auto status = centerline.replacePredictedInputs(
      predictedInputs, currentTime, centerlineUpdate, &acceptedInputCount);
  modelDurationNanos = elapsedNanos(modelStart);
  // Model statistics describe the predictor's output; the rendered fields
  // below describe the geometry actually published after turn damping.
  std::optional<Vec2> direction;
  output.diagnostics = diagnosticsSnapshot(
      centerlineUpdate.predictedSuffix.size(), &direction);
  populatePlatformPredictionDiagnostics(output.diagnostics, predictedInputs,
                                        acceptedInputCount, currentTime, direction);
  populateModeledPredictionDiagnostics(centerlineUpdate.predictedSuffix,
                                       output.diagnostics, direction,
                                       brush.style());
  const auto suppress = [&](InkStrokePredictionSuppressionReason reason) {
    restoreRealTail();
    output.contours.clear();
    detail::perfettoCounter("InkSign C++ emitted upstream states", 0);
    detail::perfettoCounter("InkSign C++ contour count", 0);
    detail::perfettoCounter("InkSign C++ segment count", 0);
    output.diagnostics.suppressionReason = reason;
  };
  if (!status.ok()) {
    suppress(InkStrokePredictionSuppressionReason::InvalidResult);
    return detail::engine::fromInputStatus(status);
  }
  if (predictedInputs.empty()) {
    suppress(InkStrokePredictionSuppressionReason::EmptyBatch);
    return InkStrokeStatus::success();
  }
  if (centerlineUpdate.predictedSuffix.empty() || brush.modeledPoints().empty()) {
    suppress(InkStrokePredictionSuppressionReason::ModelNoUnstableOutput);
    return InkStrokeStatus::success();
  }
  // Suppress or shorten prediction on sharp curves where linear extrapolation
  // overshoots and flashes on the next real sample.
  const double turnFactor = brush.currentTurnFactor();
  if (turnFactor < 0.25) {
    suppress(InkStrokePredictionSuppressionReason::ModelNoUnstableOutput);
    return InkStrokeStatus::success();
  }
  if (turnFactor < 0.95 && centerlineUpdate.predictionBase) {
    if (!detail::engine::shortenPredictionLead(
            centerlineUpdate.predictedSuffix,
            *centerlineUpdate.predictionBase, turnFactor)) {
      suppress(InkStrokePredictionSuppressionReason::ModelNoUnstableOutput);
      return InkStrokeStatus::success();
    }
  }
  const auto geometryStart = SteadyClock::now();
  const auto tips = [&] {
    detail::ScopedPerfettoTrace trace("InkSign/C++ brush-tip generation");
    return brush.predict(centerlineUpdate.predictedSuffix,
                         diagnosticsEnabled ? &diagnosticSamples : nullptr);
  }();
  detail::perfettoCounter(
      "InkSign C++ emitted upstream states",
      tips.newFixedUpstreamStates.size() + tips.volatileUpstreamStates.size());
  extendUpstream(tips.newFixedUpstreamStates, tips.volatileUpstreamStates);
  upstreamShowsPrediction = true;
  // Use the same upstream-to-transport extraction as committed/final frames.
  {
    detail::ScopedPerfettoTrace trace("InkSign/C++ contour publication");
    workStats.contourCapacityGrowth += extractUpstreamContours(
        upstream, brush.modeledPoints().size() + centerlineUpdate.predictedSuffix.size(),
        output.contours);
    ++workStats.contourExtractions;
  }
  detail::perfettoCounter("InkSign C++ contour count", output.contours.size());
  std::size_t segmentCount = 0;
  for (const auto& contour : output.contours)
    segmentCount += contour.path.segments.size();
  detail::perfettoCounter("InkSign C++ segment count", segmentCount);
  geometryDurationNanos = elapsedNanos(geometryStart);
  output.diagnostics.geometryDurationNanos = geometryDurationNanos;
  output.diagnostics.suppressionReason = output.contours.empty()
      ? InkStrokePredictionSuppressionReason::GeometryEmpty
      : InkStrokePredictionSuppressionReason::None;
  if (!tips.volatileUpstreamStates.empty() ||
      !tips.newFixedUpstreamStates.empty()) {
    populateRenderedPredictionDiagnostics(
        centerlineUpdate.predictedSuffix,
        tips.volatileUpstreamStates.empty()
            ? tips.newFixedUpstreamStates.back()
            : tips.volatileUpstreamStates.back(),
        output, direction);
  }
  return InkStrokeStatus::success();
}

}  // namespace margelo::nitro::inksignpdf
