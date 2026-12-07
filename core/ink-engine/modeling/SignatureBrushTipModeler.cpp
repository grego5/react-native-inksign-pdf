#include "modeling/SignatureBrushTipModeler.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace margelo::nitro::inksignpdf::detail {
namespace {
using UpstreamBrushTipState = ink::strokes_internal::BrushTipState;

double crossMagnitude(Vec2 first, Vec2 second) {
  return std::abs(first.x * second.y - first.y * second.x);
}

ModeledPoint makeModeledPoint(
    const detail::VelocityWidthPoint& modified,
    const detail::CenterlineState& state, const ModeledPoint* previous,
    double minimum, double maximum, double timeOffset = 0.0) {
  ModeledPoint point;
  point.point = state.position;
  point.time = state.time + timeOffset;
  point.velocity = detail::length(state.velocity);
  point.acceleration = state.acceleration;
  point.pressure = maximum > minimum
      ? std::clamp((modified.radius - minimum) / (maximum - minimum), 0.0,
                   1.0)
      : 1.0;
  point.tilt = modified.input.stylus.tilt.value_or(-1.0);
  point.orientation = modified.input.stylus.orientation.value_or(-1.0);
  point.radius = modified.radius;
  if (previous != nullptr) {
    point.tangent = {point.point.x - previous->point.x,
                     point.point.y - previous->point.y};
    point.distance = std::hypot(point.tangent.x, point.tangent.y);
    point.runningLength = previous->runningLength + point.distance;
  } else {
    point.tangent = state.velocity;
  }
  return point;
}

template <typename T>
void ensureScratchCapacity(std::vector<T>& scratch, std::size_t required,
                           InkStrokeWorkStats* stats) {
  if (scratch.capacity() >= required) return;
  scratch.reserve(required);
  if (stats != nullptr) ++stats->scratchBufferGrowth;
}

constexpr double kMinimumFinalExpansionFraction = 0.02;

// The taper starts where the final widening run begins: the last width
// trough within the maximum backtrack. Without one, only the speed-scaled
// distance applies. The result never exceeds the stroke length.
double troughAnchoredTaperDistance(
    const std::vector<ModeledPoint>& points,
    const detail::SignatureStrokeStyle& style,
    const detail::SignatureStrokeStyle::Taper& taper,
    InkStrokeWorkStats& stats) {
  if (points.empty() || !taper.active()) return 0.0;
  ++stats.boundarySearches;
  const double total = points.back().runningLength;
  const double maximumBacktrack = style.maximumTaperDistance();
  double troughDistance = maximumBacktrack;
  std::size_t index = points.size() - 1;
  while (index > 0 && points[index - 1].radius < points[index].radius &&
         total - points[index - 1].runningLength <= maximumBacktrack) {
    --index;
  }
  // The walk stops at a trough, at the stroke start, or at the window edge
  // while still widening; only the last has no trough in the window. A run
  // that barely widens (sample noise at the lift) is not an expansion.
  const bool troughInWindow =
      index == 0 || points[index - 1].radius >= points[index].radius;
  const bool expands = points.back().radius - points[index].radius >=
      points[index].radius * kMinimumFinalExpansionFraction;
  if (troughInWindow && expands)
    troughDistance = total - points[index].runningLength;
  return std::min({troughDistance, taper.distance, total});
}

// Terminal asymmetry calibration. Turns nearer the lift weigh more; tangents
// are measured over at least this much travel so sub-pixel sample noise does
// not register as turning.
constexpr double kMinimumTangentSpanDisplayUnits = 1.0;

// Distance-weighted signed turn angle (radians) into the lift. Positive for
// turns with positive cross(t_prev, t_next). Chords shorter than `minimumSpan`
// are merged with the segments before them.
double weightedTerminalTurn(const std::vector<ModeledPoint>& points,
                            double window, double minimumSpan) {
  if (points.size() < 3 || !(window > 0.0)) return 0.0;
  const double total = points.back().runningLength;
  Vec2 chord{};
  Vec2 later{};
  bool hasLater = false;
  std::size_t chordEnd = points.size() - 1;
  double turn = 0.0;
  for (std::size_t index = points.size() - 1; index > 0; --index) {
    if (total - points[index - 1].runningLength > window) break;
    chord.x += points[index].tangent.x;
    chord.y += points[index].tangent.y;
    if (detail::length(chord) < minimumSpan) continue;
    if (hasLater) {
      const double cross = chord.x * later.y - chord.y * later.x;
      const double dot = chord.x * later.x + chord.y * later.y;
      const double remaining = total - points[chordEnd].runningLength;
      turn += std::exp(-remaining / window) * std::atan2(cross, dot);
    }
    later = chord;
    hasLater = true;
    chord = {};
    chordEnd = index - 1;
  }
  return turn;
}

// Inner-side shift of the spear's tapered tips, from the turning momentum of
// the real stroke into its end. Zero without an active taper.
double spearBias(const detail::SignatureStrokeStyle& style,
                 const detail::SignatureStrokeStyle::Taper& taper,
                 const std::vector<ModeledPoint>& realPoints,
                 double minimumSpan) {
  if (!taper.active()) return 0.0;
  return detail::SignatureStrokeStyle::terminalLateralBias(
      weightedTerminalTurn(realPoints, style.turnLookbackDistance(),
                           minimumSpan),
      taper.strength);
}

// Live spear over the volatile tail: the distance never reaches the last
// fixed tip (`fixedEndLength` is its running length), so fixed tips keep
// their ordinary radius and the profile's zero entry slope joins them.
detail::SignatureStrokeStyle::Taper volatileSpear(
    const detail::SignatureStrokeStyle& style, double speed,
    double fixedEndLength, double endLength) {
  const auto styleTaper = style.taperForSpeed(
      std::isfinite(speed) && speed > 0.0 ? speed : 0.0);
  return {.distance = std::min(styleTaper.distance,
                               std::max(0.0, endLength - fixedEndLength)),
          .strength = styleTaper.strength};
}

}  // namespace

SignatureBrushTipModeler::SignatureBrushTipModeler(const InkStrokeConfig& config)
    : style_(config.minWidth * 0.5, config.maxWidth * 0.5,
             config.logicalDisplayUnitsPerPageUnit),
      velocityWidth_(style_),
      widthCheckpoint_{.index = 0, .snapshot = velocityWidth_.snapshot()} {
  styledStateScratch_.reserve(256);
  upstreamStateScratch_.reserve(256);
  modeledPoints_.reserve(256);
  predictionPointScratch_.reserve(64);
}

void SignatureBrushTipModeler::reset() {
  velocityWidth_.cancel();
  widthCheckpoint_ = {.index = 0, .snapshot = velocityWidth_.snapshot()};
  submittedFixedCount_ = 0;
  modeledPoints_.clear();
  styledStateScratch_.clear();
  upstreamStateScratch_.clear();
  predictionPointScratch_.clear();
}

SignatureBrushTipUpdate SignatureBrushTipModeler::update(
    SignatureBrushRealInput input,
    InkStrokeWorkStats& workStats,
    std::vector<InkStrokeDiagnosticSample>* diagnostics) {
  return processReal(input, false, workStats, diagnostics);
}

SignatureBrushTipUpdate SignatureBrushTipModeler::finish(
    SignatureBrushRealInput input,
    InkStrokeWorkStats& workStats,
    std::vector<InkStrokeDiagnosticSample>* diagnostics) {
  return processReal(input, true, workStats, diagnostics);
}

SignatureBrushTipUpdate SignatureBrushTipModeler::processReal(
    SignatureBrushRealInput input,
    bool terminal, InkStrokeWorkStats& workStats,
    std::vector<InkStrokeDiagnosticSample>* diagnostics) {
  const auto modeledStart = processWidths(input, terminal, workStats, diagnostics);
  auto result = materialize(input.stableCount, terminal, input.lastMovingSpeed,
                            workStats, diagnostics);
  result.modeledPointStart = modeledStart;
  return result;
}

SignatureBrushTipUpdate SignatureBrushTipModeler::finishDot(
    const NormalizedInput& input, double radius) {
  const CenterlineState state{.position = input.position, .velocity = {},
                             .acceleration = {}, .time = input.time};
  const auto modified = velocityWidth_.dot(input, radius);
  modeledPoints_.clear();
  modeledPoints_.push_back(makeModeledPoint(
      modified, state, nullptr, style_.minimumRadius(),
      style_.maximumRadius()));
  spear_.materialize({.body = modeledPoints_}, {}, 0.0, 0.0, 0.0,
                     styledStateScratch_, upstreamStateScratch_, nullptr);
  return splitUpdate(modeledPoints_, 0, 0);
}

SignatureBrushTipUpdate SignatureBrushTipModeler::splitUpdate(
    std::span<const ModeledPoint> points, std::size_t sourceStart,
    std::size_t upstreamSeam) {
  if (sourceStart > upstreamSeam ||
      upstreamSeam - sourceStart > upstreamStateScratch_.size())
    throw std::logic_error("invalid upstream source seam");
  const std::size_t upstreamCount = upstreamSeam - sourceStart;
  const auto upstreamStates = std::span<const UpstreamBrushTipState>(
      upstreamStateScratch_);
  return {.modeledPoints = points,
          .newFixedUpstreamStates = upstreamStates.first(upstreamCount),
          .volatileUpstreamStates = upstreamStates.subspan(upstreamCount),
          .modeledPointStart = sourceStart};
}

std::size_t SignatureBrushTipModeler::processWidths(
    SignatureBrushRealInput input,
    bool terminal, InkStrokeWorkStats& workStats,
    std::vector<InkStrokeDiagnosticSample>* diagnostics) {
  const std::size_t modeledStart = input.replacementStart;
  if (modeledStart > modeledPoints_.size())
    throw std::logic_error("modeled replacement start exceeds committed points");
  if (diagnostics != nullptr) {
    diagnostics->erase(
        std::remove_if(diagnostics->begin(),
                       diagnostics->end(),
                       [modeledStart](const auto& sample) {
                         return sample.predicted ||
                             sample.modeledIndex >= modeledStart;
                       }),
        diagnostics->end());
  }
  const bool appendOnly = modeledStart == modeledPoints_.size();
  if (!appendOnly) {
    if (modeledStart != widthCheckpoint_.index)
      throw std::logic_error("width checkpoint does not match model seam");
    modeledPoints_.resize(modeledStart);
    velocityWidth_.restore(widthCheckpoint_.snapshot);
  }
  for (std::size_t index = modeledStart; index < input.states.size(); ++index) {
    const auto& modeledInput = input.states[index];
    const auto& modeled = modeledInput.state;
    const double modeledTime = modeled.time + input.timeOffset;
    const auto event = terminal && index + 1 == input.states.size()
        ? InkStrokeEventType::Up
        : modeledPoints_.empty() ? InkStrokeEventType::Down : InkStrokeEventType::Move;
    const detail::NormalizedInput normalized = {
        .eventType = event, .position = modeled.position, .time = modeledTime,
        .stylus = {
            .pressure = modeled.pressure >= 0.0 ? std::optional<double>{modeled.pressure} : std::nullopt,
            .tilt = modeled.tilt >= 0.0 ? std::optional<double>{modeled.tilt} : std::nullopt,
            .orientation = modeled.orientation >= 0.0 ? std::optional<double>{modeled.orientation} : std::nullopt}};
    const auto modified = event == InkStrokeEventType::Down
        ? velocityWidth_.begin(normalized, modeled.velocity)
        : velocityWidth_.update(normalized, modeled.velocity);
    modeledPoints_.push_back(makeModeledPoint(
        modified, modeled,
        modeledPoints_.empty() ? nullptr : &modeledPoints_.back(),
        style_.minimumRadius(), style_.maximumRadius(), input.timeOffset));
    if (diagnostics != nullptr) {
      const double speed = detail::length(modeled.velocity);
      const double scale = style_.logicalDisplayUnitsPerPageUnit();
      const double displaySpeed = speed * scale;
      const double forward = detail::forwardAcceleration(
          modeled.velocity, modeled.acceleration);
      const double velocityLength = detail::length(modeled.velocity);
      const double lateral = velocityLength > 0.0
          ? crossMagnitude(modeled.velocity, modeled.acceleration) / velocityLength
          : 0.0;
      diagnostics->push_back({
          .modeledIndex = index,
          .rawSourceIndex = modeled.rawSourceIndex,
          .modeledSourceIndex = modeled.modeledSourceIndex,
          .time = modeledTime,
          .position = modeled.position,
          .runningLength = modeledPoints_.back().runningLength,
          .velocity = modeled.velocity,
          .displaySpeed = displaySpeed,
          .normalizedSpeed = style_.normalizedSpeed(speed),
          .acceleration = modeled.acceleration,
          .forwardAcceleration = forward,
          .lateralAcceleration = lateral,
          .runningLengthDisplay = modeledPoints_.back().runningLength * scale,
          .forwardAccelerationDisplay = forward * scale,
          .lateralAccelerationDisplay = lateral * scale,
          .dtSeconds = modified.dtSeconds,
          .turnFactor = modified.turnFactor,
          .effectiveSpeedDisplay = modified.effectiveSpeedDisplay,
          .targetRadius = modified.targetRadius,
          .radius = modified.radius,
          .segmentDistance = modified.segmentDistance,
          .responseDistancePage = modified.responseDistancePage,
          .responseAlpha = modified.responseAlpha,
          .finalRadius = modified.radius,
          .stable = index < input.stableCount,
          .real = true,
          .predicted = modeled.predicted});
    }
    ++workStats.widthPointsProcessed;
    if (index + 1 <= input.stableCount) {
      widthCheckpoint_ = {
          .index = index + 1, .snapshot = velocityWidth_.snapshot()};
    }
  }
  return modeledStart;
}

SignatureBrushTipUpdate SignatureBrushTipModeler::materialize(
    std::size_t stableCount, bool terminal, double lastMovingSpeed,
    InkStrokeWorkStats& workStats,
    std::vector<InkStrokeDiagnosticSample>* diagnostics) {
  const auto& points = modeledPoints_;
  const std::size_t modelStable = std::min(
      stableCount, points.size());
  const std::size_t widthStable =
      std::min(widthCheckpoint_.index, points.size());
  const std::size_t stablePrefix = std::min(modelStable, widthStable);
  if (stablePrefix < submittedFixedCount_)
    throw std::logic_error("upstream fixed frontier moved backwards");

  // Stable states are final at once at their ordinary radius; a live update
  // shapes only the volatile tail after them.
  detail::SignatureStrokeStyle::Taper taper;
  TerminalStyling terminalStyling;
  bool restart = false;
  std::size_t fixedCount = stablePrefix;
  if (!terminal && !points.empty()) {
    taper = volatileSpear(
        style_, lastMovingSpeed,
        stablePrefix > 0 ? points[stablePrefix - 1].runningLength : 0.0,
        points.back().runningLength);
  } else if (terminal) {
    const double speed = std::isfinite(lastMovingSpeed) && lastMovingSpeed > 0.0
        ? lastMovingSpeed
        : 0.0;
    const auto styleTaper = style_.taperForSpeed(speed);
    taper = {.distance = troughAnchoredTaperDistance(points, style_, styleTaper,
                                                     workStats),
             .strength = styleTaper.strength};
    if (taper.active() && submittedFixedCount_ > 0 && !points.empty()) {
      const double entry = points.back().runningLength - taper.distance;
      restart = points[submittedFixedCount_ - 1].runningLength > entry;
    }
    // Re-extruding the whole stroke once at lift-off is O(N), like the
    // handoff that follows it. The finished suffix is emitted as volatile
    // states after the (possibly restarted) fixed prefix.
    if (restart) submittedFixedCount_ = 0;
    fixedCount = submittedFixedCount_;
    terminalStyling = {
        .speed = speed,
        .taperDistance = taper.active() ? taper.distance : 0.0,
        .untaperedRadius = points.empty() ? 0.0 : points.back().radius,
        .terminalRadius = 0.0};
  }
  const std::size_t suffixStart = submittedFixedCount_;
  workStats.immutableStatesReused += suffixStart;
  const double minimumSpan = kMinimumTangentSpanDisplayUnits /
      style_.logicalDisplayUnitsPerPageUnit();
  const double bias = spearBias(style_, taper, points, minimumSpan);
  const std::span<const ModeledPoint> allPoints(points);
  spear_.materialize({.prefix = allPoints.first(suffixStart),
                      .body = allPoints.subspan(suffixStart)},
                     taper, style_.minimumTerminalRadius(), bias, minimumSpan,
                     styledStateScratch_, upstreamStateScratch_, &workStats);
  if (terminal) terminalStyling.lateralBias = bias;
  if (terminal && !styledStateScratch_.empty()) {
    const auto& endTip = styledStateScratch_.back();
    terminalStyling.terminalRadius = endTip.radius;
    terminalStyling.coversContact =
        detail::distance(endTip.center, points.back().point) <= endTip.radius;
  }
  workStats.tipStatesMaterialized += upstreamStateScratch_.size();
  if (diagnostics != nullptr) {
    for (auto& diagnostic : *diagnostics) {
      if (!diagnostic.predicted && diagnostic.modeledIndex >= suffixStart &&
          diagnostic.modeledIndex < points.size()) {
        if (taper.active()) {
          diagnostic.finalRadius =
              styledStateScratch_[diagnostic.modeledIndex - suffixStart].radius;
        }
        diagnostic.fixedCenterlineFrontier = fixedCount;
        diagnostic.contourSourceStart = suffixStart;
        diagnostic.contourSourceEnd = points.size();
      }
    }
  }
  submittedFixedCount_ = fixedCount;
  auto result = splitUpdate(modeledPoints_, suffixStart, fixedCount);
  result.styledStates = styledStateScratch_;
  result.styledStart = suffixStart;
  result.restartUpstream = restart;
  result.terminalStyling = terminalStyling;
  return result;
}

SignatureBrushTipUpdate SignatureBrushTipModeler::predict(
    std::span<const CenterlineState> predicted,
    std::vector<InkStrokeDiagnosticSample>* diagnostics) {
  const auto& realPoints = modeledPoints_;
  if (realPoints.size() < submittedFixedCount_)
    throw std::logic_error("prediction real state range is invalid");
  const std::size_t realStart = submittedFixedCount_;
  auto& points = predictionPointScratch_;
  ensureScratchCapacity(points, realPoints.size() - realStart + predicted.size(),
                        nullptr);
  points.clear();
  if (diagnostics != nullptr) {
    diagnostics->erase(
        std::remove_if(diagnostics->begin(),
                       diagnostics->end(),
                       [](const auto& sample) { return sample.predicted; }),
        diagnostics->end());
  }
  points.insert(points.end(),
                realPoints.begin() + static_cast<std::ptrdiff_t>(realStart),
                realPoints.end());
  detail::VelocityWidthModel width = velocityWidth_;
  const ModeledPoint* previous = realPoints.empty() ? nullptr : &realPoints.back();
  for (const auto& state : predicted) {
    const detail::NormalizedInput input = {
        .eventType = InkStrokeEventType::Move, .position = state.position,
        .time = state.time,
        .stylus = {
            .pressure = state.pressure >= 0.0 ? std::optional<double>{state.pressure} : std::nullopt,
            .tilt = state.tilt >= 0.0 ? std::optional<double>{state.tilt} : std::nullopt,
            .orientation = state.orientation >= 0.0 ? std::optional<double>{state.orientation} : std::nullopt}};
    const auto modified = width.update(input, state.velocity);
    points.push_back(makeModeledPoint(
        modified, state, previous, style_.minimumRadius(),
        style_.maximumRadius()));
    if (diagnostics != nullptr) {
      const std::size_t predictedIndex =
          points.size() - (realPoints.size() - realStart) - 1;
      const double speed = detail::length(state.velocity);
      const double scale = style_.logicalDisplayUnitsPerPageUnit();
      const double forward = detail::forwardAcceleration(
          state.velocity, state.acceleration);
      const double lateral = detail::lateralAcceleration(
          state.velocity, state.acceleration);
      diagnostics->push_back({
          .modeledIndex = realPoints.size() + predictedIndex,
          .rawSourceIndex = state.rawSourceIndex,
          .modeledSourceIndex = state.modeledSourceIndex,
          .time = state.time,
          .position = state.position,
          .runningLength = points.back().runningLength,
          .velocity = state.velocity,
          .displaySpeed = speed * scale,
          .normalizedSpeed = style_.normalizedSpeed(speed),
          .acceleration = state.acceleration,
          .forwardAcceleration = forward,
          .lateralAcceleration = lateral,
          .runningLengthDisplay = points.back().runningLength * scale,
          .forwardAccelerationDisplay = forward * scale,
          .lateralAccelerationDisplay = lateral * scale,
          .dtSeconds = modified.dtSeconds,
          .turnFactor = modified.turnFactor,
          .effectiveSpeedDisplay = modified.effectiveSpeedDisplay,
          .targetRadius = modified.targetRadius,
          .radius = modified.radius,
          .segmentDistance = modified.segmentDistance,
          .responseDistancePage = modified.responseDistancePage,
          .responseAlpha = modified.responseAlpha,
          .finalRadius = modified.radius,
          .stable = false,
          .real = false,
          .predicted = true});
    }
    previous = &points.back();
  }
  // The spear spans the volatile real tail plus the predicted extension, so
  // fast strokes lead with the shape they will finish with. It never reaches
  // the last fixed tip.
  const double tipSpeed =
      predicted.empty() ? 0.0 : detail::length(predicted.back().velocity);
  const detail::SignatureStrokeStyle::Taper predictTaper = points.empty()
      ? detail::SignatureStrokeStyle::Taper{}
      : volatileSpear(style_, tipSpeed,
                      realStart > 0 ? realPoints[realStart - 1].runningLength
                                    : 0.0,
                      points.back().runningLength);
  // The fixed real prefix is read-only context: the segment into the first
  // volatile tip and its tangent see the same geometry as a live update.
  const double minimumSpan = kMinimumTangentSpanDisplayUnits /
      style_.logicalDisplayUnitsPerPageUnit();
  const double predictBias =
      spearBias(style_, predictTaper, realPoints, minimumSpan);
  spear_.materialize(
      {.prefix = std::span<const ModeledPoint>(realPoints).first(realStart),
       .body = points},
      predictTaper, style_.minimumTerminalRadius(), predictBias, minimumSpan,
      styledStateScratch_, upstreamStateScratch_, nullptr);
  if (diagnostics != nullptr && predictTaper.active()) {
    for (auto& sample : *diagnostics) {
      if (sample.predicted && sample.modeledIndex >= realStart &&
          sample.modeledIndex - realStart < styledStateScratch_.size()) {
        sample.finalRadius =
            styledStateScratch_[sample.modeledIndex - realStart].radius;
      }
    }
  }
  // Prediction is entirely replaceable. The copied real tail must remain in
  // the volatile span so a later real update can replace it; it is not a new
  // upstream fixed frontier.
  auto result = splitUpdate(points, realStart, realStart);
  result.styledStates = styledStateScratch_;
  result.styledStart = 0;
  return result;
}

}  // namespace margelo::nitro::inksignpdf::detail
