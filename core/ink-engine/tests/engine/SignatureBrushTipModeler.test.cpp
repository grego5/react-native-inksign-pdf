#include "modeling/SignatureBrushTipModeler.hpp"
#include "modeling/SignatureStrokeStyle.hpp"
#include "ink-engine/tests/support/TestSupport.hpp"

#include <algorithm>
#include <cmath>
#include <span>
#include <vector>

using namespace margelo::nitro::inksignpdf;

namespace {
detail::CenterlineState state(double x, double speed, double time,
                             std::size_t source) {
  return {.position = {x, 0}, .velocity = {speed, 0}, .time = time,
          .rawSourceIndex = source, .modeledSourceIndex = source};
}

std::vector<detail::CurrentInkModeledInput> modeledInputs(
    const std::vector<detail::CenterlineState>& states) {
  std::vector<detail::CurrentInkModeledInput> modeled;
  modeled.reserve(states.size());
  for (const auto& value : states)
    modeled.push_back({.state = value});
  return modeled;
}

void samePoints(const std::vector<ModeledPoint>& actual,
                const std::vector<ModeledPoint>& expected) {
  CHECK(actual.size() == expected.size());
  for (std::size_t i = 0; i < actual.size(); ++i) {
    CHECK(actual[i].point.x == expected[i].point.x);
    CHECK(actual[i].point.y == expected[i].point.y);
    CHECK(actual[i].time == expected[i].time);
    CHECK(actual[i].runningLength == expected[i].runningLength);
    CHECK(actual[i].velocity == expected[i].velocity);
    CHECK(actual[i].radius == expected[i].radius);
  }
}
}  // namespace

void checkSignatureBrushOwnership() {
  const InkStrokeConfig config{.minWidth = 2.0, .maxWidth = 4.0, .smoothing = 0.0};
  detail::SignatureBrushTipModeler brush(config);
  std::vector<InkStrokeDiagnosticSample> diagnostics;
  InkStrokeWorkStats stats;
  std::vector<detail::CenterlineState> real{
      state(0, 0, 0, 10), state(3, 300, 0.008, 11),
      state(9, 1200, 0.016, 12), state(18, 900, 0.024, 13)};
  auto modeled = modeledInputs(real);

  auto tips = brush.update({modeled, 0, 2, 900}, stats, &diagnostics);
  CHECK(tips.modeledPointStart == 0);
  CHECK(tips.modeledPoints.data() == brush.modeledPoints().data());
  CHECK(tips.modeledPoints.size() == brush.modeledPoints().size());
  CHECK(!diagnostics.empty());
  CHECK(diagnostics.front().radius == config.minWidth * 0.5);
  CHECK(diagnostics.front().responseAlpha == 0.0);
  // The stable prefix is fixed at once at its ordinary width; only the
  // centerline's unstable suffix stays volatile and carries the live spear,
  // which never reaches the last fixed tip.
  CHECK(tips.newFixedUpstreamStates.size() == 2);
  // Tapered segments carry interpolated states, so the volatile span holds at
  // least one state per volatile point and ends at the last point.
  CHECK(tips.volatileUpstreamStates.size() >= real.size() - 2);
  CHECK(tips.volatileUpstreamStates.back().position.x ==
        static_cast<float>(brush.modeledPoints().back().point.x));
  CHECK(tips.styledStart == 0);
  CHECK(tips.styledStates.size() == real.size());
  CHECK(!tips.restartUpstream);
  for (std::size_t i = 0; i < tips.newFixedUpstreamStates.size(); ++i) {
    CHECK(tips.newFixedUpstreamStates[i].width ==
          static_cast<float>(2.0 * brush.modeledPoints()[i].radius));
    CHECK(tips.newFixedUpstreamStates[i].position.x ==
          static_cast<float>(brush.modeledPoints()[i].point.x));
  }
  for (std::size_t i = 0; i < tips.styledStates.size(); ++i)
    CHECK(tips.styledStates[i].radius <= brush.modeledPoints()[i].radius);
  for (const auto& tip : tips.volatileUpstreamStates)
    CHECK(tip.width <= static_cast<float>(2.0 * brush.style().maximumRadius()));
  CHECK(tips.volatileUpstreamStates.back().width <
        static_cast<float>(2.0 * brush.modeledPoints().back().radius));
  CHECK(tips.volatileUpstreamStates.back().width >=
        static_cast<float>(2.0 * brush.style().minimumTerminalRadius()) - 1e-5f);
  {
    // A slow live update stays untapered.
    detail::SignatureBrushTipModeler slowBrush(config);
    InkStrokeWorkStats slowStats;
    const auto slowLive = slowBrush.update({modeled, 0, 2, 200}, slowStats);
    CHECK(slowLive.volatileUpstreamStates.size() == real.size() - 2);
    for (std::size_t i = 0; i < slowLive.volatileUpstreamStates.size(); ++i)
      CHECK(slowLive.volatileUpstreamStates[i].width ==
            static_cast<float>(2.0 * slowBrush.modeledPoints()[2 + i].radius));
  }

  const auto before = brush.modeledPoints();
  const auto beforeDiagnostics = diagnostics;
  const auto beforeWork = stats;
  auto predictedState = state(45, 2500, 0.032, 14);
  predictedState.predicted = true;
  tips = brush.predict(std::span(&predictedState, 1), &diagnostics);
  CHECK(tips.modeledPoints.data() != brush.modeledPoints().data());
  CHECK(tips.newFixedUpstreamStates.empty());
  CHECK(tips.volatileUpstreamStates.size() >= real.size() - 2 + 1);
  CHECK(tips.styledStates.size() == tips.modeledPoints.size());
  // A fast prediction spears the volatile real tail plus the predicted
  // extension down toward the terminal floor; no tip exceeds its ordinary
  // width.
  CHECK(tips.volatileUpstreamStates.back().width <
        static_cast<float>(2.0 * tips.modeledPoints.back().radius));
  CHECK(tips.volatileUpstreamStates.back().width >=
        static_cast<float>(2.0 * brush.style().minimumTerminalRadius()) - 1e-5f);
  for (std::size_t i = 0; i < tips.styledStates.size(); ++i)
    CHECK(tips.styledStates[i].radius <= tips.modeledPoints[i].radius);
  // Slow prediction (<= 250 dp/s) stays untapered.
  auto slowPredicted = state(45, 200, 0.032, 14);
  slowPredicted.predicted = true;
  const auto slowTips = brush.predict(std::span(&slowPredicted, 1));
  CHECK(slowTips.volatileUpstreamStates.back().width ==
        static_cast<float>(2.0 * slowTips.modeledPoints.back().radius));
  samePoints(brush.modeledPoints(), before);
  CHECK(stats.widthPointsProcessed == beforeWork.widthPointsProcessed);
  CHECK(stats.styleStatesProcessed == beforeWork.styleStatesProcessed);
  CHECK(stats.tipStatesMaterialized == beforeWork.tipStatesMaterialized);
  CHECK(stats.immutableStatesReused == beforeWork.immutableStatesReused);
  for (std::size_t i = 0; i < beforeDiagnostics.size(); ++i) {
    CHECK(diagnostics[i].radius == beforeDiagnostics[i].radius);
    CHECK(diagnostics[i].dtSeconds == beforeDiagnostics[i].dtSeconds);
    CHECK(diagnostics[i].turnFactor == beforeDiagnostics[i].turnFactor);
    CHECK(diagnostics[i].effectiveSpeedDisplay ==
          beforeDiagnostics[i].effectiveSpeedDisplay);
    CHECK(diagnostics[i].responseDistancePage ==
          beforeDiagnostics[i].responseDistancePage);
  }

  // Replacing from a stable seam restores exactly the same distance state as
  // reconstructing the complete modeled sequence.
  real[2].velocity.x = 700;
  modeled = modeledInputs(real);
  tips = brush.update({modeled, 2, 2, 900}, stats, &diagnostics);
  CHECK(tips.modeledPointStart == 2);
  real.push_back(state(20, 1000, 0.025, 13));
  real.push_back(state(30, 500, 0.033, 14));
  modeled = modeledInputs(real);
  tips = brush.update({modeled, 2, 4, 500}, stats, &diagnostics);
  detail::SignatureBrushTipModeler reconstructedBrush(config);
  InkStrokeWorkStats reconstructedStats;
  reconstructedBrush.update({modeled, 0, modeled.size(), 500},
                            reconstructedStats);
  samePoints(brush.modeledPoints(), reconstructedBrush.modeledPoints());

  real.push_back(state(140, 500, 0.12, 16));
  modeled = modeledInputs(real);
  tips = brush.finish({modeled, 4, modeled.size(), 500}, stats, &diagnostics);
  CHECK(tips.volatileUpstreamStates.back().width > 0.0f);
  CHECK(tips.volatileUpstreamStates.back().position.x ==
        static_cast<float>(brush.modeledPoints().back().point.x));

  brush.reset();
  stats = {};
  real = {state(0, 0, 0, 0), state(1, 50, 0.02, 1)};
  modeled = modeledInputs(real);
  tips = brush.finish({modeled, 0, modeled.size(), 50}, stats, &diagnostics);
  CHECK(diagnostics.back().radius >= config.minWidth * 0.5);
  CHECK(diagnostics.back().radius <= config.maxWidth * 0.5);
  CHECK(tips.volatileUpstreamStates.size() == 2);

  // Lift-off speed continuously controls both terminal attenuation and tail
  // length. The ordinary radius profile is attenuated in place, so differing
  // body and lift-off radii do not create a thin shelf.
  const detail::SignatureStrokeStyle style(1.0, 2.0);
  const auto slow = style.taperForSpeed(0.0);
  const auto medium = style.taperForSpeed(480.0);
  const auto fast = style.taperForSpeed(1920.0);
  const double terminalFloor = style.minimumTerminalRadius();
  CHECK(terminalFloor > 0.0);
  CHECK(terminalFloor < style.minimumRadius());
  CHECK(!slow.active());
  CHECK(medium.active());
  CHECK(fast.active());
  CHECK(slow.strength < medium.strength);
  CHECK(medium.strength < fast.strength);
  CHECK(slow.distance < medium.distance);
  CHECK(medium.distance < fast.distance);
  CHECK(style.maximumTaperDistance() == 7.0 * style.brushSizePage());
  CHECK(style.turnLookbackDistance() == 300.0);
  // Slow stops sit in the deadzone (exact zero); saturated flicks reach one.
  CHECK(style.terminalResponseAmount(250.0) == 0.0);
  CHECK(style.terminalResponseAmount(20.0) == 0.0);
  CHECK(style.terminalResponseAmount(2400.0) == 1.0);
  CHECK(style.terminalResponseAmount(3000.0) == 1.0);
  CHECK(style.terminalResponseAmount(800.0) > 0.0);
  CHECK(style.terminalResponseAmount(800.0) < 1.0);

  const double slowEnd = detail::SignatureStrokeStyle::terminalRadiusAt(
      1.0, 0.0, fast.distance, slow.strength, terminalFloor);
  const double fastEnd = detail::SignatureStrokeStyle::terminalRadiusAt(
      1.0, 0.0, fast.distance, fast.strength, terminalFloor);
  const double bodyMid = detail::SignatureStrokeStyle::terminalRadiusAt(
      2.0, fast.distance * 0.5, fast.distance,
      fast.strength, terminalFloor);
  const double liftMid = detail::SignatureStrokeStyle::terminalRadiusAt(
      1.0, fast.distance * 0.5, fast.distance,
      fast.strength, terminalFloor);
  const double joined = detail::SignatureStrokeStyle::terminalRadiusAt(
      2.0, fast.distance, fast.distance, fast.strength,
      terminalFloor);
  const double extremeEnd = detail::SignatureStrokeStyle::terminalRadiusAt(
      1.0, 0.0, 80.0, 1.0, terminalFloor);
  const double extremeNearEndpoint =
      detail::SignatureStrokeStyle::terminalRadiusAt(
          2.0, 20.0, 80.0, 1.0, terminalFloor);
  const double extremeNearBody = detail::SignatureStrokeStyle::terminalRadiusAt(
      2.0, 60.0, 80.0, 1.0, terminalFloor);
  const auto profile = [terminalFloor](double ordinary, double u) {
    const double spear = 1.0 - (1.0 - u) * (1.0 - u) * (1.0 - u);
    return terminalFloor + (ordinary - terminalFloor) * spear;
  };
  CHECK(slowEnd == 1.0);
  CHECK(fastEnd < slowEnd);
  CHECK(extremeEnd == terminalFloor);
  CHECK(std::abs(extremeNearEndpoint - profile(2.0, 0.25)) < 1e-12);
  CHECK(std::abs(extremeNearBody - profile(2.0, 0.75)) < 1e-12);
  CHECK(bodyMid > liftMid);
  CHECK(bodyMid < 2.0);
  CHECK(joined == 2.0);

  // The profile never decreases toward the body. It joins the body with zero
  // slope (u = 1) and ends in a crisp point: a non-zero slope at u = 0.
  for (const double amount : {0.3, 0.99, 1.0}) {
    double previous = 0.0;
    for (int step = 0; step <= 400; ++step) {
      const double remaining = 80.0 * step / 400.0;
      const double radius = detail::SignatureStrokeStyle::terminalRadiusAt(
          2.0, remaining, 80.0, amount, terminalFloor);
      CHECK(radius >= previous);
      CHECK(radius >= terminalFloor);
      previous = radius;
    }
    constexpr double h = 1e-4;
    const auto at = [&](double remaining) {
      return detail::SignatureStrokeStyle::terminalRadiusAt(
          2.0, remaining, 80.0, amount, terminalFloor);
    };
    CHECK(std::abs(at(80.0) - at(80.0 - h)) / h < 1e-3);
    const double tipSlope = (at(h) - at(0.0)) / h;
    CHECK(std::abs(tipSlope - 3.0 * amount * (2.0 - terminalFloor) / 80.0) <
          1e-4);
  }

  brush.reset();
  const detail::NormalizedInput dot{.eventType = InkStrokeEventType::Down,
                                    .position = {2, 3}, .time = 0.1};
  tips = brush.finishDot(dot, 1.5);
  CHECK(brush.modeledPoints().size() == 1);
  CHECK(brush.modeledPoints().front().radius == 1.5);
  CHECK(tips.volatileUpstreamStates.size() == 1);
  CHECK(tips.volatileUpstreamStates.front().width == 3.0f);

  // Finish applies the taper once. A stroke that slows (contracting to a
  // width trough) and then flicks away (widening) tapers from that trough.
  // Live updates fixed most of it already, so finish restarts extrusion.
  constexpr std::size_t kCruise = 30;
  constexpr std::size_t kSlow = 12;
  constexpr std::size_t kFlick = 12;
  constexpr double kStep = 1.0;
  std::vector<detail::CenterlineState> stroke;
  for (std::size_t i = 0; i < kCruise + kSlow + kFlick; ++i) {
    const double speed = i < kCruise ? 1500.0 : i < kCruise + kSlow ? 300.0 : 3000.0;
    stroke.push_back(state(kStep * static_cast<double>(i), speed,
                           0.002 * static_cast<double>(i), i));
  }
  const auto strokeInputs = modeledInputs(stroke);
  const std::size_t liveStable = strokeInputs.size() - 2;
  auto finishWith = [&](double liftSpeed, detail::SignatureBrushTipUpdate& result) {
    brush.reset();
    InkStrokeWorkStats work;
    brush.update({strokeInputs, 0, liveStable, liftSpeed}, work);
    result = brush.finish(
        {strokeInputs, liveStable, strokeInputs.size(), liftSpeed}, work);
  };
  // Styled tip width for a modeled point emitted by the last call.
  auto tipWidth = [](const detail::SignatureBrushTipUpdate& result,
                     std::size_t index) {
    if (index < result.styledStart ||
        index - result.styledStart >= result.styledStates.size()) {
      CHECK(false);
      return 0.0f;
    }
    return static_cast<float>(
        2.0 * result.styledStates[index - result.styledStart].radius);
  };

  detail::SignatureBrushTipUpdate finished;
  finishWith(20.0, finished);
  CHECK(!finished.restartUpstream);
  CHECK(finished.terminalStyling.taperDistance == 0.0);
  CHECK(finished.volatileUpstreamStates.back().width ==
        static_cast<float>(2.0 * brush.modeledPoints().back().radius));

  finishWith(3000.0, finished);
  const auto& points = brush.modeledPoints();
  std::size_t trough = points.size() - 1;
  while (trough > 0 && points[trough - 1].radius < points[trough].radius)
    --trough;
  CHECK(trough > kCruise);
  CHECK(trough < kCruise + kSlow + 2);
  const double total = points.back().runningLength;
  CHECK(finished.terminalStyling.taperDistance > 0.0);
  CHECK(std::abs(finished.terminalStyling.taperDistance -
                 (total - points[trough].runningLength)) < 1e-9);
  CHECK(finished.restartUpstream);
  CHECK(finished.newFixedUpstreamStates.empty());
  CHECK(finished.styledStart == 0);
  CHECK(finished.styledStates.size() == points.size());
  // The taper span is subdivided: more upstream states than points.
  CHECK(finished.volatileUpstreamStates.size() > points.size());
  // Untouched before the trough, pinched to the floor at the lift.
  for (std::size_t i = 0; i <= trough; ++i)
    CHECK(tipWidth(finished, i) == static_cast<float>(2.0 * points[i].radius));
  CHECK(std::abs(tipWidth(finished, points.size() - 1) -
                 2.0 * brush.style().minimumTerminalRadius()) < 1e-5);
  CHECK(std::abs(finished.terminalStyling.terminalRadius -
                 brush.style().minimumTerminalRadius()) < 1e-5);
  const float fastEndWidth = tipWidth(finished, points.size() - 1);
  // A straight flick has no turning momentum: the taper stays symmetric.
  CHECK(finished.terminalStyling.lateralBias == 0.0);
  for (std::size_t i = 0; i < points.size(); ++i) {
    const auto& tip = finished.styledStates[i];
    CHECK(std::abs(tip.center.x - points[i].point.x) <= 1e-6);
    CHECK(std::abs(tip.center.y - points[i].point.y) <= 1e-6);
  }
  // Interpolated states stay on the centerline, advance monotonically, and
  // stay between the terminal floor and the maximum width.
  {
    float previousX = -1.0f;
    for (const auto& tip : finished.volatileUpstreamStates) {
      CHECK(tip.position.y == 0.0f);
      CHECK(tip.position.x >= previousX);
      CHECK(tip.width >= static_cast<float>(
                             2.0 * brush.style().minimumTerminalRadius()) -
                             1e-5f);
      CHECK(tip.width <=
            static_cast<float>(2.0 * brush.style().maximumRadius()) + 1e-5f);
      previousX = tip.position.x;
    }
  }

  // A moderate lift tapers partly: thinner than the body, wider than a flick.
  finishWith(900.0, finished);
  const float moderateEndWidth = tipWidth(finished, points.size() - 1);
  CHECK(finished.terminalStyling.taperDistance > 0.0);
  CHECK(moderateEndWidth < static_cast<float>(2.0 * points.back().radius));
  CHECK(moderateEndWidth > fastEndWidth);
}

namespace {
// A straight cruise along +x that bends into a curved flick. `turnSign`
// +1 rotates the heading toward +y, a positive cross(t_prev, t_next).
std::vector<detail::CurrentInkModeledInput> curvedFlick(double turnSign) {
  constexpr std::size_t kCruise = 30;
  constexpr std::size_t kCurve = 40;
  constexpr double kStep = 3.0;
  constexpr double kTurnPerStep = 0.06;
  std::vector<detail::CurrentInkModeledInput> inputs;
  Vec2 position{};
  double heading = 0.0;
  for (std::size_t i = 0; i < kCruise + kCurve; ++i) {
    const double speed = i < kCruise ? 1500.0 : 3000.0;
    if (i >= kCruise) heading += turnSign * kTurnPerStep;
    if (i > 0) {
      position.x += kStep * std::cos(heading);
      position.y += kStep * std::sin(heading);
    }
    inputs.push_back(
        {.state = {.position = position,
                   .velocity = {speed * std::cos(heading),
                                speed * std::sin(heading)},
                   .time = 0.002 * static_cast<double>(i),
                   .rawSourceIndex = i,
                   .modeledSourceIndex = i}});
  }
  return inputs;
}

struct FinishedFlick {
  detail::TerminalStyling terminalStyling;
  std::vector<ModeledPoint> points;
  std::vector<Vec2> centers;
  std::vector<double> radii;
};

FinishedFlick finishFlick(detail::SignatureBrushTipModeler& brush,
                          const std::vector<detail::CurrentInkModeledInput>& inputs,
                          double liftSpeed) {
  brush.reset();
  InkStrokeWorkStats work;
  FinishedFlick result;
  const std::size_t liveStable = inputs.size() - 2;
  const auto live = brush.update({inputs, 0, liveStable, liftSpeed}, work);
  // Fixed live tips are accepted upstream at their ordinary, unshifted
  // shape; a finish without restart only emits the suffix after them.
  for (std::size_t i = 0; i < live.newFixedUpstreamStates.size(); ++i) {
    const auto& tip = live.newFixedUpstreamStates[i];
    const auto& point = brush.modeledPoints()[i];
    CHECK(tip.position.x == static_cast<float>(point.point.x));
    CHECK(tip.position.y == static_cast<float>(point.point.y));
    CHECK(tip.width == static_cast<float>(2.0 * point.radius));
    result.centers.push_back({tip.position.x, tip.position.y});
    result.radii.push_back(0.5 * tip.width);
  }
  // Volatile live tips carry the spear: any shift stays within the inset.
  CHECK(live.styledStart == 0);
  for (std::size_t i = liveStable; i < live.styledStates.size(); ++i) {
    const auto& tip = live.styledStates[i];
    const auto& point = brush.modeledPoints()[i];
    const double inset = point.radius - tip.radius;
    CHECK(inset >= -1e-12);
    CHECK(detail::distance(tip.center, point.point) <= inset + 1e-9);
  }
  auto predicted = inputs.back().state;
  predicted.position.x += predicted.velocity.x * 0.002;
  predicted.position.y += predicted.velocity.y * 0.002;
  predicted.time += 0.002;
  predicted.predicted = true;
  const auto preview = brush.predict(std::span(&predicted, 1));
  CHECK(preview.newFixedUpstreamStates.empty());
  CHECK(preview.styledStates.size() == preview.modeledPoints.size());
  for (std::size_t i = 0; i < preview.styledStates.size(); ++i) {
    const auto& tip = preview.styledStates[i];
    const auto& point = preview.modeledPoints[i];
    const double inset = point.radius - tip.radius;
    CHECK(inset >= -1e-12);
    CHECK(detail::distance(tip.center, point.point) <= inset + 1e-9);
  }
  const auto finished = brush.finish(
      {inputs, liveStable, inputs.size(), liftSpeed}, work);
  result.terminalStyling = finished.terminalStyling;
  result.points = brush.modeledPoints();
  // The finished styled tips cover the suffix after the accepted prefix.
  const std::size_t start = finished.styledStart;
  CHECK(start <= result.centers.size());
  CHECK(start + finished.styledStates.size() == result.points.size());
  result.centers.resize(start);
  result.radii.resize(start);
  for (const auto& tip : finished.styledStates) {
    result.centers.push_back(tip.center);
    result.radii.push_back(tip.radius);
  }
  // Every upstream state (including interpolated ones) stays inside the
  // ordinary body: within the maximum radius of the nearest centerline.
  for (const auto& tip : finished.volatileUpstreamStates)
    CHECK(0.5 * tip.width <= brush.style().maximumRadius() + 1e-6);
  return result;
}
}  // namespace

void checkTerminalAsymmetry() {
  const InkStrokeConfig config{.minWidth = 2.0, .maxWidth = 4.0, .smoothing = 0.0};
  detail::SignatureBrushTipModeler brush(config);
  const auto positive = finishFlick(brush, curvedFlick(1.0), 3000.0);
  const auto negative = finishFlick(brush, curvedFlick(-1.0), 3000.0);
  CHECK(positive.terminalStyling.taperDistance > 0.0);
  CHECK(positive.terminalStyling.lateralBias > 0.5);
  CHECK(!positive.terminalStyling.coversContact);
  CHECK(negative.terminalStyling.lateralBias ==
        -positive.terminalStyling.lateralBias);
  // Modeled points stay on the unshifted centerline.
  CHECK(positive.points.back().point.y > 0.0);

  const auto& points = positive.points;
  const std::size_t last = points.size() - 1;
  const double bias = positive.terminalStyling.lateralBias;
  std::size_t shifted = 0;
  for (std::size_t i = 1; i < points.size(); ++i) {
    const std::size_t next = std::min(i + 1, last);
    const Vec2 tangent{points[next].point.x - points[i - 1].point.x,
                       points[next].point.y - points[i - 1].point.y};
    const double length = std::hypot(tangent.x, tangent.y);
    const Vec2 normal{-tangent.y / length, tangent.x / length};
    const double inset = points[i].radius - positive.radii[i];
    const Vec2 offset{positive.centers[i].x - points[i].point.x,
                      positive.centers[i].y - points[i].point.y};
    const double magnitude = std::hypot(offset.x, offset.y);
    // Bounded by the inset, so the tip stays inside the body circle.
    CHECK(magnitude <= std::max(inset, 0.0) + 1e-4);
    if (inset > 1e-3) {
      ++shifted;
      // Toward +(-t.y, t.x): the inner side of a positive-cross turn.
      CHECK(offset.x * normal.x + offset.y * normal.y > 0.9 * magnitude);
      CHECK(std::abs(magnitude - bias * inset) < 1e-4 + 0.01 * inset);
    } else {
      // Near the taper entry the shift fades with the inset.
      CHECK(std::abs(magnitude - bias * std::max(inset, 0.0)) < 1e-4);
    }
    // Mirrored turn: the exact mirrored shift.
    CHECK(std::abs(negative.centers[i].x - positive.centers[i].x) <= 1e-5);
    CHECK(std::abs(negative.centers[i].y + positive.centers[i].y) <= 1e-5);
  }
  CHECK(shifted > 5);
  // The lift tip is pushed well inside: most of the inset is used.
  const Vec2 endOffset{positive.centers[last].x - points[last].point.x,
                       positive.centers[last].y - points[last].point.y};
  CHECK(std::hypot(endOffset.x, endOffset.y) >
        0.4 * (points[last].radius - brush.style().minimumTerminalRadius()));

  // A slow stop keeps a symmetric round cap even after a curve.
  const auto slow = finishFlick(brush, curvedFlick(1.0), 20.0);
  CHECK(slow.terminalStyling.lateralBias == 0.0);
  CHECK(slow.terminalStyling.coversContact);
  for (std::size_t i = 0; i < slow.points.size(); ++i) {
    CHECK(std::abs(slow.centers[i].x - slow.points[i].point.x) <= 1e-5);
    CHECK(std::abs(slow.centers[i].y - slow.points[i].point.y) <= 1e-5);
  }
}

namespace {
std::vector<ModeledPoint> spearPath(const std::vector<Vec2>& positions,
                                    double radius) {
  std::vector<ModeledPoint> points;
  for (const auto& position : positions) {
    ModeledPoint point;
    point.point = position;
    point.radius = radius;
    if (!points.empty()) {
      const auto& previous = points.back();
      point.tangent = {position.x - previous.point.x,
                       position.y - previous.point.y};
      point.distance = std::hypot(point.tangent.x, point.tangent.y);
      point.runningLength = previous.runningLength + point.distance;
    }
    points.push_back(point);
  }
  return points;
}
}  // namespace

void checkSpearMaterializer() {
  detail::SpearMaterializer spear;
  std::vector<detail::StyledTipState> styled;
  std::vector<ink::strokes_internal::BrushTipState> upstream;
  const std::size_t subdivisionBound =
      static_cast<std::size_t>(detail::SpearMaterializer::kSubdivisionsPerTaper) + 2;

  // Just above the speed deadzone the taper is vanishingly short. Only the
  // part of the long last segment inside it is sampled, so the work stays at
  // taper resolution and the piece count cannot overflow.
  const auto sparse = spearPath({{0, 0}, {1000, 0}, {2000, 0}}, 2.0);
  for (const double distance : {1e-3, 1e-9, 1e-300}) {
    spear.materialize({.body = sparse},
                      {.distance = distance, .strength = 1e-9}, 0.5, 0.0,
                      0.1, styled, upstream, nullptr);
    CHECK(styled.size() == sparse.size());
    CHECK(upstream.size() >= sparse.size());
    CHECK(upstream.size() <= sparse.size() + subdivisionBound);
    CHECK(upstream.back().position.x == 2000.0f);
  }

  // A fixed prefix is read-only context: a sparse curved tail styled after it
  // matches the same tail styled within the whole stroke, including the
  // sub-states of the segment that crosses the seam and the shift direction.
  std::vector<Vec2> arc;
  for (int step = 0; step <= 8; ++step) {
    const double angle = 0.2618 * step;
    arc.push_back({50.0 * std::sin(angle), 50.0 * (1.0 - std::cos(angle))});
  }
  const auto curved = spearPath(arc, 2.0);
  const detail::SignatureStrokeStyle::Taper taper{.distance = 30.0,
                                                  .strength = 1.0};
  constexpr double kBias = 0.8;
  spear.materialize({.body = curved}, taper, 0.5, kBias, 0.1, styled,
                    upstream, nullptr);
  const auto whole = upstream;
  const std::span<const ModeledPoint> all(curved);
  const std::size_t seam = curved.size() - 3;
  // The seam segment enters the taper part-way, so it carries sub-states.
  CHECK(curved.back().runningLength - curved[seam - 1].runningLength >
        taper.distance);
  CHECK(curved.back().runningLength - curved[seam].runningLength <
        taper.distance);
  spear.materialize({.prefix = all.first(seam), .body = all.subspan(seam)},
                    taper, 0.5, kBias, 0.1, styled, upstream, nullptr);
  CHECK(styled.size() == curved.size() - seam);
  CHECK(upstream.size() > styled.size());
  CHECK(whole.size() == seam + upstream.size());
  for (std::size_t index = 0; index < upstream.size(); ++index) {
    const auto& expected = whole[seam + index];
    CHECK(upstream[index].position.x == expected.position.x);
    CHECK(upstream[index].position.y == expected.position.y);
    CHECK(upstream[index].width == expected.width);
  }
  // Sub-states and tips share one radius profile, narrowing to the end.
  for (std::size_t index = 1; index < upstream.size(); ++index)
    CHECK(upstream[index].width <= upstream[index - 1].width + 1e-4f);

  // A dense tail confined well inside the tangent span has no reliable
  // direction: the bounded tangent search leaves it unshifted instead of
  // scanning the whole stroke for every tapered tip.
  std::vector<Vec2> confined;
  for (int step = 0; step < 20000; ++step) {
    const double angle = 0.7 * step;
    confined.push_back({0.01 * std::cos(angle), 0.01 * std::sin(angle)});
  }
  const auto dense = spearPath(confined, 2.0);
  spear.materialize({.body = dense},
                    {.distance = dense.back().runningLength + 1.0,
                     .strength = 1.0},
                    0.5, kBias, 1.0, styled, upstream, nullptr);
  CHECK(styled.size() == dense.size());
  for (std::size_t index = 0; index < dense.size(); ++index) {
    CHECK(styled[index].center.x == dense[index].point.x);
    CHECK(styled[index].center.y == dense[index].point.y);
  }

  // A tapered tip with a reliable tangent, then a long tapered segment into
  // tips confined below the tangent span (which stay unshifted): the shift
  // fades across the segment's sub-states instead of dropping at its end.
  std::vector<Vec2> boundary{{-10.0, 0.0}};
  for (int step = 0; step < 32; ++step) boundary.push_back({1e-4 * step, 0.0});
  for (int step = 0; step < 38; ++step)
    boundary.push_back({0.5 + 1e-4 * step, 0.0});
  const auto edge = spearPath(boundary, 2.0);
  spear.materialize({.body = edge}, {.distance = 1.0, .strength = 1.0}, 0.5,
                    kBias, 1.0, styled, upstream, nullptr);
  CHECK(styled[32].center.y > 0.1);   // reliable, shifted
  CHECK(styled[33].center.y == 0.0);  // confined, unshifted
  float largestShift = 0.0f;
  float largestStep = 0.0f;
  for (std::size_t index = 0; index < upstream.size(); ++index) {
    largestShift = std::max(largestShift, upstream[index].position.y);
    if (index > 0) {
      largestStep = std::max(
          largestStep, std::abs(upstream[index].position.y -
                                upstream[index - 1].position.y));
    }
  }
  CHECK(largestShift > 0.1f);
  // Each step is one sampling interval of the fade; renormalized normals
  // instead held the full shift and dropped all of it at the confined tip.
  CHECK(largestStep < 0.4f * largestShift);
}
