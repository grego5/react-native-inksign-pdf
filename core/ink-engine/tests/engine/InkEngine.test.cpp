#include "InkEngine.hpp"
#include "engine/InkEngineInternal.hpp"
#include "modeling/SignatureStrokeStyle.hpp"
#include "modeling/VelocityWidthModel.hpp"
#include "ink-engine/tests/support/TestSupport.hpp"

#include <cmath>
#include <iostream>
#include <algorithm>
#include <array>
#include <limits>
#include <numbers>
#include <span>
#include <stdexcept>
#include <vector>

using namespace margelo::nitro::inksignpdf;
using namespace margelo::nitro::inksignpdf::detail;
using StrokeContourCollection = margelo::nitro::inksignpdf::StrokeContourCollection;
using StrokeContour = margelo::nitro::inksignpdf::StrokeContour;

namespace {

InkStrokeInput input(InkStrokeEventType type, double x, double y, double time) {
  return {.eventType = type, .position = {x, y}, .time = time, .pressure = 0.5};
}

bool same(Vec2 a, Vec2 b) { return a.x == b.x && a.y == b.y; }
bool same(const StrokeContour& a, const StrokeContour& b) {
  if (a.sourceStart != b.sourceStart || a.sourceEnd != b.sourceEnd ||
      a.path.closed != b.path.closed ||
      a.path.segments.size() != b.path.segments.size()) return false;
  for (std::size_t i = 0; i < a.path.segments.size(); ++i) {
    const auto& x = a.path.segments[i];
    const auto& y = b.path.segments[i];
    if (!same(x.p0, y.p0) || !same(x.c1, y.c1) || !same(x.c2, y.c2) ||
        !same(x.p3, y.p3) || x.sourceStart != y.sourceStart ||
        x.sourceEnd != y.sourceEnd) return false;
  }
  return true;
}
bool same(const StrokeContourCollection& a,
          const StrokeContourCollection& b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (!same(a[i], b[i])) return false;
  return true;
}

std::size_t taperSuffixCount(const std::vector<ModeledPoint>& points,
                             double maximumDistance) {
  std::size_t start = points.size();
  double remaining = 0.0;
  for (std::size_t index = points.size(); index-- > 0;) {
    if (remaining <= maximumDistance) start = index;
    if (index > 0) remaining += points[index].distance;
  }
  return points.size() - start;
}

struct Renderer {
  StrokeContourCollection contours;

  void apply(const InkStrokeFrame& frame) {
    contours = frame.contours;
  }
};

std::vector<InkStrokeFrame> captureRealFrames(
    const InkStrokeConfig& config, const std::vector<InkStrokeInput>& inputs,
    bool reuseOutput) {
  InkEngine engine(config);
  std::vector<InkStrokeFrame> result;
  result.reserve(inputs.size() - 1);
  InkStrokeFrame reused;
  CHECK(engine.begin(inputs.front(), reused).ok());
  for (std::size_t index = 1; index < inputs.size(); ++index) {
    if (reuseOutput) {
      CHECK(engine.update(inputs[index], reused).ok());
      result.push_back(reused);
    } else {
      InkStrokeFrame fresh;
      CHECK(engine.update(inputs[index], fresh).ok());
      result.push_back(fresh);
    }
  }
  return result;
}

void checkContours(const StrokeContourCollection& contours) {
  for (const auto& contour : contours) {
    CHECK(contour.path.closed);
    CHECK(!contour.path.segments.empty());
    for (std::size_t i = 0; i < contour.path.segments.size(); ++i) {
      const auto& segment = contour.path.segments[i];
      const auto& next = contour.path.segments[(i + 1) % contour.path.segments.size()];
      CHECK(same(segment.p3, next.p0));
      for (const Vec2 point : {segment.p0, segment.c1, segment.c2, segment.p3}) {
        CHECK(std::isfinite(point.x));
        CHECK(std::isfinite(point.y));
      }
    }
  }
}

// Applies [update] and reports a seam exception as a test failure.
template <typename Mutation>
InkStrokeStatus guarded(Mutation&& mutation) {
  try {
    return mutation();
  } catch (const std::logic_error& error) {
    std::cerr << "unexpected engine exception: " << error.what() << std::endl;
    CHECK(false);
    return {InkStrokeStatusCode::InvalidInput, error.what()};
  }
}

// diagnostics/s26.csv: a pen held still past the stable horizon before moving.
InkStrokeConfig s26Config() {
  return {.minWidth = 0.969841003, .maxWidth = 1.939682005,
          .logicalDisplayUnitsPerPageUnit = 2.062193694, .smoothing = 0.4};
}

std::vector<InkStrokeInput> s26StationaryPrefix() {
  return {input(InkStrokeEventType::Down, 118.579790888, 704.076450038, 0.0),
          input(InkStrokeEventType::Move, 118.579790888, 704.076450038, 0.007544),
          input(InkStrokeEventType::Move, 118.579790888, 704.076450038, 0.015630)};
}

void checkStationaryStartSeams() {
  const auto prefix = s26StationaryPrefix();
  const auto firstMove =
      input(InkStrokeEventType::Move, 115.715729177, 702.500458408, 0.023943);
  const auto secondMove =
      input(InkStrokeEventType::Move, 111.2, 701.0, 0.032);
  const auto up = input(InkStrokeEventType::Up, 106.8, 699.4, 0.040);

  // Stationary moves publish no geometry, then the first moving sample does.
  {
    InkEngine engine(s26Config());
    InkStrokeFrame frame;
    CHECK(engine.begin(prefix[0], frame).ok());
    for (std::size_t index = 1; index < prefix.size(); ++index) {
      CHECK(engine.update(prefix[index], frame).ok());
      CHECK(frame.contours.empty());
    }
    CHECK(guarded([&] { return engine.update(firstMove, frame); }).ok());
    CHECK(!frame.contours.empty());
    checkContours(frame.contours);
    CHECK(guarded([&] { return engine.update(secondMove, frame); }).ok());
    checkContours(frame.contours);
    CHECK(guarded([&] { return engine.end(up, frame); }).ok());
    CHECK(frame.isFinal());
    CHECK(!frame.contours.empty());
    checkContours(frame.contours);
  }

  // smoothing = 0 stabilizes every sample, so one stationary move is enough.
  {
    InkStrokeConfig config = s26Config();
    config.smoothing = 0.0;
    InkEngine engine(config);
    InkStrokeFrame frame;
    CHECK(engine.begin(input(InkStrokeEventType::Down, 4.0, 3.0, 0.0), frame).ok());
    CHECK(engine.update(input(InkStrokeEventType::Move, 4.0, 3.0, 0.008), frame).ok());
    CHECK(frame.contours.empty());
    CHECK(guarded([&] {
      return engine.update(input(InkStrokeEventType::Move, 9.0, 3.0, 0.016), frame);
    }).ok());
    CHECK(!frame.contours.empty());
    checkContours(frame.contours);
    CHECK(guarded([&] {
      return engine.end(input(InkStrokeEventType::Up, 14.0, 4.0, 0.024), frame);
    }).ok());
    CHECK(frame.isFinal());
    CHECK(!frame.contours.empty());
    checkContours(frame.contours);
  }

  // The first movement may arrive with the terminal sample.
  {
    InkEngine engine(s26Config());
    InkStrokeFrame frame;
    CHECK(engine.begin(prefix[0], frame).ok());
    for (std::size_t index = 1; index < prefix.size(); ++index)
      CHECK(engine.update(prefix[index], frame).ok());
    const std::array terminal{firstMove, secondMove, up};
    CHECK(guarded([&] {
      return engine.endBatch(std::span<const InkStrokeInput>(terminal), frame);
    }).ok());
    CHECK(frame.isFinal());
    CHECK(!frame.contours.empty());
    checkContours(frame.contours);
  }

  // A stationary prefix past the horizon that never moves is still a dot.
  {
    InkEngine engine(s26Config());
    InkStrokeFrame frame;
    CHECK(engine.begin(prefix[0], frame).ok());
    for (std::size_t index = 1; index < prefix.size(); ++index)
      CHECK(engine.update(prefix[index], frame).ok());
    const auto stationaryUp = input(InkStrokeEventType::Up, prefix[0].position.x,
                                    prefix[0].position.y, 0.030);
    CHECK(engine.end(stationaryUp, frame).ok());
    CHECK(frame.isFinal());
    CHECK(frame.committedPointCount == 1);
    CHECK(frame.modeledPoints.size() == 1);
    CHECK(frame.contours.size() == 1);
    checkContours(frame.contours);
  }

  // The fused real + prediction mutation crosses the same seam.
  {
    InkEngine engine(s26Config());
    InkStrokeFrame frame;
    CHECK(engine.begin(prefix[0], frame).ok());
    const std::array predicted{
        input(InkStrokeEventType::Move, 118.579790888, 704.076450038, 0.012)};
    CHECK(engine.updateBatchWithPrediction(
        std::span<const InkStrokeInput>(&prefix[1], 1),
        std::span<const InkStrokeInput>(predicted), 0.008, frame).ok());
    CHECK(engine.update(prefix[2], frame).ok());
    const std::array predictedAfterMove{
        input(InkStrokeEventType::Move, 113.0, 701.6, 0.030),
        input(InkStrokeEventType::Move, 110.4, 700.7, 0.036)};
    CHECK(guarded([&] {
      return engine.updateBatchWithPrediction(
          std::span<const InkStrokeInput>(&firstMove, 1),
          std::span<const InkStrokeInput>(predictedAfterMove), 0.024, frame);
    }).ok());
    CHECK(!frame.contours.empty());
    checkContours(frame.contours);
    CHECK(guarded([&] { return engine.end(up, frame); }).ok());
    CHECK(frame.isFinal());
    CHECK(!frame.contours.empty());
    checkContours(frame.contours);
  }
}

// Frames without modeled points, prediction speeds, and contour storage reuse.
// A long live stroke fixes its tip states as soon as they are stable. A fast
// lift then tapers back past that frontier, so end() restarts upstream
// extrusion and still publishes one valid closed final contour.
void checkFinishTaperRestart() {
  InkEngine engine({.smoothing = 0.4});
  InkStrokeFrame frame;
  engine.enableDiagnostics(true);
  CHECK(engine.begin(input(InkStrokeEventType::Down, 0, 0, 0), frame).ok());
  constexpr int kMoves = 120;
  double previousWidth = 0.0;
  std::uint64_t previousRevision = frame.revision;
  for (int move = 1; move <= kMoves; ++move) {
    // Accelerates steadily, so the lift is a fast flick with a long taper.
    const double x = 0.02 * move * move;
    CHECK(engine.update(input(InkStrokeEventType::Move, x, 0, move / 360.0),
                        frame).ok());
    CHECK(frame.revision >= previousRevision);
    previousRevision = frame.revision;
    checkContours(frame.contours);
    double minimumX = 1e300;
    double maximumX = -1e300;
    for (const auto& contour : frame.contours)
      for (const auto& segment : contour.path.segments) {
        minimumX = std::min(minimumX, segment.p0.x);
        maximumX = std::max(maximumX, segment.p0.x);
      }
    previousWidth = maximumX - minimumX;
  }
  CHECK(previousWidth > 200.0);
  const double lastX = 0.02 * kMoves * kMoves;
  CHECK(engine.end(input(InkStrokeEventType::Up, lastX, 0, (kMoves + 1) / 360.0),
                   frame).ok());
  CHECK(frame.isFinal());
  CHECK(frame.revision > previousRevision);
  CHECK(frame.contours.size() == 1);
  checkContours(frame.contours);
  const auto terminal = engine.terminalDiagnostic();
  CHECK(terminal.valid);
  // A saturated flick tapers over most of its 4-diameter maximum.
  CHECK(terminal.selectedTaperDistance > 2.0 * InkStrokeConfig{}.maxWidth);
  CHECK(terminal.taperMultiplier < 0.5);
  // The final outline narrows to the reported tapered radius at the lift.
  double tipHalfHeight = 0.0;
  for (const auto& segment : frame.contours.front().path.segments)
    if (segment.p0.x > lastX - 0.5) tipHalfHeight = std::max(tipHalfHeight, std::abs(segment.p0.y));
  CHECK(std::abs(tipHalfHeight - terminal.taperedRadius) < 0.05);
}

// A stroke runs down, loops 180 degrees at the bottom and flicks up-right.
// `mirror` -1 reflects it across the y axis, reversing the turn direction.
std::vector<InkStrokeInput> loopIntoFlick(double mirror) {
  constexpr double kDt = 1.0 / 360.0;
  std::vector<InkStrokeInput> inputs;
  double time = 0.0;
  double x = 0.0;
  double y = 0.0;
  inputs.push_back(input(InkStrokeEventType::Down, 0.0, 0.0, 0.0));
  const auto move = [&] {
    time += kDt;
    inputs.push_back(input(InkStrokeEventType::Move, mirror * x, y, time));
  };
  for (int i = 0; i < 36; ++i) {
    y += 600.0 * kDt;
    move();
  }
  constexpr double kRadius = 12.0;
  const double centerX = x + kRadius;
  const double centerY = y;
  for (double angle = std::numbers::pi; angle > 0.0;) {
    angle = std::max(0.0, angle - 900.0 * kDt / kRadius);
    x = centerX + kRadius * std::cos(angle);
    y = centerY + kRadius * std::sin(angle);
    move();
  }
  const double heading = -std::numbers::pi / 2.0 + 0.5;
  double speed = 900.0;
  for (double travelled = 0.0; travelled < 140.0;) {
    speed = std::min(3200.0, speed + 18000.0 * kDt);
    const double step = speed * kDt;
    travelled += step;
    x += step * std::cos(heading);
    y += step * std::sin(heading);
    move();
  }
  inputs.push_back(input(InkStrokeEventType::Up, mirror * x, y, time));
  return inputs;
}

double distanceToPolyline(Vec2 point, const std::vector<InkStrokeInput>& line) {
  double best = 1e300;
  for (std::size_t i = 1; i < line.size(); ++i) {
    const Vec2 a = line[i - 1].position;
    const Vec2 b = line[i].position;
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    const double lengthSquared = dx * dx + dy * dy;
    const double t = lengthSquared > 0.0
        ? std::clamp(((point.x - a.x) * dx + (point.y - a.y) * dy) /
                         lengthSquared,
                     0.0, 1.0)
        : 0.0;
    best = std::min(best, std::hypot(point.x - (a.x + t * dx),
                                     point.y - (a.y + t * dy)));
  }
  return best;
}

void checkFinishTurnFlickShave() {
  const InkStrokeConfig config{.minWidth = 2.0, .maxWidth = 4.0, .smoothing = 0.4};
  double biases[2] = {};
  for (int side = 0; side < 2; ++side) {
    const auto inputs = loopIntoFlick(side == 0 ? 1.0 : -1.0);
    InkEngine engine(config);
    InkStrokeFrame frame;
    engine.enableDiagnostics(true);
    CHECK(engine.begin(inputs.front(), frame).ok());
    for (std::size_t i = 1; i + 1 < inputs.size(); ++i) {
      CHECK(engine.update(inputs[i], frame).ok());
      checkContours(frame.contours);
    }
    CHECK(engine.end(inputs.back(), frame).ok());
    CHECK(frame.isFinal());
    CHECK(frame.contours.size() == 1);
    checkContours(frame.contours);
    const auto terminal = engine.terminalDiagnostic();
    CHECK(terminal.valid);
    CHECK(terminal.taperMultiplier < 0.5);
    biases[side] = terminal.lateralBias;
    // Shifted tips stay inside the body: the outline never bulges past the
    // widest radius around the drawn path (plus smoothing slack).
    for (const auto& segment : frame.contours.front().path.segments)
      CHECK(distanceToPolyline(segment.p0, inputs) <= 0.5 * config.maxWidth + 0.5);
  }
  // Down, around the bottom and up turns with negative cross(t_prev, t_next)
  // in y-down page space; the mirrored stroke turns the other way.
  CHECK(biases[0] < -0.3);
  CHECK(std::abs(biases[0] + biases[1]) < 1e-6);
}

void checkFrameCopiesAndContourReuse() {
  const InkStrokeConfig config{.minWidth = 1.0, .maxWidth = 4.0};
  constexpr int kMoves = 200;
  const auto point = [](int move) {
    return input(InkStrokeEventType::Move, move * 1.5, 10.0 * std::sin(move * 0.2),
                 move * 0.008);
  };

  InkEngine copying(config);
  InkEngine lean(config);
  lean.setFrameModeledPointsEnabled(false);
  InkStrokeFrame copied;
  InkStrokeFrame leanFrame;
  CHECK(copying.begin(input(InkStrokeEventType::Down, 0, 0, 0), copied).ok());
  CHECK(lean.begin(input(InkStrokeEventType::Down, 0, 0, 0), leanFrame).ok());
  std::uint64_t warmGrowth = 0;
  for (int move = 1; move <= kMoves; ++move) {
    CHECK(copying.update(point(move), copied).ok());
    CHECK(lean.update(point(move), leanFrame).ok());
    if (move == 20) warmGrowth = lean.workStats().contourCapacityGrowth;
  }
  CHECK(!copied.modeledPoints.empty());
  CHECK(leanFrame.modeledPoints.empty());
  CHECK(!lean.modeledPoints().empty());
  CHECK(same(copied.contours, leanFrame.contours));
  // Geometric reuse: contour storage grows a logarithmic number of times.
  const std::uint64_t growth = lean.workStats().contourCapacityGrowth;
  CHECK(growth - warmGrowth < kMoves / 10);
  CHECK(lean.republishRealContours(leanFrame).ok());
  CHECK(lean.workStats().contourCapacityGrowth == growth);

  const std::array<InkStrokeInput, 1> real = {point(kMoves + 1)};
  const std::array<InkStrokeInput, 2> predicted = {point(kMoves + 2), point(kMoves + 3)};
  CHECK(lean.updateBatchWithPrediction(real, predicted, real[0].time, leanFrame).ok());
  CHECK(leanFrame.type == InkStrokeFrameType::Prediction);
  CHECK(leanFrame.diagnostics.predictedMovingSpeed > 0.0);
  CHECK(leanFrame.diagnostics.predictedNormalizedSpeed > 0.0);

  auto up = point(kMoves + 4);
  up.eventType = InkStrokeEventType::Up;
  CHECK(copying.end(up, copied).ok());
  CHECK(lean.end(up, leanFrame).ok());
  CHECK(!copied.modeledPoints.empty());
  CHECK(leanFrame.modeledPoints.empty());
}

void checkThinStrokeTaperNotTruncated() {
  InkStrokeConfig thinConfig;
  thinConfig.minWidth = 0.3;
  thinConfig.maxWidth = 0.6;
  thinConfig.smoothing = 0.0;
  thinConfig.logicalDisplayUnitsPerPageUnit = 1.0;

  InkEngine engine(thinConfig);
  InkStrokeFrame frame;
  CHECK(engine.begin(input(InkStrokeEventType::Down, 0.0, 0.0, 0.0), frame).ok());
  for (int index = 1; index <= 20; ++index) {
    CHECK(engine.update(
        input(InkStrokeEventType::Move, index * 10.0, 0.0, index * 0.003),
        frame).ok());
  }
  CHECK(engine.end(
      input(InkStrokeEventType::Up, 210.0, 0.0, 21 * 0.003), frame).ok());
  CHECK(frame.isFinal());
  CHECK(frame.contours.size() == 1);
  CHECK(frame.contours.front().path.closed);
  double maxContourX = -std::numeric_limits<double>::infinity();
  for (const auto& segment : frame.contours.front().path.segments) {
    maxContourX = std::max({maxContourX, segment.p0.x, segment.p3.x});
  }
  CHECK(maxContourX >= 210.0 - 0.1);
}

void checkPredictionCurveDamping() {
  InkStrokeConfig cfg;
  cfg.smoothing = 0.0;
  cfg.logicalDisplayUnitsPerPageUnit = 1.0;

  // Straight fast stroke keeps full prediction lead.
  InkEngine straight(cfg);
  InkStrokeFrame frame;
  CHECK(straight.begin(input(InkStrokeEventType::Down, 0.0, 0.0, 0.0), frame).ok());
  for (int i = 1; i <= 5; ++i) {
    CHECK(straight.update(
        input(InkStrokeEventType::Move, i * 10.0, 0.0, i * 0.005), frame).ok());
  }
  InkStrokePredictionFrame straightPred;
  CHECK(straight.replacePredictedInputs(
      std::span<const InkStrokeInput>(
          std::array{input(InkStrokeEventType::Move, 70.0, 0.0, 0.035)}),
      0.035, straightPred).ok());
  CHECK(straightPred.diagnostics.suppressionReason ==
        InkStrokePredictionSuppressionReason::None);
  CHECK(straightPred.diagnostics.modeledPredictionTemporalLead > 0.008);

  // Sharp 90-degree turn drops turnFactor below 0.25 and suppresses prediction.
  InkEngine turning(cfg);
  CHECK(turning.begin(input(InkStrokeEventType::Down, 0.0, 0.0, 0.0), frame).ok());
  for (int i = 1; i <= 4; ++i) {
    CHECK(turning.update(
        input(InkStrokeEventType::Move, i * 10.0, 0.0, i * 0.005), frame).ok());
  }
  CHECK(turning.update(
      input(InkStrokeEventType::Move, 40.0, 10.0, 0.025), frame).ok());
  InkStrokePredictionFrame turnPred;
  CHECK(turning.replacePredictedInputs(
      std::span<const InkStrokeInput>(
          std::array{input(InkStrokeEventType::Move, 40.0, 30.0, 0.035)}),
      0.035, turnPred).ok());
  CHECK(turnPred.diagnostics.suppressionReason ==
        InkStrokePredictionSuppressionReason::ModelNoUnstableOutput);
}

// A curving stroke whose prediction is shortened by turn damping, with every
// timestamp offset by `start`.
InkStrokePredictionFrame dampedArcPrediction(double start) {
  InkStrokeConfig cfg;
  cfg.smoothing = 0.0;
  InkEngine engine(cfg);
  InkStrokeFrame frame;
  constexpr double kRadius = 60.0;
  constexpr double kStep = 0.2;
  const auto arc = [&](InkStrokeEventType type, int index) {
    const double angle = kStep * index;
    return input(type, kRadius * std::sin(angle),
                 kRadius * (1.0 - std::cos(angle)), start + index * 0.005);
  };
  CHECK(engine.begin(arc(InkStrokeEventType::Down, 0), frame).ok());
  for (int index = 1; index <= 6; ++index)
    CHECK(engine.update(arc(InkStrokeEventType::Move, index), frame).ok());
  InkStrokePredictionFrame prediction;
  const std::array predicted{arc(InkStrokeEventType::Move, 7),
                             arc(InkStrokeEventType::Move, 8)};
  CHECK(engine.replacePredictedInputs(predicted, start + 0.03, prediction).ok());
  return prediction;
}

// Turn damping measures the lead in one clock, so a stroke that starts late
// on the platform clock is predicted exactly like one that starts at zero.
void checkPredictionStrokeStartInvariance() {
  const auto early = dampedArcPrediction(0.0);
  const auto late = dampedArcPrediction(1000.0);
  for (const auto* frame : {&early, &late}) {
    const auto& diagnostics = frame->diagnostics;
    CHECK(diagnostics.suppressionReason ==
          InkStrokePredictionSuppressionReason::None);
    CHECK((diagnostics.validityFlags &
           InkStrokeDiagnosticRenderedPredictionEndpoint) != 0);
    // Shortened: the published lead is behind the model's, never before the
    // latest real contact.
    CHECK(diagnostics.renderedPredictionTemporalLead > 0.0);
    CHECK(diagnostics.renderedPredictionTemporalLead <
          diagnostics.modeledPredictionTemporalLead - 1e-6);
    // The terminal cross-section spans the last tip, centered on it.
    CHECK((diagnostics.validityFlags &
           InkStrokeDiagnosticTerminalCrossSection) != 0);
    const double crossWidth = detail::length(detail::subtract(
        diagnostics.terminalLeftEndpoint, diagnostics.terminalRightEndpoint));
    CHECK(crossWidth > 0.1 && crossWidth <= InkStrokeConfig{}.maxWidth + 1e-6);
  }
  const auto near = [](double a, double b) { return std::abs(a - b) < 1e-6; };
  CHECK(near(early.diagnostics.renderedPredictionTemporalLead,
             late.diagnostics.renderedPredictionTemporalLead));
  CHECK(near(early.diagnostics.modeledPredictionTemporalLead,
             late.diagnostics.modeledPredictionTemporalLead));
  CHECK(near(early.diagnostics.predictedMovingSpeed,
             late.diagnostics.predictedMovingSpeed));
  CHECK(early.contours.size() == late.contours.size());
  for (std::size_t c = 0;
       c < std::min(early.contours.size(), late.contours.size()); ++c) {
    const auto& a = early.contours[c].path.segments;
    const auto& b = late.contours[c].path.segments;
    CHECK(a.size() == b.size());
    for (std::size_t s = 0; s < std::min(a.size(), b.size()); ++s)
      CHECK(near(a[s].p3.x, b[s].p3.x) && near(a[s].p3.y, b[s].p3.y));
  }
}

}  // namespace

void checkPredictionLeadShortening() {
  using detail::CenterlineState;
  const CenterlineState base{.position = {0, 0}, .time = 1.0};
  const auto sample = [](double x, double time) {
    return CenterlineState{.position = {x, 0}, .time = time};
  };
  // A kept sample exactly on the shortened lead ends the suffix; no capped
  // copy with the same time follows it.
  std::vector<CenterlineState> exact{sample(1, 1.25), sample(2, 1.5),
                                     sample(3, 1.75), sample(4, 2.0)};
  CHECK(detail::engine::shortenPredictionLead(exact, base, 0.5));
  CHECK(exact.size() == 2);
  CHECK(exact.back().time == 1.5);
  // Otherwise the boundary sample is interpolated once.
  std::vector<CenterlineState> between{sample(1, 1.25), sample(2, 1.5),
                                       sample(3, 1.75), sample(4, 2.0)};
  CHECK(detail::engine::shortenPredictionLead(between, base, 0.625));
  CHECK(between.size() == 3);
  CHECK(between.back().time == 1.625);
  CHECK(std::abs(between.back().position.x - 2.5) < 1e-12);
  for (std::size_t index = 1; index < between.size(); ++index)
    CHECK(between[index].time > between[index - 1].time);
  std::vector<CenterlineState> none{sample(1, 1.25)};
  CHECK(!detail::engine::shortenPredictionLead(none, base, 0.0));
}

int main() {
  checkPredictionLeadShortening();
  InkStrokeConfig config;
  config.smoothing = 0.0;
  for (const InkStrokeConfig invalid : {
           InkStrokeConfig{.minWidth = 0.0},
           InkStrokeConfig{.minWidth = 8.0, .maxWidth = 2.0},
           InkStrokeConfig{.smoothing = -0.1}, InkStrokeConfig{.smoothing = 1.1},
           InkStrokeConfig{.logicalDisplayUnitsPerPageUnit = 0.0},
           InkStrokeConfig{.logicalDisplayUnitsPerPageUnit =
                            std::numeric_limits<double>::quiet_NaN()}}) {
    bool threw = false;
    try { InkEngine invalidEngine(invalid); }
    catch (const std::invalid_argument&) { threw = true; }
    CHECK(threw);
  }

  InkEngine engine(config);
  InkStrokeFrame frame;
  const InkStrokeConfig originalConfig = engine.config();
  InkStrokeConfig invalidConfig = originalConfig;
  invalidConfig.maxWidth = 0.0;
  CHECK(engine.setConfig(invalidConfig).code == InkStrokeStatusCode::InvalidInput);
  CHECK(engine.update(input(InkStrokeEventType::Move, 1, 1, 0), frame).code ==
        InkStrokeStatusCode::NotInProgress);
  CHECK(engine.begin(input(InkStrokeEventType::Down, 0, 0, 0), frame).ok());
  CHECK(frame.contours.empty());
  CHECK(engine.setConfig(config).code == InkStrokeStatusCode::ReconfigureWhileInProgress);

  detail::SignatureStrokeStyle widthStyle(1.0, 2.0);
  CHECK(widthStyle.logicalDisplayUnitsPerPageUnit() == 1.0);

  VelocityWidthModel widthModel(widthStyle);
  const auto start = widthModel.begin(
      {.eventType = InkStrokeEventType::Down, .position = {0.0, 0.0}, .time = 0.0},
      {1200.0, 0.0});
  CHECK(start.radius == widthStyle.minimumRadius());
  CHECK(start.responseAlpha == 0.0);
  CHECK(start.dtSeconds == 0.0);
  CHECK(start.turnFactor == 1.0);
  CHECK(start.effectiveSpeedDisplay == 1200.0);
  const auto oneDistance = widthModel.update(
      {.eventType = InkStrokeEventType::Move, .position = {8.0, 0.0}, .time = 0.1},
      {1200.0, 0.0});
  CHECK(oneDistance.segmentDistance == 8.0);
  CHECK(oneDistance.responseDistancePage == widthStyle.responseDistancePage());
  CHECK(std::abs(oneDistance.responseAlpha -
                 (-std::expm1(-8.0 / widthStyle.responseDistancePage()))) <
        1e-12);
  CHECK(oneDistance.radius >= widthStyle.minimumRadius());
  CHECK(oneDistance.radius <= widthStyle.maximumRadius());
  const auto zeroDistance = widthModel.update(
      {.eventType = InkStrokeEventType::Move, .position = {8.0, 0.0}, .time = 0.2},
      {0.0, 0.0});
  CHECK(zeroDistance.radius == oneDistance.radius);
  CHECK(zeroDistance.segmentDistance == 0.0);
  CHECK(zeroDistance.responseDistancePage == widthStyle.responseDistancePage(true));
  CHECK(zeroDistance.responseAlpha == 0.0);

  detail::SignatureStrokeStyle fixedStyle(0.0, 0.0);
  VelocityWidthModel fixedModel(fixedStyle);
  CHECK(fixedModel.begin(
            {.eventType = InkStrokeEventType::Down, .position = {}, .time = 0.0},
            {1200.0, 0.0}).radius == 0.0);
  CHECK(fixedModel.update(
            {.eventType = InkStrokeEventType::Move, .position = {100.0, 2.0}, .time = 0.0},
            {0.0, 0.0}).radius == 0.0);

  InkEngine accelerating(config);
  accelerating.enableDiagnostics(true);
  InkStrokeFrame acceleratingFrame;
  CHECK(accelerating.begin(input(InkStrokeEventType::Down, 0.0, 0.0, 0.0),
                           acceleratingFrame).ok());
  for (const auto& move : {input(InkStrokeEventType::Move, 1.0, 0.0, 0.01),
                           input(InkStrokeEventType::Move, 2.0, 0.0, 0.02),
                           input(InkStrokeEventType::Move, 4.0, 0.0, 0.03),
                           input(InkStrokeEventType::Move, 8.0, 0.0, 0.04),
                           input(InkStrokeEventType::Move, 20.0, 0.0, 0.05)})
    CHECK(accelerating.update(move, acceleratingFrame).ok());
  const auto& acceleratingSamples = accelerating.diagnosticSamples();
  CHECK(!acceleratingSamples.empty());
  for (const auto& sample : acceleratingSamples) {
    CHECK(std::isfinite(sample.targetRadius));
    CHECK(std::isfinite(sample.radius));
    CHECK(std::isfinite(sample.finalRadius));
    CHECK(std::isfinite(sample.dtSeconds));
    CHECK(std::isfinite(sample.turnFactor));
    CHECK(std::isfinite(sample.effectiveSpeedDisplay));
    CHECK(std::isfinite(sample.responseDistancePage));
    CHECK(sample.turnFactor >= 0.0 && sample.turnFactor <= 1.0);
    CHECK(sample.radius >= config.minWidth * 0.5);
    CHECK(sample.radius <= config.maxWidth * 0.5);
    CHECK(sample.responseAlpha >= 0.0 && sample.responseAlpha <= 1.0);
  }
  accelerating.cancel();

  Renderer renderer;
  const std::vector<InkStrokeInput> trace{
      input(InkStrokeEventType::Move, 2, 0, 0.1), input(InkStrokeEventType::Move, 4, 1, 0.2),
      input(InkStrokeEventType::Move, 5, 3, 0.3), input(InkStrokeEventType::Move, 4, 5, 0.4),
      input(InkStrokeEventType::Move, 2, 6, 0.5)};
  for (const auto& value : trace) {
    CHECK(engine.update(value, frame).ok());
    renderer.apply(frame);
  }
  CHECK(!renderer.contours.empty());

  std::vector<InkStrokeInput> captureTrace;
  captureTrace.reserve(trace.size() + 1);
  captureTrace.push_back(input(InkStrokeEventType::Down, 0, 0, 0));
  captureTrace.insert(captureTrace.end(), trace.begin(), trace.end());
  const auto reusedFrames = captureRealFrames(config, captureTrace, true);
  const auto freshFrames = captureRealFrames(config, captureTrace, false);
  CHECK(reusedFrames.size() == freshFrames.size());
  for (std::size_t index = 0; index < reusedFrames.size(); ++index) {
    CHECK(reusedFrames[index].revision == freshFrames[index].revision);
    CHECK(reusedFrames[index].committedPointCount ==
          freshFrames[index].committedPointCount);
    CHECK(same(reusedFrames[index].contours, freshFrames[index].contours));
  }

  InkStrokePredictionFrame prediction;
  const auto beforePrediction = engine.modeledPoints();
  const std::vector<InkStrokeInput> predicted{
      input(InkStrokeEventType::Move, 1, 7, 0.6), input(InkStrokeEventType::Move, 0, 7, 0.7)};
  CHECK(engine.replacePredictedInputs(predicted, 0.8, prediction).ok());
  CHECK(!prediction.contours.empty());
  CHECK(engine.modeledPoints().size() == beforePrediction.size());
  for (std::size_t i = 0; i < beforePrediction.size(); ++i)
    CHECK(same(engine.modeledPoints()[i].point, beforePrediction[i].point));

  CHECK(engine.update(input(InkStrokeEventType::Move, 2, 6, 0.5), frame).code ==
        InkStrokeStatusCode::DuplicateInput);
  const auto movingRevisionBeforeEnd = frame.revision;
  CHECK(engine.end(input(InkStrokeEventType::Up, 0, 7, 0.9), frame).ok());
  CHECK(frame.isFinal());
  CHECK(frame.revision == movingRevisionBeforeEnd + 1);
  CHECK(frame.modeledPointStart == 0);
  CHECK(frame.committedPointCount == frame.modeledPoints.size());
  CHECK(!frame.modeledPoints.empty());
  CHECK(!frame.contours.empty());
  checkContours(frame.contours);

  InkEngine repeated(config);
  InkStrokeFrame repeatedFrame;
  CHECK(repeated.begin(input(InkStrokeEventType::Down, 0, 0, 0), repeatedFrame).ok());
  for (const auto& value : trace) CHECK(repeated.update(value, repeatedFrame).ok());
  CHECK(repeated.end(input(InkStrokeEventType::Up, 0, 7, 0.9), repeatedFrame).ok());
  CHECK(same(frame.contours, repeatedFrame.contours));

  InkStrokeConfig denseConfig = config;
  denseConfig.minWidth = 0.5;
  denseConfig.maxWidth = 0.5;
  denseConfig.smoothing = 0.4;
  InkEngine dense(denseConfig);
  InkStrokeFrame denseFrame;
  Renderer denseRenderer;
  CHECK(dense.begin(input(InkStrokeEventType::Down, 0.0, 0.0, 0.0), denseFrame).ok());
  constexpr int denseSampleCount = 220;
  for (int index = 1; index <= denseSampleCount; ++index) {
    const double x = index <= 160 ? index : 160.0 - (index - 160) * 0.75;
    CHECK(dense.update(input(InkStrokeEventType::Move, x, 0.0,
                            index / 180.0), denseFrame).ok());
    denseRenderer.apply(denseFrame);
    CHECK(!denseRenderer.contours.empty());
  }
  CHECK(taperSuffixCount(dense.modeledPoints(), 80.0) > 0);
  const double denseEnd = 160.0 - (denseSampleCount - 160) * 0.75;
  CHECK(dense.end(input(InkStrokeEventType::Up, denseEnd, 0.0,
                       (denseSampleCount + 1.0) / 180.0), denseFrame).ok());
  CHECK(!denseFrame.contours.empty());

  InkEngine tap(config);
  InkStrokeFrame tapFrame;
  CHECK(tap.begin(input(InkStrokeEventType::Down, 12.0, 8.0, 1.0), tapFrame).ok());
  CHECK(tapFrame.revision == 0);
  CHECK(tap.end(input(InkStrokeEventType::Up, 12.0, 8.0, 1.4), tapFrame).ok());
  CHECK(tapFrame.isFinal());
  CHECK(tapFrame.revision == 1);
  CHECK(tapFrame.modeledPointStart == 0);
  CHECK(tapFrame.committedPointCount == 1);
  CHECK(tapFrame.modeledPoints.size() == 1);
  CHECK(tapFrame.contours.size() == 1);
  CHECK(tapFrame.contours.front().path.closed);
  CHECK(tapFrame.contours.front().path.segments.size() >= 4);

  InkStrokeConfig headConfig = config;
  headConfig.smoothing = 0.0;
  InkEngine head(headConfig);
  InkStrokeFrame headFrame;
  Renderer headRenderer;
  CHECK(head.begin(input(InkStrokeEventType::Down, 0.0, 0.0, 0.0),
                   headFrame)
            .ok());
  detail::SignatureStrokeStyle headStyle(1.0, 2.0);
  for (int index = 1; index <= 240; ++index) {
    CHECK(head.update(input(InkStrokeEventType::Move, index * 0.5, 0.0,
                            index / 60.0),
                      headFrame)
              .ok());
    headRenderer.apply(headFrame);
    CHECK(!head.modeledPoints().empty());
    CHECK(head.modeledPoints().front().radius ==
          headStyle.minimumRadius());
    checkContours(headFrame.contours);
  }

  InkEngine shortMoved(headConfig);
  InkStrokeFrame shortFrame;
  CHECK(shortMoved.begin(input(InkStrokeEventType::Down, 4.0, 3.0, 0.0),
                         shortFrame)
            .ok());
  CHECK(shortMoved.update(input(InkStrokeEventType::Move, 5.0, 3.0, 0.1),
                          shortFrame)
            .ok());
  CHECK(shortMoved.end(input(InkStrokeEventType::Up, 5.0, 3.0, 0.2),
                       shortFrame)
            .ok());
  CHECK(shortFrame.isFinal());
  CHECK(shortFrame.modeledPoints.front().radius ==
        headStyle.minimumRadius());
  CHECK(!shortFrame.contours.empty());
  CHECK(shortFrame.contours.front().path.closed);

  engine.cancel();
  CHECK(!engine.inProgress());
  CHECK(engine.modeledPoints().empty());

  InkEngine observable(config);
  InkStrokeFrame observableFrame;
  CHECK(observable.begin(input(InkStrokeEventType::Down, 0.0, 0.0, 0.0),
                         observableFrame).ok());
  CHECK(observable.update(input(InkStrokeEventType::Move, 10.0, 0.0, 0.1),
                          observableFrame).ok());
  CHECK(observable.diagnosticSamples().empty());
  observable.cancel();
  observable.enableDiagnostics(true);
  CHECK(observable.begin(input(InkStrokeEventType::Down, 0.0, 0.0, 0.0),
                         observableFrame).ok());
  CHECK(observable.update(input(InkStrokeEventType::Move, 10.0, 0.0, 0.1),
                          observableFrame).ok());
  CHECK(!observable.diagnosticSamples().empty());
  CHECK(observable.diagnosticSamples().front().real);
  InkStrokePredictionFrame observablePrediction;
  CHECK(observable.replacePredictedInputs(
      std::span<const InkStrokeInput>(
          std::array{input(InkStrokeEventType::Move, 20.0, 0.0, 0.2)}),
      0.3, observablePrediction).ok());
  CHECK(std::any_of(observable.diagnosticSamples().begin(),
                    observable.diagnosticSamples().end(),
                    [](const auto& sample) { return sample.predicted; }));
  observable.cancel();
  {
    InkEngine reconfigured(config);
    InkStrokeFrame strokeFrame;
    CHECK(reconfigured.begin(input(InkStrokeEventType::Down, 0, 0, 0), strokeFrame).ok());
    CHECK(reconfigured.update(input(InkStrokeEventType::Move, 20, 0, 0.01), strokeFrame).ok());
    CHECK(reconfigured.end(input(InkStrokeEventType::Up, 40, 0, 0.02), strokeFrame).ok());
    // workStats() lives in the engine workspace, so its address identifies it.
    const InkStrokeWorkStats* workspace = &reconfigured.workStats();
    // An identical pen keeps the existing workspace.
    CHECK(reconfigured.setConfig(config).ok());
    CHECK(&reconfigured.workStats() == workspace);
    CHECK(reconfigured.begin(input(InkStrokeEventType::Down, 0, 0, 1), strokeFrame).ok());
    CHECK(reconfigured.end(input(InkStrokeEventType::Up, 30, 0, 1.02), strokeFrame).ok());
    CHECK(!strokeFrame.contours.empty());
    // Any changed field installs the new configuration with a fresh workspace.
    InkStrokeConfig wider = config;
    wider.maxWidth = config.maxWidth + 2.0;
    CHECK(reconfigured.setConfig(wider).ok());
    CHECK(reconfigured.config().maxWidth == wider.maxWidth);
    CHECK(&reconfigured.workStats() != workspace);
    CHECK(reconfigured.begin(input(InkStrokeEventType::Down, 0, 0, 2), strokeFrame).ok());
    CHECK(reconfigured.end(input(InkStrokeEventType::Up, 30, 0, 2.02), strokeFrame).ok());
    CHECK(!strokeFrame.contours.empty());
  }

  checkStationaryStartSeams();
  checkFrameCopiesAndContourReuse();
  checkFinishTaperRestart();
  checkFinishTurnFlickShave();
  checkThinStrokeTaperNotTruncated();
  checkPredictionCurveDamping();
  checkPredictionStrokeStartInvariance();

  return 0;
}
