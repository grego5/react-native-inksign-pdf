#pragma once

#include "input/InputNormalizer.hpp"
#include "modeling/SignatureStrokeStyle.hpp"

#include <cstddef>

namespace margelo::nitro::inksignpdf::detail {

struct VelocityWidthPoint {
  NormalizedInput input;
  double dtSeconds = 0.0;
  double turnFactor = 1.0;
  double effectiveSpeedDisplay = 0.0;
  double targetRadius = 0.0;
  double segmentDistance = 0.0;
  double responseDistancePage = 0.0;
  double responseAlpha = 0.0;
  double radius = 0.0;
};

// Owns the stateful page-space radius recurrence. Taper and outline
// construction are owned by SignatureStrokeStyle and geometry stages.
//
// The turn rate is measured from a reference direction once the pen has
// travelled a minimum display distance and time span; between measurements
// the last turn factor holds. Per-sample angles at 360 Hz are dominated by
// digitizer quantization and millisecond timestamp alternation.
class VelocityWidthModel {
 public:
  struct Snapshot {
    double radiusPage = 0.0;
    Vec2 previousPositionPage;
    double previousTimeSeconds = 0.0;
    Vec2 turnReferenceVelocityPage;
    double turnReferenceTimeSeconds = 0.0;
    double turnTravelPage = 0.0;
    double turnFactor = 1.0;
    bool initialized = false;
  };

  explicit VelocityWidthModel(const SignatureStrokeStyle& style);

  VelocityWidthPoint begin(const NormalizedInput& input, Vec2 velocity);
  VelocityWidthPoint dot(const NormalizedInput& input, double radius) const;
  VelocityWidthPoint update(const NormalizedInput& input, Vec2 velocity);
  void cancel();

  Snapshot snapshot() const noexcept { return state_; }
  void restore(Snapshot snapshot) noexcept { state_ = snapshot; }

  static constexpr double kMinTurnTravelDisplayUnits = 1.0;
  static constexpr double kMinTurnSpanSeconds = 0.005;

 private:
  VelocityWidthPoint apply(const NormalizedInput& input, Vec2 velocity,
                           bool initialize);
  double measureTurn(const NormalizedInput& input, Vec2 velocity, double speed,
                     double segmentDistance);

  const SignatureStrokeStyle& style_;
  Snapshot state_;
};

}  // namespace margelo::nitro::inksignpdf::detail
