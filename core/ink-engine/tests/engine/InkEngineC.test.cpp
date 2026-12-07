#include "InkEngineC.h"
#include "ink-engine/tests/support/TestSupport.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <set>
#include <utility>
#include <vector>

namespace {
InkEngineInput input(double x, double y, double time) {
  return {.x = x, .y = y, .time = time, .pressure = -1.0,
          .tilt = -1.0, .orientation = -1.0};
}

void checkSegment(const InkEngineCubicSegment& segment) {
  CHECK(std::isfinite(segment.p0.x) && std::isfinite(segment.p0.y));
  CHECK(std::isfinite(segment.c1.x) && std::isfinite(segment.c1.y));
  CHECK(std::isfinite(segment.c2.x) && std::isfinite(segment.c2.y));
  CHECK(std::isfinite(segment.p3.x) && std::isfinite(segment.p3.y));
  CHECK(segment.sourceStart <= segment.sourceEnd);
}

struct FrameSnapshot {
  std::uint32_t type = 0;
  std::uint64_t revision = 0;
  std::uint64_t committedPointCount = 0;
  std::vector<InkEngineCubicSegment> segments;
  std::vector<InkEngineCubicContourRecord> contours;
  std::uint32_t dirtyKind = InkEngineDirtyFull;
  InkEnginePoint dirtyMin{};
  InkEnginePoint dirtyMax{};
};

FrameSnapshot snapshot(const InkEngineFrameView& frame) {
  FrameSnapshot result{.type = frame.type,
                       .revision = frame.revision,
                       .committedPointCount = frame.committedPointCount,
                       .dirtyKind = frame.dirtyKind,
                       .dirtyMin = frame.dirtyMin,
                       .dirtyMax = frame.dirtyMax};
  if (frame.segmentCount > 0)
    result.segments.assign(frame.segments, frame.segments + frame.segmentCount);
  if (frame.contourCount > 0)
    result.contours.assign(frame.contours, frame.contours + frame.contourCount);
  return result;
}

bool same(const InkEngineCubicSegment& a, const InkEngineCubicSegment& b) {
  return a.p0.x == b.p0.x && a.p0.y == b.p0.y &&
      a.c1.x == b.c1.x && a.c1.y == b.c1.y &&
      a.c2.x == b.c2.x && a.c2.y == b.c2.y &&
      a.p3.x == b.p3.x && a.p3.y == b.p3.y &&
      a.sourceStart == b.sourceStart && a.sourceEnd == b.sourceEnd;
}

bool same(const InkEngineCubicContourRecord& a,
          const InkEngineCubicContourRecord& b) {
  return a.segmentStart == b.segmentStart &&
      a.segmentCount == b.segmentCount && a.sourceStart == b.sourceStart &&
      a.sourceEnd == b.sourceEnd && a.closed == b.closed;
}

bool same(const FrameSnapshot& a, const FrameSnapshot& b);

bool sameGeometry(const FrameSnapshot& a, const FrameSnapshot& b) {
  if (a.segments.size() != b.segments.size() ||
      a.contours.size() != b.contours.size()) return false;
  for (std::size_t index = 0; index < a.segments.size(); ++index)
    if (!same(a.segments[index], b.segments[index])) return false;
  for (std::size_t index = 0; index < a.contours.size(); ++index)
    if (!same(a.contours[index], b.contours[index])) return false;
  return true;
}

InkEngineRef begun(double time) {
  InkEngineRef value = ink_engine_create();
  CHECK(value != nullptr);
  CHECK(ink_engine_configure_pen(value, 1.0, 4.0, 0.0, 1.0) == InkEngineStatusOk);
  CHECK(ink_engine_begin(value, input(0, 0, time)) == InkEngineStatusOk);
  return value;
}

using Vertices = std::set<std::pair<double, double>>;

Vertices vertices(const FrameSnapshot& frame) {
  Vertices result;
  for (const auto& segment : frame.segments) result.emplace(segment.p0.x, segment.p0.y);
  return result;
}

// Every outline vertex added or removed since `before` lies in `after`'s
// dirty region, so repainting only that region reproduces `after`.
bool coversChange(const FrameSnapshot& before, const FrameSnapshot& after) {
  if (after.dirtyKind == InkEngineDirtyFull) return true;
  const auto inside = [&after](const std::pair<double, double>& point) {
    return after.dirtyKind == InkEngineDirtyRegion &&
        point.first >= after.dirtyMin.x && point.first <= after.dirtyMax.x &&
        point.second >= after.dirtyMin.y && point.second <= after.dirtyMax.y;
  };
  const auto previous = vertices(before);
  const auto current = vertices(after);
  for (const auto& point : current)
    if (!previous.contains(point) && !inside(point)) return false;
  for (const auto& point : previous)
    if (!current.contains(point) && !inside(point)) return false;
  return true;
}

double widthOf(const FrameSnapshot& frame) {
  double low = frame.segments.front().p0.x;
  double high = low;
  for (const auto& segment : frame.segments) {
    low = std::min(low, segment.p0.x);
    high = std::max(high, segment.p0.x);
  }
  return high - low;
}

// Incremental dirty regions across real moves, prediction, a failed
// mutation, republication, and the final frame.
void checkDirtyBounds() {
  InkEngineRef engine = begun(10.0);
  CHECK(ink_engine_frame(engine)->dirtyKind == InkEngineDirtyFull);
  FrameSnapshot previous = snapshot(*ink_engine_frame(engine));
  double time = 10.0;
  constexpr int kMoves = 120;
  for (int move = 1; move <= kMoves; ++move) {
    time = 10.0 + move * 0.01;
    CHECK(ink_engine_update(engine, input(move * 2.0, std::sin(move * 0.3), time)) ==
          InkEngineStatusOk);
    const FrameSnapshot frame = snapshot(*ink_engine_frame(engine));
    CHECK(frame.dirtyKind == InkEngineDirtyRegion);
    CHECK(coversChange(previous, frame));
    previous = frame;
  }
  // A move repaints the replaceable end-taper window (48 units at this scale)
  // plus the new tip, not the whole stroke.
  CHECK(widthOf(previous) > 200.0);
  CHECK(previous.dirtyMax.x - previous.dirtyMin.x < 64.0);

  const double x = kMoves * 2.0;
  const double y = std::sin(kMoves * 0.3);
  const InkEngineInput real[] = {input(x + 1, y, time + 0.01)};
  const InkEngineInput predicted[] = {input(x + 4, y, time + 0.02),
                                      input(x + 7, y, time + 0.03)};
  CHECK(ink_engine_mutate_batch_with_prediction(engine, real, 1, predicted, 2, time + 0.01) ==
        InkEngineStatusOk);
  const FrameSnapshot prediction = snapshot(*ink_engine_frame(engine));
  CHECK(prediction.type == InkEngineFrameTypePrediction);
  CHECK(prediction.dirtyKind == InkEngineDirtyRegion);
  CHECK(coversChange(previous, prediction));

  // The failed replacement removes the prediction but returns no frame; the
  // next frame's region still covers that removal.
  CHECK(ink_engine_replace_predicted_inputs(engine, predicted, 2, 0.0) !=
        InkEngineStatusOk);
  CHECK(ink_engine_update(engine, input(x + 2, y, time + 0.02)) == InkEngineStatusOk);
  const FrameSnapshot afterFailure = snapshot(*ink_engine_frame(engine));
  CHECK(afterFailure.dirtyKind == InkEngineDirtyRegion);
  CHECK(coversChange(prediction, afterFailure));
  CHECK(afterFailure.dirtyMax.x >= x + 6.0);

  // Clearing an already hidden prediction changes nothing.
  CHECK(ink_engine_replace_predicted_inputs(engine, nullptr, 0, time + 0.02) ==
        InkEngineStatusOk);
  CHECK(ink_engine_frame(engine)->dirtyKind == InkEngineDirtyUnchanged);

  CHECK(ink_engine_republish_real_contours(engine) == InkEngineStatusOk);
  CHECK(ink_engine_frame(engine)->dirtyKind == InkEngineDirtyFull);
  CHECK(ink_engine_end(engine, input(x + 3, y, time + 0.03)) == InkEngineStatusOk);
  CHECK(ink_engine_frame(engine)->type == InkEngineFrameTypeFinal);
  CHECK(ink_engine_frame(engine)->dirtyKind == InkEngineDirtyFull);
  ink_engine_destroy(engine);
}

// Fused real + prediction moves, republication, and real-tail restoration.
void checkFusedPrediction() {
  const InkEngineInput real[] = {input(4, 0, 5.01)};
  const InkEngineInput predicted[] = {input(6, 0, 5.02), input(8, 0, 5.03)};

  InkEngineRef reference = begun(5.0);
  CHECK(ink_engine_update(reference, real[0]) == InkEngineStatusOk);
  const FrameSnapshot referenceReal = snapshot(*ink_engine_frame(reference));
  CHECK(referenceReal.type == InkEngineFrameTypeCommitted);
  CHECK(!referenceReal.contours.empty());
  CHECK(ink_engine_replace_predicted_inputs(reference, predicted, 2, 5.015) ==
        InkEngineStatusOk);
  const FrameSnapshot referencePrediction = snapshot(*ink_engine_frame(reference));
  CHECK(referencePrediction.type == InkEngineFrameTypePrediction);

  // A usable prediction yields one Prediction frame with the same geometry as
  // the two-call path.
  InkEngineRef fused = begun(5.0);
  CHECK(ink_engine_mutate_batch_with_prediction(
            fused, real, 1, predicted, 2, 5.015) == InkEngineStatusOk);
  const InkEngineFrameView* frame = ink_engine_frame(fused);
  CHECK(frame->type == InkEngineFrameTypePrediction);
  CHECK(frame->diagnostics.suppressionReason ==
        InkEnginePredictionSuppressionReasonNone);
  CHECK(sameGeometry(snapshot(*frame), referencePrediction));
  const std::uint64_t predictionRevision = frame->revision;

  // Republication restores exactly the real contours behind the prediction.
  CHECK(ink_engine_republish_real_contours(fused) == InkEngineStatusOk);
  const FrameSnapshot republished = snapshot(*ink_engine_frame(fused));
  CHECK(republished.type == InkEngineFrameTypeCommitted);
  CHECK(republished.revision > predictionRevision);
  CHECK(sameGeometry(republished, referenceReal));

  // A rejected prediction (clock older than the real input) falls back to the
  // complete real contours instead of failing or truncating the real tail.
  InkEngineRef rejected = begun(5.0);
  CHECK(ink_engine_mutate_batch_with_prediction(
            rejected, real, 1, predicted, 2, 5.005) == InkEngineStatusOk);
  frame = ink_engine_frame(rejected);
  CHECK(frame->type == InkEngineFrameTypeCommitted);
  CHECK(frame->diagnostics.suppressionReason ==
        InkEnginePredictionSuppressionReasonInvalidResult);
  CHECK(same(snapshot(*frame), referenceReal));

  // Predicted samples older than the real input are dropped; with nothing
  // left the real contours are published.
  InkEngineRef dropped = begun(5.0);
  const InkEngineInput stale[] = {input(5, 0, 5.005)};
  CHECK(ink_engine_mutate_batch_with_prediction(
            dropped, real, 1, stale, 1, 5.015) == InkEngineStatusOk);
  frame = ink_engine_frame(dropped);
  CHECK(frame->type == InkEngineFrameTypeCommitted);
  CHECK(frame->diagnostics.suppressionReason ==
        InkEnginePredictionSuppressionReasonModelNoUnstableOutput);
  CHECK(same(snapshot(*frame), referenceReal));
  ink_engine_destroy(dropped);

  // No prediction is the plain real update.
  InkEngineRef unpredicted = begun(5.0);
  CHECK(ink_engine_mutate_batch_with_prediction(
            unpredicted, real, 1, nullptr, 0, 5.015) == InkEngineStatusOk);
  CHECK(same(snapshot(*ink_engine_frame(unpredicted)), referenceReal));

  // A failed standalone replacement restores the real tail it replaced.
  CHECK(ink_engine_replace_predicted_inputs(unpredicted, predicted, 2, 5.015) ==
        InkEngineStatusOk);
  CHECK(ink_engine_replace_predicted_inputs(unpredicted, predicted, 2, 5.005) ==
        InkEngineStatusTimeWentBackwards);
  CHECK(ink_engine_republish_real_contours(unpredicted) == InkEngineStatusOk);
  CHECK(sameGeometry(snapshot(*ink_engine_frame(unpredicted)), referenceReal));

  // Prediction never becomes real state: later real input and the final frame
  // match the reference stroke.
  const InkEngineInput nextReal[] = {input(6, 0, 5.02)};
  const InkEngineInput nextPredicted[] = {input(9, 0, 5.03)};
  CHECK(ink_engine_update(reference, nextReal[0]) == InkEngineStatusOk);
  const FrameSnapshot referenceNext = snapshot(*ink_engine_frame(reference));
  CHECK(ink_engine_mutate_batch_with_prediction(
            fused, nextReal, 1, nextPredicted, 1, 5.025) == InkEngineStatusOk);
  CHECK(ink_engine_frame(fused)->type == InkEngineFrameTypePrediction);
  CHECK(ink_engine_republish_real_contours(fused) == InkEngineStatusOk);
  CHECK(sameGeometry(snapshot(*ink_engine_frame(fused)), referenceNext));
  CHECK(ink_engine_end(reference, input(8, 0, 5.03)) == InkEngineStatusOk);
  CHECK(ink_engine_end(fused, input(8, 0, 5.03)) == InkEngineStatusOk);
  const FrameSnapshot referenceFinal = snapshot(*ink_engine_frame(reference));
  CHECK(referenceFinal.type == InkEngineFrameTypeFinal);
  CHECK(sameGeometry(snapshot(*ink_engine_frame(fused)), referenceFinal));

  // Republication requires an active stroke.
  CHECK(ink_engine_republish_real_contours(fused) == InkEngineStatusNotInProgress);
  CHECK(ink_engine_republish_real_contours(nullptr) == InkEngineStatusInvalidInput);
  CHECK(ink_engine_mutate_batch_with_prediction(
            rejected, nullptr, 0, predicted, 2, 5.015) == InkEngineStatusInvalidInput);

  ink_engine_destroy(reference);
  ink_engine_destroy(fused);
  ink_engine_destroy(rejected);
  ink_engine_destroy(unpredicted);
}

bool same(const FrameSnapshot& a, const FrameSnapshot& b) {
  if (a.type != b.type || a.revision != b.revision ||
      a.committedPointCount != b.committedPointCount ||
      a.segments.size() != b.segments.size() ||
      a.contours.size() != b.contours.size()) return false;
  for (std::size_t index = 0; index < a.segments.size(); ++index)
    if (!same(a.segments[index], b.segments[index])) return false;
  for (std::size_t index = 0; index < a.contours.size(); ++index)
    if (!same(a.contours[index], b.contours[index])) return false;
  return true;
}
}

int main() {
  static_assert(INK_ENGINE_API_VERSION == 10u);
  CHECK(ink_engine_frame(nullptr) == nullptr);
  CHECK(ink_engine_configure_pen(nullptr, 1.0, 2.0, 0.5, 1.0) ==
        InkEngineStatusInvalidInput);
  InkEngineRef engine = ink_engine_create();
  CHECK(engine != nullptr);
  CHECK(ink_engine_configure_pen(engine, 1.0, 4.0, 0.0, 1.0) ==
        InkEngineStatusOk);
  CHECK(ink_engine_configure_pen(engine, 4.0, 1.0, 0.0, 1.0) ==
        InkEngineStatusInvalidInput);
  CHECK(ink_engine_begin(engine, input(0, 0, 0)) == InkEngineStatusOk);
  const InkEngineFrameView* frame = ink_engine_frame(engine);
  CHECK(frame->segmentCount == 0 && frame->contourCount == 0);

  CHECK(ink_engine_update(engine, input(4, 0, 0.01)) == InkEngineStatusOk);
  frame = ink_engine_frame(engine);
  CHECK(std::isfinite(frame->diagnostics.realMovingSpeed));
  CHECK(frame->diagnostics.realMovingSpeed >= 0.0);
  CHECK(frame->diagnostics.realNormalizedSpeed >= 0.0 &&
        frame->diagnostics.realNormalizedSpeed <= 1.0);
  for (size_t i = 0; i < frame->segmentCount; ++i) checkSegment(frame->segments[i]);
  for (size_t i = 0; i < frame->contourCount; ++i) {
    const auto& contour = frame->contours[i];
    CHECK(contour.closed == 1);
    CHECK(contour.segmentStart + contour.segmentCount <= frame->segmentCount);
    CHECK(contour.sourceStart <= contour.sourceEnd);
  }

  const InkEngineInput predicted[] = {input(6, 0, 0.02), input(8, 0, 0.03)};
  CHECK(ink_engine_replace_predicted_inputs(engine, predicted, 2, 0.015) ==
        InkEngineStatusOk);
  frame = ink_engine_frame(engine);
  CHECK(frame->type == InkEngineFrameTypePrediction);
  CHECK(frame->contourCount > 0);
  CHECK(std::isfinite(frame->diagnostics.predictedMovingSpeed));
  CHECK(frame->diagnostics.predictedMovingSpeed >= 0.0);
  CHECK(frame->diagnostics.predictedNormalizedSpeed >= 0.0 &&
        frame->diagnostics.predictedNormalizedSpeed <= 1.0);
  CHECK(ink_engine_replace_predicted_inputs(engine, nullptr, 0, 0.015) ==
        InkEngineStatusOk);
  frame = ink_engine_frame(engine);
  CHECK(frame->segmentCount == 0 && frame->contourCount == 0);
  CHECK(frame->diagnostics.suppressionReason ==
        InkEnginePredictionSuppressionReasonEmptyBatch);

  CHECK(ink_engine_end(engine, input(8, 0, 0.02)) == InkEngineStatusOk);
  frame = ink_engine_frame(engine);
  CHECK(frame->type == InkEngineFrameTypeFinal);
  CHECK(frame->contourCount > 0);
  for (size_t i = 0; i < frame->segmentCount; ++i) checkSegment(frame->segments[i]);
  for (size_t i = 0; i < frame->contourCount; ++i) {
    const auto& contour = frame->contours[i];
    CHECK(contour.closed == 1);
    CHECK(contour.segmentStart + contour.segmentCount <= frame->segmentCount);
  }

  ink_engine_cancel(engine);
  frame = ink_engine_frame(engine);
  CHECK(frame->segmentCount == 0 && frame->contourCount == 0);

  CHECK(ink_engine_begin(engine, input(0, 0, 1.0)) ==
        InkEngineStatusOk);
  const std::array<InkEngineInput, 2> moveBatch{
      input(2, 0, 1.01), input(4, 1, 1.02)};
  CHECK(ink_engine_mutate_batch(
            engine, 1u, moveBatch.data(), moveBatch.size()) ==
        InkEngineStatusOk);
  frame = ink_engine_frame(engine);
  CHECK(frame->diagnostics.queuedRealInputCount == 3);
  const std::array<InkEngineInput, 2> terminalBatch{
      input(5, 2, 1.03), input(6, 3, 1.04)};
  CHECK(ink_engine_mutate_batch(
            engine, 2u, terminalBatch.data(), terminalBatch.size()) ==
        InkEngineStatusOk);
  frame = ink_engine_frame(engine);
  CHECK(frame->type == InkEngineFrameTypeFinal);
  CHECK(frame->diagnostics.queuedRealInputCount == 5);

  CHECK(ink_engine_begin(engine, input(0, 0, 2.0)) ==
        InkEngineStatusOk);
  const std::array<InkEngineInput, 2> invalidBatch{
      input(1, 0, 2.1), input(2, 0, 2.0)};
  CHECK(ink_engine_mutate_batch(
            engine, 1u, invalidBatch.data(), invalidBatch.size()) ==
        InkEngineStatusTimeWentBackwards);
  CHECK(ink_engine_update(engine, input(3, 0, 2.2)) ==
        InkEngineStatusOk);

  auto runPredictionReplacement = []() {
    InkEngineRef value = ink_engine_create();
    CHECK(value != nullptr);
    CHECK(ink_engine_configure_pen(value, 1.0, 4.0, 0.0, 1.0) ==
          InkEngineStatusOk);
    CHECK(ink_engine_begin(value, input(0, 0, 3.0)) ==
          InkEngineStatusOk);
    CHECK(ink_engine_update(value, input(4, 0, 3.01)) ==
          InkEngineStatusOk);
    FrameSnapshot real = snapshot(*ink_engine_frame(value));
    const InkEngineInput firstPrediction[] = {input(6, 0, 3.02)};
    CHECK(ink_engine_replace_predicted_inputs(
              value, firstPrediction, 1, 3.015) == InkEngineStatusOk);
    FrameSnapshot prediction = snapshot(*ink_engine_frame(value));
    CHECK(prediction.type == InkEngineFrameTypePrediction);
    CHECK(!prediction.contours.empty());

    const InkEngineInput revisedPrediction[] = {
        input(6, 0, 3.02), input(8, 0, 3.03)};
    CHECK(ink_engine_replace_predicted_inputs(
              value, revisedPrediction, 2, 3.025) == InkEngineStatusOk);
    FrameSnapshot revised = snapshot(*ink_engine_frame(value));
    CHECK(revised.type == InkEngineFrameTypePrediction);
    CHECK(!revised.contours.empty());

    CHECK(ink_engine_replace_predicted_inputs(value, nullptr, 0, 3.025) ==
          InkEngineStatusOk);
    FrameSnapshot empty = snapshot(*ink_engine_frame(value));
    CHECK(empty.type == InkEngineFrameTypePrediction);
    CHECK(empty.segments.empty() && empty.contours.empty());
    CHECK(prediction.contours.size() != empty.contours.size());
    CHECK(real.contours.size() != empty.contours.size());

    CHECK(ink_engine_update(value, input(6, 0, 3.02)) ==
          InkEngineStatusOk);
    FrameSnapshot realAfterPrediction = snapshot(*ink_engine_frame(value));
    CHECK(ink_engine_end(value, input(8, 0, 3.03)) ==
          InkEngineStatusOk);
    FrameSnapshot final = snapshot(*ink_engine_frame(value));
    CHECK(final.type == InkEngineFrameTypeFinal);
    ink_engine_destroy(value);
    return std::array{real, prediction, revised, empty, realAfterPrediction, final};
  };

  const auto predictedSequence = runPredictionReplacement();
  InkEngineRef reference = ink_engine_create();
  CHECK(reference != nullptr);
  CHECK(ink_engine_configure_pen(reference, 1.0, 4.0, 0.0, 1.0) ==
        InkEngineStatusOk);
  CHECK(ink_engine_begin(reference, input(0, 0, 3.0)) ==
        InkEngineStatusOk);
  CHECK(ink_engine_update(reference, input(4, 0, 3.01)) ==
        InkEngineStatusOk);
  const FrameSnapshot referenceReal =
      snapshot(*ink_engine_frame(reference));
  CHECK(ink_engine_update(reference, input(6, 0, 3.02)) ==
        InkEngineStatusOk);
  const FrameSnapshot referenceAfterPrediction =
      snapshot(*ink_engine_frame(reference));
  CHECK(ink_engine_end(reference, input(8, 0, 3.03)) ==
        InkEngineStatusOk);
  const FrameSnapshot referenceFinal =
      snapshot(*ink_engine_frame(reference));
  CHECK(same(predictedSequence[0], referenceReal));
  CHECK(same(predictedSequence[4], referenceAfterPrediction));
  CHECK(same(predictedSequence[5], referenceFinal));
  ink_engine_destroy(reference);

  ink_engine_destroy(engine);
  checkFusedPrediction();
  checkDirtyBounds();
  return 0;
}
