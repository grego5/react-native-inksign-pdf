#include "InkEngine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <span>
#include <stdexcept>

#include "tracing/PerfettoTrace.hpp"
#include "engine/InkEngineInternal.hpp"
#include "input/CommittedCenterline.hpp"
#include "input/InputNormalizer.hpp"
#include "modeling/ContactLifecycle.hpp"
#include "modeling/SignatureStrokeStyle.hpp"

namespace margelo::nitro::inksignpdf {
namespace {

using SteadyClock = std::chrono::steady_clock;

// Upstream simplification and tip-containment tolerance in logical display
// units. Sub-pixel, but coarse enough to coalesce slow-stroke micro-steps.
constexpr float kDisplayBrushEpsilon = 0.1f;

float displayBrushEpsilonFor(const detail::SignatureStrokeStyle& style) noexcept {
  const double minTerminalDiameterDisplay =
      2.0 * style.minimumTerminalRadius() *
      style.logicalDisplayUnitsPerPageUnit();
  const double bounded = std::min(static_cast<double>(kDisplayBrushEpsilon),
                                  minTerminalDiameterDisplay * 0.5);
  return std::max(std::numeric_limits<float>::min(),
                  static_cast<float>(bounded));
}

using Operation = detail::engine::Operation;

bool validConfig(const InkStrokeConfig& config) noexcept {
  return std::isfinite(config.minWidth) && std::isfinite(config.maxWidth) &&
         config.minWidth > 0.0 && config.maxWidth > 0.0 &&
         config.minWidth <= config.maxWidth &&
         std::isfinite(config.smoothing) && config.smoothing >= 0.0 &&
         config.smoothing <= 1.0 &&
         std::isfinite(config.logicalDisplayUnitsPerPageUnit) &&
         config.logicalDisplayUnitsPerPageUnit > 0.0;
}

std::uint64_t elapsedNanos(SteadyClock::time_point start) {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(SteadyClock::now() -
                                                           start)
          .count());
}

// Keeps contour storage: publishing paths reuse it, and the others clear it.
void clearFrame(InkStrokeFrame& output) {
  output.type = InkStrokeFrameType::Committed;
  output.revision = 0;
  output.committedPointCount = 0;
  output.diagnostics = {};
  output.modeledPointStart = 0;
  output.modeledPoints.clear();
  output.dirty = {};
}

void prepareFrame(InkStrokeFrame& output) {
  output.modeledPoints.reserve(256);
  output.contours.reserve(8);
}

}  // namespace

InkEngine::InkEngine(InkStrokeConfig config)
    : config_(validateConfig(config)), impl_(std::make_unique<Impl>(config_)) {}

InkEngine::~InkEngine() = default;
InkEngine::InkEngine(InkEngine&&) noexcept = default;
InkEngine& InkEngine::operator=(InkEngine&&) noexcept = default;

const std::vector<ModeledPoint>& InkEngine::modeledPoints() const {
  return impl_->brush.modeledPoints();
}

const std::vector<InkStrokeDiagnosticSample>& InkEngine::diagnosticSamples()
    const noexcept {
  return impl_->diagnosticSamples;
}

void InkEngine::enableDiagnostics(bool enabled) {
  if (inProgress())
    throw std::logic_error("diagnostics cannot change during a stroke");
  impl_->diagnosticsEnabled = enabled;
  if (!enabled) impl_->diagnosticSamples.clear();
}

bool InkEngine::inProgress() const { return impl_->contact.active(); }

const InkStrokeWorkStats& InkEngine::workStats() const noexcept {
  return impl_->workStats;
}

void InkEngine::recordFrameFlatteningCapacityGrowth() noexcept {
  ++impl_->workStats.frameFlatteningCapacityGrowth;
}

InkStrokeStatus InkEngine::setConfig(InkStrokeConfig config) {
  if (inProgress())
    return {InkStrokeStatusCode::ReconfigureWhileInProgress,
            "Stroke configuration cannot change while a stroke is active."};
  if (!validConfig(config))
    return {InkStrokeStatusCode::InvalidInput,
            "stroke configuration contains an invalid value."};
  // begin() resets the stroke state, so an unchanged pen keeps its workspace.
  if (config.minWidth == config_.minWidth && config.maxWidth == config_.maxWidth &&
      config.smoothing == config_.smoothing &&
      config.logicalDisplayUnitsPerPageUnit == config_.logicalDisplayUnitsPerPageUnit)
    return InkStrokeStatus::success();
  config_ = validateConfig(config);
  impl_ = std::make_unique<Impl>(config_);
  return InkStrokeStatus::success();
}

InkStrokeConfig InkEngine::validateConfig(InkStrokeConfig config) {
  if (!validConfig(config))
    throw std::invalid_argument(
        "stroke configuration contains an invalid value");
  return config;
}

namespace {

template <typename ImplType>
InkStrokeStatus applyRealInput(ImplType& impl, std::span<const InkStrokeInput> inputs,
                            Operation operation, bool terminal,
                            InkStrokeFrame& output,
                            bool activateOnAcceptedMovement,
                            bool copyModeledPoints,
                            bool publish = true,
                            detail::TerminalStyling* terminalStylingOut = nullptr) {
  const auto modelStart = SteadyClock::now();
  detail::InputStatus inputStatus =
      operation == Operation::End
          ? impl.centerline.endBatch(inputs, impl.centerlineUpdate)
          : impl.centerline.updateBatch(inputs, impl.centerlineUpdate);
  impl.modelDurationNanos = elapsedNanos(modelStart);
  impl.workStats.modelerScratchBufferGrowth =
      impl.centerline.modelScratchBufferGrowth();
  impl.workStats.centerlineScratchBufferGrowth =
      impl.centerline.scratchBufferGrowth();
  if (!inputStatus.ok()) return detail::engine::fromInputStatus(inputStatus);
  if (activateOnAcceptedMovement && !impl.contact.movementAccepted()) {
    const auto& start = impl.centerline.points().front();
    const bool acceptedMovement = std::any_of(
        impl.centerline.points().begin(), impl.centerline.points().end(),
        [&start](const auto& point) {
          return std::hypot(point.position.x - start.position.x,
                            point.position.y - start.position.y) > 0.0;
        });
    if (!acceptedMovement) {
      clearFrame(output);
      output.contours.clear();
      output.diagnostics = impl.diagnosticsSnapshot();
      return InkStrokeStatus::success();
    }
    impl.contact.acceptMovement(impl.centerlineUpdate.acceptedInput.time);
  }
  const auto geometryStart = SteadyClock::now();
  const detail::SignatureBrushRealInput brushInput{
      .states = impl.centerlineUpdate.modeledRealInputs,
      .replacementStart = impl.brushConsumedStableCount,
      .stableCount = impl.centerlineUpdate.stableInputCount,
      .lastMovingSpeed =
          detail::length(impl.centerline.lastRealMovingVelocity()),
      .timeOffset = impl.centerline.strokeStartTime()};
  auto* diagnostics =
      impl.diagnosticsEnabled ? &impl.diagnosticSamples : nullptr;
  const auto tips = [&] {
    detail::ScopedPerfettoTrace trace("InkSign/C++ brush-tip generation");
    return terminal
               ? impl.brush.finish(brushInput, impl.workStats, diagnostics)
               : impl.brush.update(brushInput, impl.workStats, diagnostics);
  }();
  impl.brushConsumedStableCount = brushInput.stableCount;
  detail::perfettoCounter(
      "InkSign C++ emitted upstream states",
      tips.newFixedUpstreamStates.size() + tips.volatileUpstreamStates.size());
  const std::size_t modeledStart = tips.modeledPointStart;
  if (tips.restartUpstream) {
    // The finish taper rewrites states upstream already fixed.
    impl.upstream.reset();
    impl.markDirtyFull();
  }
  impl.extendUpstream(tips.newFixedUpstreamStates,
                      tips.volatileUpstreamStates);
  if (!terminal) {
    impl.realVolatileStates.assign(tips.volatileUpstreamStates.begin(),
                                   tips.volatileUpstreamStates.end());
  } else if (terminalStylingOut != nullptr) {
    *terminalStylingOut = tips.terminalStyling;
  }
  impl.upstreamShowsPrediction = false;
  if (!terminal) {
    if (publish) {
      impl.publishContours(tips.modeledPoints.size(), modeledStart, output);
    } else {
      // The caller publishes either prediction or these real contours into
      // output.contours, which keeps its capacity until then.
      output.committedPointCount = tips.modeledPoints.size();
      output.modeledPointStart = modeledStart;
    }
    if (copyModeledPoints)
      output.modeledPoints.assign(
          tips.modeledPoints.begin() + static_cast<std::ptrdiff_t>(modeledStart),
          tips.modeledPoints.end());
    else
      output.modeledPoints.clear();
  }
  impl.geometryDurationNanos = elapsedNanos(geometryStart);
  output.diagnostics = impl.diagnosticsSnapshot();
  return InkStrokeStatus::success();
}

}  // namespace

InkStrokeStatus InkEngine::begin(const InkStrokeInput& input,
                                 InkStrokeFrame& output) {
  if (inProgress())
    return {InkStrokeStatusCode::AlreadyInProgress, "A stroke is already active."};
  impl_->reset();
  impl_->diagnosticSamples.clear();
  terminalDiagnostic_ = {};
  prepareFrame(output);
  const auto modelStart = SteadyClock::now();
  const auto status = impl_->centerline.begin(input, impl_->centerlineUpdate);
  impl_->modelDurationNanos = elapsedNanos(modelStart);
  impl_->workStats.modelerScratchBufferGrowth =
      impl_->centerline.modelScratchBufferGrowth();
  impl_->workStats.centerlineScratchBufferGrowth =
      impl_->centerline.scratchBufferGrowth();
  if (!status.ok()) return detail::engine::fromInputStatus(status);
  impl_->contact.begin(impl_->centerlineUpdate.acceptedInput.time);
  impl_->upstream.start(
      displayBrushEpsilonFor(impl_->brush.style()),
      static_cast<float>(config_.logicalDisplayUnitsPerPageUnit));
  clearFrame(output);
  output.contours.clear();
  output.diagnostics = impl_->diagnosticsSnapshot();
  output.dirty = impl_->takeDirty();
  return InkStrokeStatus::success();
}

InkStrokeStatus InkEngine::update(const InkStrokeInput& input,
                                  InkStrokeFrame& output) {
  return updateBatch(std::span<const InkStrokeInput>(&input, 1), output);
}

InkStrokeStatus InkEngine::end(const InkStrokeInput& input, InkStrokeFrame& output) {
  return endBatch(std::span<const InkStrokeInput>(&input, 1), output);
}

InkStrokeStatus InkEngine::updateBatch(std::span<const InkStrokeInput> inputs,
                                       InkStrokeFrame& output) {
  const auto status = applyRealInput(*impl_, inputs, Operation::Update, false,
                                     output, true, frameModeledPoints_);
  if (status.ok()) output.dirty = impl_->takeDirty();
  return status;
}

InkStrokeStatus InkEngine::updateBatchWithPrediction(
    std::span<const InkStrokeInput> realInputs,
    std::span<const InkStrokeInput> predictedInputs, double currentTime,
    InkStrokeFrame& output) {
  if (predictedInputs.empty()) return updateBatch(realInputs, output);
  auto& impl = *impl_;
  const InkStrokeStatus status =
      applyRealInput(impl, realInputs, Operation::Update, false, output, true,
                     frameModeledPoints_, false);
  if (!status.ok()) return status;
  // Without accepted movement there is no brush state to predict from.
  if (!impl.contact.movementAccepted()) {
    output.dirty = impl.takeDirty();
    return status;
  }
  const auto realModelNanos = impl.modelDurationNanos;
  const auto realGeometryNanos = impl.geometryDurationNanos;
  impl.geometryDurationNanos = 0;
  auto& prediction = impl.predictionScratch;
  // A rejected prediction never fails the real mutation; suppressionReason
  // reports it and the real contours are published instead.
  static_cast<void>(
      impl.replacePredictedInputs(predictedInputs, currentTime, prediction));
  prediction.diagnostics.modelDurationNanos = realModelNanos + impl.modelDurationNanos;
  prediction.diagnostics.geometryDurationNanos =
      realGeometryNanos + impl.geometryDurationNanos;
  output.diagnostics = prediction.diagnostics;
  if (prediction.diagnostics.suppressionReason ==
          InkStrokePredictionSuppressionReason::None &&
      !prediction.contours.empty()) {
    output.type = InkStrokeFrameType::Prediction;
    output.revision = impl.revision;
    // The swap hands the previous output's contour storage to the next
    // prediction, so both keep their capacity.
    output.contours.swap(prediction.contours);
    output.dirty = impl.takeDirty();
    return InkStrokeStatus::success();
  }
  impl.restoreRealTail();
  impl.publishContours(output.committedPointCount, output.modeledPointStart, output);
  output.dirty = impl.takeDirty();
  return InkStrokeStatus::success();
}

InkStrokeStatus InkEngine::republishRealContours(InkStrokeFrame& output) {
  auto& impl = *impl_;
  if (!impl.contact.active())
    return {InkStrokeStatusCode::NotInProgress,
            "Republishing requires an active stroke."};
  impl.restoreRealTail();
  clearFrame(output);
  if (impl.contact.movementAccepted()) {
    const std::size_t count = impl.brush.modeledPoints().size();
    impl.publishContours(count, count, output);
  } else {
    output.contours.clear();
  }
  output.diagnostics = impl.diagnosticsSnapshot();
  // A republish follows presentation state the engine does not track.
  impl.markDirtyFull();
  output.dirty = impl.takeDirty();
  return InkStrokeStatus::success();
}

InkStrokeStatus InkEngine::endBatch(std::span<const InkStrokeInput> inputs,
                                    InkStrokeFrame& output) {
  const bool batchHasMovement =
      impl_->contact.movementAccepted() ||
      (!impl_->centerline.points().empty() &&
       std::any_of(inputs.begin(), inputs.end(), [this](const auto& input) {
         const auto& start = impl_->centerline.points().front();
         return std::hypot(input.position.x - start.position.x,
                           input.position.y - start.position.y) > 0.0;
       }));
  if (!batchHasMovement) {
    const auto status =
        impl_->centerline.endBatch(inputs, impl_->centerlineUpdate);
    if (!status.ok()) return detail::engine::fromInputStatus(status);
    const auto& start = impl_->centerline.points().front();
    detail::NormalizedInput tap = start;
    tap.eventType = InkStrokeEventType::Down;
    tap.time = impl_->centerlineUpdate.acceptedInput.time;
    const double radius = detail::durationSensitiveInitialRadius(
        impl_->contact.end(tap.time), impl_->brush.style().maximumRadius());
    const auto tips = [&] {
      detail::ScopedPerfettoTrace trace("InkSign/C++ brush-tip generation");
      return impl_->brush.finishDot(tap, radius);
    }();
    detail::perfettoCounter("InkSign C++ emitted upstream states",
                            tips.newFixedUpstreamStates.size() +
                                tips.volatileUpstreamStates.size());
    impl_->extendUpstream(tips.newFixedUpstreamStates,
                          tips.volatileUpstreamStates);
    clearFrame(output);
    output.type = InkStrokeFrameType::Final;
    output.committedPointCount = 1;
    if (frameModeledPoints_) output.modeledPoints = impl_->brush.modeledPoints();
    impl_->publishContours(output.committedPointCount, 0, output);
    output.type = InkStrokeFrameType::Final;
    output.diagnostics = impl_->diagnosticsSnapshot();
    if (impl_->diagnosticsEnabled)
      terminalDiagnostic_ = {
          .valid = true,
          .lastValidMovingSpeed = 0.0,
          .normalizedTerminalSpeed = 0.0,
          .selectedTaperDistance = 0.0,
          .remainingArclength = 0.0,
          .taperMultiplier = 1.0,
          .taperedRadius = impl_->brush.modeledPoints().front().radius,
          .exactContact = true};
    impl_->reset();
    return InkStrokeStatus::success();
  }
  detail::TerminalStyling terminalStyling;
  const InkStrokeStatus status =
      applyRealInput(*impl_, inputs, Operation::End, true, output, true,
                     frameModeledPoints_, true, &terminalStyling);
  if (!status.ok()) return status;
  const auto finalFrameStart = SteadyClock::now();
  clearFrame(output);
  output.type = InkStrokeFrameType::Final;
  output.committedPointCount = impl_->brush.modeledPoints().size();
  if (frameModeledPoints_) output.modeledPoints = impl_->brush.modeledPoints();
  impl_->publishContours(output.committedPointCount, 0, output);
  output.type = InkStrokeFrameType::Final;
  impl_->geometryDurationNanos += elapsedNanos(finalFrameStart);
  output.diagnostics = impl_->diagnosticsSnapshot();
  if (impl_->diagnosticsEnabled)
    terminalDiagnostic_ = {
        .valid = !impl_->brush.modeledPoints().empty(),
        .lastValidMovingSpeed = terminalStyling.speed,
        .normalizedTerminalSpeed =
            impl_->brush.style().normalizedSpeed(terminalStyling.speed),
        .selectedTaperDistance = terminalStyling.taperDistance,
        .remainingArclength = 0.0,
        .taperMultiplier = terminalStyling.untaperedRadius > 0.0
            ? terminalStyling.terminalRadius / terminalStyling.untaperedRadius
            : 1.0,
        .taperedRadius = terminalStyling.terminalRadius,
        .exactContact = terminalStyling.coversContact,
        .lateralBias = terminalStyling.lateralBias};
  impl_->reset();
  return InkStrokeStatus::success();
}

void InkEngine::cancel() { impl_->reset(); }

InkStrokeStatus InkEngine::replacePredictedInputs(
    std::span<const InkStrokeInput> predictedInputs, double currentTime,
    InkStrokePredictionFrame& output) {
  const auto status =
      impl_->replacePredictedInputs(predictedInputs, currentTime, output);
  if (status.ok()) output.dirty = impl_->takeDirty();
  return status;
}

}  // namespace margelo::nitro::inksignpdf
