#include "modeling/VelocityWidthModel.hpp"
#include "primitives/StrokePrimitives.hpp"

#include <algorithm>
#include <cmath>

namespace margelo::nitro::inksignpdf::detail {

VelocityWidthModel::VelocityWidthModel(const SignatureStrokeStyle& style)
    : style_(style) {}

VelocityWidthPoint VelocityWidthModel::begin(const NormalizedInput& input,
                                             Vec2 velocity) {
  return apply(input, velocity, true);
}

VelocityWidthPoint VelocityWidthModel::dot(const NormalizedInput& input,
                                            double radius) const {
  const double clampedRadius = std::clamp(
      std::isfinite(radius) ? radius : style_.minimumRadius(),
      style_.minimumRadius(), style_.maximumRadius());
  return {.input = input,
          .dtSeconds = 0.0,
          .turnFactor = 1.0,
          .effectiveSpeedDisplay = 0.0,
          .targetRadius = clampedRadius,
          .segmentDistance = 0.0,
          .responseDistancePage = style_.responseDistancePage(),
          .responseAlpha = 0.0,
          .radius = clampedRadius};
}

VelocityWidthPoint VelocityWidthModel::update(const NormalizedInput& input,
                                              Vec2 velocity) {
  return apply(input, velocity, false);
}

void VelocityWidthModel::cancel() {
  state_ = {.radiusPage = style_.minimumRadius()};
}

double VelocityWidthModel::measureTurn(const NormalizedInput& input,
                                       Vec2 velocity, double speed,
                                       double segmentDistance) {
  if (!(speed > 0.0)) return 1.0;
  const double referenceSpeed = length(state_.turnReferenceVelocityPage);
  if (!(referenceSpeed > 0.0)) {
    state_.turnReferenceVelocityPage = velocity;
    state_.turnReferenceTimeSeconds = input.time;
    state_.turnTravelPage = 0.0;
    return state_.turnFactor;
  }
  state_.turnTravelPage += segmentDistance;
  const double span = input.time - state_.turnReferenceTimeSeconds;
  const double minimumTravel =
      kMinTurnTravelDisplayUnits / style_.logicalDisplayUnitsPerPageUnit();
  // The tolerance keeps millisecond timestamps (2 + 3 ms) on the boundary.
  if (state_.turnTravelPage < minimumTravel ||
      span < kMinTurnSpanSeconds - 1e-9) {
    return state_.turnFactor;
  }
  const double cosine = std::clamp(
      ::margelo::nitro::inksignpdf::detail::dot(
          scale(state_.turnReferenceVelocityPage, 1.0 / referenceSpeed),
          scale(velocity, 1.0 / speed)),
      -1.0, 1.0);
  const double angularRate = std::acos(cosine) / span;
  state_.turnFactor = std::pow(
      std::clamp((std::cos(angularRate / 90.0) - 0.65) / 0.35, 0.0, 1.0), 3.0);
  state_.turnReferenceVelocityPage = velocity;
  state_.turnReferenceTimeSeconds = input.time;
  state_.turnTravelPage = 0.0;
  return state_.turnFactor;
}

VelocityWidthPoint VelocityWidthModel::apply(const NormalizedInput& input,
                                             Vec2 velocity,
                                             bool initialize) {
  const double speed = isFinite(velocity) ? length(velocity) : 0.0;
  const double effectiveSpeedDisplay =
      speed * style_.logicalDisplayUnitsPerPageUnit();
  const double unattenuatedTarget =
      style_.radiusTargetForEffectiveSpeedDisplay(effectiveSpeedDisplay);
  if (initialize || !state_.initialized) {
    state_ = {.radiusPage = style_.minimumRadius(),
              .previousPositionPage = input.position,
              .previousTimeSeconds = input.time,
              .turnReferenceVelocityPage = velocity,
              .turnReferenceTimeSeconds = input.time,
              .initialized = true};
    return {.input = input,
            .dtSeconds = 0.0,
            .turnFactor = 1.0,
            .effectiveSpeedDisplay = effectiveSpeedDisplay,
            .targetRadius = unattenuatedTarget,
            .segmentDistance = 0.0,
            .responseDistancePage = style_.responseDistancePage(),
            .responseAlpha = 0.0,
            .radius = state_.radiusPage};
  }

  const double dtSeconds = input.time - state_.previousTimeSeconds;
  const double segmentDistance =
      distance(input.position, state_.previousPositionPage);
  const double turnFactor = dtSeconds > 0.0
      ? measureTurn(input, velocity, speed, segmentDistance)
      : 1.0;
  const double effectiveSpeed = speed *
      style_.logicalDisplayUnitsPerPageUnit() * turnFactor;
  const double targetRadius =
      style_.radiusTargetForEffectiveSpeedDisplay(effectiveSpeed);
  double& radius = state_.radiusPage;
  const bool contracting = targetRadius < radius;
  const double responseDistancePage = style_.responseDistancePage(contracting);
  const double alpha =
      style_.distanceResponseFactor(segmentDistance, contracting);
  radius += alpha * (targetRadius - radius);
  radius = std::clamp(radius, style_.minimumRadius(), style_.maximumRadius());
  state_.previousPositionPage = input.position;
  state_.previousTimeSeconds = input.time;
  return {.input = input,
          .dtSeconds = dtSeconds,
          .turnFactor = turnFactor,
          .effectiveSpeedDisplay = effectiveSpeed,
          .targetRadius = targetRadius,
          .segmentDistance = segmentDistance,
          .responseDistancePage = responseDistancePage,
          .responseAlpha = alpha,
          .radius = radius};
}

}  // namespace margelo::nitro::inksignpdf::detail
