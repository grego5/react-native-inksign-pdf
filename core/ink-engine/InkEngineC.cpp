#include "InkEngineC.h"

#include "InkEngine.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <type_traits>
#include <utility>
#include <vector>

struct InkEngineOpaque {
  InkEngineOpaque() {
    // No C ABI consumer reads modeled points.
    engine.setFrameModeledPointsEnabled(false);
  }

  margelo::nitro::inksignpdf::InkEngine engine;
  margelo::nitro::inksignpdf::InkStrokeFrame frame;
  // Standalone prediction output; swapped into frame to keep both capacities.
  margelo::nitro::inksignpdf::InkStrokePredictionFrame prediction;
  // Flattened segments for multi-contour frames only.
  std::vector<InkEngineCubicSegment> segments;
  std::vector<InkEngineCubicContourRecord> contours;
  InkEngineFrameView view{};
};

namespace {

using namespace margelo::nitro::inksignpdf;
using TransportSegment = CubicSegment;

static_assert(kInkEngineApiVersion == INK_ENGINE_API_VERSION);
static_assert(sizeof(Vec2) == sizeof(InkEnginePoint));
static_assert(alignof(Vec2) == alignof(InkEnginePoint));
static_assert(std::is_standard_layout_v<Vec2>);
static_assert(std::is_standard_layout_v<InkEnginePoint>);
static_assert(sizeof(TransportSegment) == sizeof(InkEngineCubicSegment));
static_assert(alignof(TransportSegment) == alignof(InkEngineCubicSegment));
static_assert(std::is_standard_layout_v<TransportSegment>);
static_assert(std::is_trivially_copyable_v<TransportSegment>);
// The view aliases engine segments, so every field must line up.
static_assert(offsetof(TransportSegment, p0) == offsetof(InkEngineCubicSegment, p0));
static_assert(offsetof(TransportSegment, c1) == offsetof(InkEngineCubicSegment, c1));
static_assert(offsetof(TransportSegment, c2) == offsetof(InkEngineCubicSegment, c2));
static_assert(offsetof(TransportSegment, p3) == offsetof(InkEngineCubicSegment, p3));
static_assert(offsetof(TransportSegment, sourceStart) ==
              offsetof(InkEngineCubicSegment, sourceStart));
static_assert(offsetof(TransportSegment, sourceEnd) ==
              offsetof(InkEngineCubicSegment, sourceEnd));
static_assert(static_cast<std::uint32_t>(InkStrokeDirtyKind::Full) == InkEngineDirtyFull);
static_assert(static_cast<std::uint32_t>(InkStrokeDirtyKind::Region) == InkEngineDirtyRegion);
static_assert(static_cast<std::uint32_t>(InkStrokeDirtyKind::Unchanged) ==
              InkEngineDirtyUnchanged);

const InkEngineCubicSegment* transportSegments(const StrokeContour& contour) {
  return reinterpret_cast<const InkEngineCubicSegment*>(contour.path.segments.data());
}

InkStrokeInput makeInput(InkStrokeEventType eventType, InkEngineInput input) noexcept {
  return {.eventType = eventType,
          .position = {input.x, input.y},
          .time = input.time,
          .pressure = input.pressure,
          .tilt = input.tilt,
          .orientation = input.orientation};
}

void clearView(InkEngineFrameView& view) noexcept { view = {}; }

void fillView(InkEngineOpaque* engine) {
  const auto& frame = engine->frame;
  engine->segments.clear();
  engine->contours.clear();
  const auto contourCapacity = engine->contours.capacity();
  engine->contours.reserve(frame.contours.size());
  if (engine->contours.capacity() > contourCapacity)
    engine->engine.recordFrameFlatteningCapacityGrowth();
  const InkEngineCubicSegment* segments = nullptr;
  std::size_t segmentCount = 0;
  if (frame.contours.size() == 1) {
    // The common single-contour frame is viewed in place.
    segments = transportSegments(frame.contours.front());
    segmentCount = frame.contours.front().path.segments.size();
  } else if (frame.contours.size() > 1) {
    for (const auto& contour : frame.contours) segmentCount += contour.path.segments.size();
    const auto segmentCapacity = engine->segments.capacity();
    if (segmentCapacity < segmentCount)
      engine->segments.reserve(std::max(segmentCount, 2 * segmentCapacity));
    if (engine->segments.capacity() > segmentCapacity)
      engine->engine.recordFrameFlatteningCapacityGrowth();
    for (const auto& contour : frame.contours) {
      const auto* first = transportSegments(contour);
      engine->segments.insert(engine->segments.end(), first,
                              first + contour.path.segments.size());
    }
    segments = engine->segments.data();
  }
  std::size_t start = 0;
  for (const auto& contour : frame.contours) {
    engine->contours.push_back({.segmentStart = start,
                                .segmentCount = contour.path.segments.size(),
                                .sourceStart = contour.sourceStart,
                                .sourceEnd = contour.sourceEnd,
                                .closed = contour.path.closed ? 1u : 0u});
    start += contour.path.segments.size();
  }

  auto& view = engine->view;
  clearView(view);
  view.type = static_cast<uint32_t>(frame.type);
  view.revision = frame.revision;
  view.committedPointCount = frame.committedPointCount;
  view.segments = segmentCount == 0 ? nullptr : segments;
  view.segmentCount = segmentCount;
  view.contours = engine->contours.empty() ? nullptr : engine->contours.data();
  view.contourCount = engine->contours.size();
  view.dirtyKind = static_cast<uint32_t>(frame.dirty.kind);
  view.dirtyMin = {frame.dirty.min.x, frame.dirty.min.y};
  view.dirtyMax = {frame.dirty.max.x, frame.dirty.max.y};
  const auto& diagnostics = frame.diagnostics;
  view.diagnostics.validityFlags = diagnostics.validityFlags;
  view.diagnostics.suppressionReason = static_cast<uint32_t>(diagnostics.suppressionReason);
  view.diagnostics.queuedRealInputCount = diagnostics.queuedRealInputCount;
  view.diagnostics.processedRealInputCount = diagnostics.processedRealInputCount;
  view.diagnostics.queuedPredictedInputCount = diagnostics.queuedPredictedInputCount;
  view.diagnostics.processedPredictedInputCount = diagnostics.processedPredictedInputCount;
  view.diagnostics.stableModeledInputCount = diagnostics.stableModeledInputCount;
  view.diagnostics.realModeledInputCount = diagnostics.realModeledInputCount;
  view.diagnostics.fullModeledInputCount = diagnostics.fullModeledInputCount;
  view.diagnostics.realMovingSpeed = diagnostics.realMovingSpeed;
  view.diagnostics.realNormalizedSpeed = diagnostics.realNormalizedSpeed;
  view.diagnostics.predictedMovingSpeed = diagnostics.predictedMovingSpeed;
  view.diagnostics.predictedNormalizedSpeed = diagnostics.predictedNormalizedSpeed;
  view.diagnostics.latestRealRawInput = {diagnostics.latestRealRawInput.x, diagnostics.latestRealRawInput.y};
  view.diagnostics.latestPlatformPredictedRawInput = {diagnostics.latestPlatformPredictedRawInput.x, diagnostics.latestPlatformPredictedRawInput.y};
  view.diagnostics.stableModeledTip = {diagnostics.stableModeledTip.x, diagnostics.stableModeledTip.y};
  view.diagnostics.realModeledTip = {diagnostics.realModeledTip.x, diagnostics.realModeledTip.y};
  view.diagnostics.predictedModeledEndpoint = {diagnostics.predictedModeledEndpoint.x, diagnostics.predictedModeledEndpoint.y};
  view.diagnostics.terminalLeftEndpoint = {diagnostics.terminalLeftEndpoint.x, diagnostics.terminalLeftEndpoint.y};
  view.diagnostics.terminalRightEndpoint = {diagnostics.terminalRightEndpoint.x, diagnostics.terminalRightEndpoint.y};
  view.diagnostics.renderedPredictionEndpoint = {diagnostics.renderedPredictionEndpoint.x, diagnostics.renderedPredictionEndpoint.y};
  view.diagnostics.latestRealRawTime = diagnostics.latestRealRawTime;
  view.diagnostics.latestPlatformPredictedRawTime = diagnostics.latestPlatformPredictedRawTime;
  view.diagnostics.stableModeledTime = diagnostics.stableModeledTime;
  view.diagnostics.realModeledTime = diagnostics.realModeledTime;
  view.diagnostics.predictedModeledTime = diagnostics.predictedModeledTime;
  view.diagnostics.renderedPredictionTime = diagnostics.renderedPredictionTime;
  view.diagnostics.realElapsedTime = diagnostics.realElapsedTime;
  view.diagnostics.fullElapsedTime = diagnostics.fullElapsedTime;
  view.diagnostics.completeElapsedTime = diagnostics.completeElapsedTime;
  view.diagnostics.inputAgeAtReplacement = diagnostics.inputAgeAtReplacement;
  view.diagnostics.platformPredictionTemporalLead = diagnostics.platformPredictionTemporalLead;
  view.diagnostics.modeledPredictionTemporalLead = diagnostics.modeledPredictionTemporalLead;
  view.diagnostics.renderedPredictionTemporalLead = diagnostics.renderedPredictionTemporalLead;
  view.diagnostics.platformPredictionLongitudinalLead = diagnostics.platformPredictionLongitudinalLead;
  view.diagnostics.modeledPredictionLongitudinalLead = diagnostics.modeledPredictionLongitudinalLead;
  view.diagnostics.renderedPredictionLongitudinalLead = diagnostics.renderedPredictionLongitudinalLead;
  view.diagnostics.platformPredictionLateralError = diagnostics.platformPredictionLateralError;
  view.diagnostics.modeledPredictionLateralError = diagnostics.modeledPredictionLateralError;
  view.diagnostics.renderedPredictionLateralError = diagnostics.renderedPredictionLateralError;
  view.diagnostics.modelDurationNanos = diagnostics.modelDurationNanos;
  view.diagnostics.geometryDurationNanos = diagnostics.geometryDurationNanos;
  view.diagnostics.rendererReplacementDurationNanos = diagnostics.rendererReplacementDurationNanos;
  view.diagnostics.rendererDrawDurationNanos = diagnostics.rendererDrawDurationNanos;
}

template <typename Call>
int32_t invoke(InkEngineRef ref, const Call& call) noexcept {
  if (ref == nullptr) return InkEngineStatusInvalidInput;
  try {
    const int32_t result = static_cast<int32_t>(call(ref).code);
    fillView(ref);
    return result;
  } catch (...) {
    ref->frame = {};
    ref->segments.clear();
    ref->contours.clear();
    clearView(ref->view);
    return InkEngineStatusException;
  }
}

void installPredictionFrame(InkEngineOpaque* engine) {
  auto& frame = engine->frame;
  auto& prediction = engine->prediction;
  frame.type = InkStrokeFrameType::Prediction;
  frame.revision = 0;
  frame.committedPointCount = 0;
  frame.modeledPointStart = 0;
  frame.modeledPoints.clear();
  frame.diagnostics = prediction.diagnostics;
  frame.dirty = prediction.dirty;
  frame.contours.swap(prediction.contours);
  fillView(engine);
}

}  // namespace

extern "C" {

InkEngineRef ink_engine_create(void) noexcept {
  try {
    auto* engine = new InkEngineOpaque();
    fillView(engine);
    return engine;
  } catch (...) {
    return nullptr;
  }
}

void ink_engine_destroy(InkEngineRef engine) noexcept { delete engine; }

int32_t ink_engine_configure_pen(InkEngineRef engine,
                                        double min_width, double max_width,
                                        double smoothing,
                                        double logical_display_units_per_page_unit) noexcept {
  if (engine == nullptr || !std::isfinite(min_width) || !std::isfinite(max_width) ||
      !std::isfinite(smoothing) || !std::isfinite(logical_display_units_per_page_unit) ||
      min_width <= 0.0 || max_width <= 0.0 || min_width > max_width ||
      smoothing < 0.0 || smoothing > 1.0 || logical_display_units_per_page_unit <= 0.0)
    return InkEngineStatusInvalidInput;
  return invoke(engine, [&](InkEngineOpaque* value) {
    auto config = value->engine.config();
    config.minWidth = min_width;
    config.maxWidth = max_width;
    config.smoothing = smoothing;
    config.logicalDisplayUnitsPerPageUnit = logical_display_units_per_page_unit;
    return value->engine.setConfig(config);
  });
}

int32_t ink_engine_begin(InkEngineRef engine, InkEngineInput input) noexcept {
  return invoke(engine, [&](InkEngineOpaque* value) {
    return value->engine.begin(makeInput(InkStrokeEventType::Down, input), value->frame);
  });
}

int32_t ink_engine_update(InkEngineRef engine, InkEngineInput input) noexcept {
  return ink_engine_mutate_batch(
      engine, INK_ENGINE_BATCH_OPERATION_UPDATE, &input, 1u);
}

int32_t ink_engine_end(InkEngineRef engine, InkEngineInput input) noexcept {
  return ink_engine_mutate_batch(
      engine, INK_ENGINE_BATCH_OPERATION_END, &input, 1u);
}

int32_t ink_engine_mutate_batch(
    InkEngineRef engine, uint32_t operation,
    const InkEngineInput* inputs, size_t input_count) noexcept {
  if (engine == nullptr || inputs == nullptr || input_count == 0 ||
      input_count > kMaxRealInputBatch ||
      (operation != INK_ENGINE_BATCH_OPERATION_UPDATE &&
       operation != INK_ENGINE_BATCH_OPERATION_END)) {
    return InkEngineStatusInvalidInput;
  }
  return invoke(engine, [&](InkEngineOpaque* value) {
    std::array<InkStrokeInput, kMaxRealInputBatch> converted;
    for (size_t index = 0; index < input_count; ++index) {
      const InkStrokeEventType type = operation == INK_ENGINE_BATCH_OPERATION_END &&
              index + 1 == input_count
          ? InkStrokeEventType::Up
          : InkStrokeEventType::Move;
      converted[index] = makeInput(type, inputs[index]);
    }
    const std::span<const InkStrokeInput> batch(converted.data(), input_count);
    return operation == INK_ENGINE_BATCH_OPERATION_END
        ? value->engine.endBatch(batch, value->frame)
        : value->engine.updateBatch(batch, value->frame);
  });
}

int32_t ink_engine_replace_predicted_inputs(
    InkEngineRef engine, const InkEngineInput* inputs, size_t input_count,
    double current_time) noexcept {
  if (engine == nullptr) return InkEngineStatusInvalidInput;
  if ((input_count != 0 && inputs == nullptr) ||
      input_count > kMaxPredictedInputBatch) {
    engine->frame = {};
    engine->segments.clear();
    engine->contours.clear();
    clearView(engine->view);
    return InkEngineStatusInvalidInput;
  }
  try {
    std::array<InkStrokeInput, kMaxPredictedInputBatch> predictedInputs;
    for (size_t index = 0; index < input_count; ++index)
      predictedInputs[index] = makeInput(InkStrokeEventType::Move, inputs[index]);
    const auto status = engine->engine.replacePredictedInputs(
        std::span<const InkStrokeInput>(predictedInputs.data(), input_count),
        current_time, engine->prediction);
    installPredictionFrame(engine);
    return static_cast<int32_t>(status.code);
  } catch (...) {
    engine->frame = {};
    engine->segments.clear();
    engine->contours.clear();
    clearView(engine->view);
    return InkEngineStatusException;
  }
}

int32_t ink_engine_mutate_batch_with_prediction(
    InkEngineRef engine, const InkEngineInput* real_inputs, size_t real_count,
    const InkEngineInput* predicted_inputs, size_t predicted_count,
    double current_time) noexcept {
  if (engine == nullptr || real_inputs == nullptr || real_count == 0 ||
      real_count > kMaxRealInputBatch ||
      (predicted_count != 0 && predicted_inputs == nullptr) ||
      predicted_count > kMaxPredictedInputBatch) {
    return InkEngineStatusInvalidInput;
  }
  return invoke(engine, [&](InkEngineOpaque* value) {
    std::array<InkStrokeInput, kMaxRealInputBatch> real;
    for (size_t index = 0; index < real_count; ++index)
      real[index] = makeInput(InkStrokeEventType::Move, real_inputs[index]);
    std::array<InkStrokeInput, kMaxPredictedInputBatch> predicted;
    for (size_t index = 0; index < predicted_count; ++index)
      predicted[index] = makeInput(InkStrokeEventType::Move, predicted_inputs[index]);
    return value->engine.updateBatchWithPrediction(
        std::span<const InkStrokeInput>(real.data(), real_count),
        std::span<const InkStrokeInput>(predicted.data(), predicted_count),
        current_time, value->frame);
  });
}

int32_t ink_engine_republish_real_contours(InkEngineRef engine) noexcept {
  return invoke(engine, [](InkEngineOpaque* value) {
    return value->engine.republishRealContours(value->frame);
  });
}

void ink_engine_cancel(InkEngineRef engine) noexcept {
  if (engine == nullptr) return;
  try {
    engine->engine.cancel();
    engine->frame = {};
    engine->segments.clear();
    engine->contours.clear();
    clearView(engine->view);
  } catch (...) {
    clearView(engine->view);
  }
}

const InkEngineFrameView* ink_engine_frame(InkEngineRef engine) noexcept {
  return engine == nullptr ? nullptr : &engine->view;
}

}  // extern "C"
