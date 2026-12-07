#pragma once

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace margelo::nitro::inksignpdf::detail {

// Stroke-scoped signature policy. It owns width and terminal style policy;
// VelocityWidthModel owns the radius recurrence state.
class SignatureStrokeStyle {
 public:
  // Modeled velocity is in frozen page units per second. Convert it through
  // the stroke's display scale before comparing it with this fixed reference.
  static constexpr double kVelocityReferenceRate = 960.0;
  // Styling calibration, not a geometric invariant or public knob.
  static constexpr double kGrowthDistanceResponseStrength = 6.0;
  static constexpr double kContractionDistanceResponseStrength = 2.0;
  static constexpr double kMinimumTerminalRadiusFraction = 0.25;
  // Longest terminal taper, reached by a saturated lift-off, in brush
  // diameters: a short uneven spear proportional to the pen. The eased
  // profile keeps most of this length near full width.
  static constexpr double kMaximumTaperBrushDiameters = 7.0;
  // Turning momentum into the lift is measured over this much travel,
  // independent of the taper length, so the hairpin or curve that launches
  // a flick still drives the one-sided shave.
  static constexpr double kTurnLookbackDistanceLogical = 300.0;
  // Lift-off speeds at or below the deadzone keep a full round cap; the
  // taper ramps smoothly to full strength at the saturation speed.
  static constexpr double kTaperSpeedDeadzoneDisplay = 250.0;
  static constexpr double kTaperSpeedSaturationDisplay = 2400.0;
  // A weighted 0.5 rad (~29 degree) turn maps to tanh(1) of the full
  // asymmetry bias, so ordinary curved flicks shave visibly.
  static constexpr double kReferenceTurnRadians = 0.5;
  static constexpr double kMaximumTerminalAsymmetry = 0.95;
  struct Taper {
    double distance = 0.0;
    // Continuous terminal attenuation amount in [0, 1].
    double strength = 0.0;

    bool active() const noexcept {
      return distance > 0.0 && strength > 0.0;
    }
  };

  SignatureStrokeStyle(double minimumRadius, double maximumRadius,
                       double logicalDisplayUnitsPerPageUnit = 1.0)
      : minimumRadius_(minimumRadius), maximumRadius_(maximumRadius),
        logicalDisplayUnitsPerPageUnit_(logicalDisplayUnitsPerPageUnit) {
    if (!std::isfinite(minimumRadius_) || !std::isfinite(maximumRadius_) ||
        minimumRadius_ < 0.0 || maximumRadius_ < minimumRadius_) {
      throw std::invalid_argument("invalid width bounds");
    }
    if (!std::isfinite(logicalDisplayUnitsPerPageUnit_) ||
        logicalDisplayUnitsPerPageUnit_ <= 0.0) {
      throw std::invalid_argument("invalid display scale");
    }
  }

  double minimumRadius() const noexcept { return minimumRadius_; }
  double maximumRadius() const noexcept { return maximumRadius_; }
  double maximumTaperDistance() const noexcept {
    return kMaximumTaperBrushDiameters * brushSizePage();
  }
  double turnLookbackDistance() const noexcept {
    return kTurnLookbackDistanceLogical / logicalDisplayUnitsPerPageUnit_;
  }
  double minimumTerminalRadius() const noexcept {
    return minimumRadius_ * kMinimumTerminalRadiusFraction;
  }

  Taper taperForSpeed(double speed) const noexcept {
    const double amount = terminalResponseAmount(speed);
    return {.distance = maximumTaperDistance() * amount,
            .strength = amount};
  }

  double logicalDisplayUnitsPerPageUnit() const noexcept {
    return logicalDisplayUnitsPerPageUnit_;
  }

  double brushSizePage() const noexcept { return 2.0 * maximumRadius_; }

  double distanceResponseStrength(bool contracting = false) const noexcept {
    return contracting ? kContractionDistanceResponseStrength
                       : kGrowthDistanceResponseStrength;
  }

  double responseDistancePage(bool contracting = false) const noexcept {
    return brushSizePage() * distanceResponseStrength(contracting);
  }

  double normalizedSpeed(double speed) const noexcept {
    return normalizedSpeedForDisplaySpeed(speed);
  }

  double radiusTargetForEffectiveSpeedDisplay(
      double effectiveSpeedDisplay) const noexcept {
    const double speed = std::isfinite(effectiveSpeedDisplay) &&
            effectiveSpeedDisplay > 0.0
        ? effectiveSpeedDisplay
        : 0.0;
    const double x = speed / kVelocityReferenceRate;
    const double u = std::exp(-4.0 * std::exp(-4.0 * x));
    return minimumRadius_ + u * (maximumRadius_ - minimumRadius_);
  }

  double distanceResponseFactor(double distancePage,
                                bool contracting = false) const noexcept {
    if (minimumRadius_ == maximumRadius_ ||
        !std::isfinite(distancePage) || distancePage <= 0.0)
      return 0.0;
    const double response = responseDistancePage(contracting);
    if (!(response > 0.0) || !std::isfinite(response)) return 0.0;
    return -std::expm1(-distancePage / response);
  }

  // Deadzone plus smoothstep: exactly zero for slow stops, exactly one for
  // saturated flicks, with zero slope at both ends of the ramp.
  double terminalResponseAmount(double speed) const noexcept {
    if (std::isnan(speed) || !(speed > 0.0)) return 0.0;
    const double displaySpeed = speed * logicalDisplayUnitsPerPageUnit_;
    const double t = std::clamp(
        (displaySpeed - kTaperSpeedDeadzoneDisplay) /
            (kTaperSpeedSaturationDisplay - kTaperSpeedDeadzoneDisplay),
        0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
  }

  // Radius at `remaining` arclength before the stroke end, measured from the
  // floor with an eased spear profile (1 - u)^3: it leaves the ordinary
  // radius with zero slope and zero curvature at the taper entry (u = 1),
  // keeps 87.5% of the width at the midpoint, then narrows steeply into the
  // floor, whose round cap keeps the point slightly blunt.
  static double terminalRadiusAt(
      double ordinaryRadius, double remaining, double effectiveDistance,
      double amount, double minimumRadius) noexcept {
    if (effectiveDistance <= 0.0 || amount <= 0.0 ||
        remaining >= effectiveDistance)
      return ordinaryRadius;
    const double u = std::clamp(
        std::max(remaining, 0.0) / effectiveDistance, 0.0, 1.0);
    const double influence = (1.0 - u) * (1.0 - u) * (1.0 - u);
    const double speedAmount = std::clamp(amount, 0.0, 1.0);
    const double floor = std::min(minimumRadius, ordinaryRadius);
    return floor + (ordinaryRadius - floor) * (1.0 - speedAmount * influence);
  }

  static double terminalLateralBias(double weightedTurnRadians,
                                    double taperStrength) noexcept {
    if (!std::isfinite(weightedTurnRadians) || !std::isfinite(taperStrength) ||
        !(taperStrength > 0.0))
      return 0.0;
    const double raw = std::tanh(weightedTurnRadians / kReferenceTurnRadians);
    return std::clamp(std::clamp(taperStrength, 0.0, 1.0) * raw,
                      -kMaximumTerminalAsymmetry, kMaximumTerminalAsymmetry);
  }

 private:
  double normalizedSpeedForDisplaySpeed(double speed) const noexcept {
    const double movingSpeed = std::isfinite(speed) && speed > 0.0 ? speed : 0.0;
    const double displaySpeed =
        movingSpeed * logicalDisplayUnitsPerPageUnit_;
    return std::clamp(displaySpeed / kVelocityReferenceRate, 0.0, 1.0);
  }

  double minimumRadius_ = 0.0;
  double maximumRadius_ = 0.0;
  double logicalDisplayUnitsPerPageUnit_ = 1.0;
};

}  // namespace margelo::nitro::inksignpdf::detail
