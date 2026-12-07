#pragma once

#include "InkEngine.hpp"
#include "primitives/StrokePrimitives.hpp"
#include "input/CurrentInkInputModeler.hpp"
#include "ink/strokes/internal/brush_tip_state.h"
#include "modeling/SignatureStrokeStyle.hpp"
#include "modeling/SpearMaterializer.hpp"
#include "modeling/VelocityWidthModel.hpp"

#include <span>
#include <vector>

namespace margelo::nitro::inksignpdf::detail {

// Complete authoritative real modeled sequence and its replacement/stability
// boundaries. Predicted states must never be supplied through this interface.
struct SignatureBrushRealInput {
  std::span<const CurrentInkModeledInput> states;
  std::size_t replacementStart = 0;
  std::size_t stableCount = 0;
  double lastMovingSpeed = 0.0;
  double timeOffset = 0.0;
};

struct TerminalStyling {
  double speed = 0.0;
  double taperDistance = 0.0;
  double untaperedRadius = 0.0;
  double terminalRadius = 0.0;
  // Signed inner-normal shift of tapered tips, as a fraction of each tip's
  // inset (ordinary minus tapered radius). Zero for straight or slow lifts.
  double lateralBias = 0.0;
  bool coversContact = true;
};

// All spans borrow owner storage until its next update, finish, predict or reset.
// Prediction results have no new fixed states: their volatile span contains the
// replaceable real tail followed by predicted states.
struct SignatureBrushTipUpdate {
  // Borrows the complete width-derived real sequence (or the disposable
  // prediction sequence for predict()). The view is consumed synchronously by
  // InkEngine before the next brush operation.
  std::span<const ModeledPoint> modeledPoints;
  // These spans contain policy output in the representation consumed by
  // Google Ink's BrushTipExtruder. Fixed states are 1:1 with modeled points;
  // tapered volatile segments carry extra interpolated states, so volatile
  // states may outnumber their modeled points.
  std::span<const ink::strokes_internal::BrushTipState>
      newFixedUpstreamStates;
  std::span<const ink::strokes_internal::BrushTipState>
      volatileUpstreamStates;
  std::size_t modeledPointStart = 0;
  // Styled tips 1:1 with modeledPoints[styledStart..] (before interpolation),
  // for diagnostics and tests.
  std::span<const StyledTipState> styledStates;
  std::size_t styledStart = 0;
  // Finish only: the terminal taper reaches states already submitted as
  // fixed. The consumer restarts upstream extrusion before extending, and
  // volatileUpstreamStates then holds the complete styled stroke.
  bool restartUpstream = false;
  TerminalStyling terminalStyling;
};

// One continuous signature brush. Adopts Google Ink's distinction between
// stable input and fixed tip states. The modeled-point sequence and reusable
// materialization buffers are owned here; only semantic width state is copied
// for prediction.
//
// Tip states become fixed as soon as their centerline input is stable, at
// their ordinary radius. Live updates and prediction shape only the volatile
// tail (real and predicted) as a speed-scaled spear bounded by its arc length,
// so the fixed frontier never waits for the taper. finish() applies the full
// trough-anchored terminal taper once.
class SignatureBrushTipModeler {
 public:
  explicit SignatureBrushTipModeler(const InkStrokeConfig& config);
  SignatureBrushTipModeler(const SignatureBrushTipModeler&) = delete;
  SignatureBrushTipModeler& operator=(const SignatureBrushTipModeler&) = delete;
  SignatureBrushTipModeler(SignatureBrushTipModeler&&) = delete;
  SignatureBrushTipModeler& operator=(SignatureBrushTipModeler&&) = delete;

  SignatureBrushTipUpdate update(
      SignatureBrushRealInput input,
      InkStrokeWorkStats& workStats,
      std::vector<InkStrokeDiagnosticSample>* diagnostics = nullptr);
  SignatureBrushTipUpdate finish(
      SignatureBrushRealInput input,
      InkStrokeWorkStats& workStats,
      std::vector<InkStrokeDiagnosticSample>* diagnostics = nullptr);
  SignatureBrushTipUpdate finishDot(
      const NormalizedInput& input, double radius);
  SignatureBrushTipUpdate predict(
      std::span<const CenterlineState> predicted,
      std::vector<InkStrokeDiagnosticSample>* diagnostics = nullptr);
  // Finish output must be consumed before reset; reset retains all capacities.
  void reset();

  const SignatureStrokeStyle& style() const noexcept { return style_; }
  double currentTurnFactor() const noexcept {
    return velocityWidth_.snapshot().turnFactor;
  }
  const std::vector<ModeledPoint>& modeledPoints() const noexcept {
    return modeledPoints_;
  }

 private:
  SignatureBrushTipUpdate processReal(
      SignatureBrushRealInput input,
      bool terminal, InkStrokeWorkStats& workStats,
      std::vector<InkStrokeDiagnosticSample>* diagnostics);
  std::size_t processWidths(
      SignatureBrushRealInput input,
      bool terminal, InkStrokeWorkStats& workStats,
      std::vector<InkStrokeDiagnosticSample>* diagnostics);
  SignatureBrushTipUpdate materialize(
      std::size_t stableCount, bool terminal, double lastMovingSpeed,
      InkStrokeWorkStats& workStats,
      std::vector<InkStrokeDiagnosticSample>* diagnostics);
  SignatureBrushTipUpdate splitUpdate(std::span<const ModeledPoint> points,
                                      std::size_t sourceStart,
                                      std::size_t upstreamSeam);

  // Configuration is immutable.
  const SignatureStrokeStyle style_;
  VelocityWidthModel velocityWidth_;
  struct WidthCheckpoint {
    std::size_t index = 0;
    VelocityWidthModel::Snapshot snapshot;
  };
  WidthCheckpoint widthCheckpoint_;
  std::size_t submittedFixedCount_ = 0;
  SpearMaterializer spear_;
  std::vector<StyledTipState> styledStateScratch_;
  std::vector<ink::strokes_internal::BrushTipState> upstreamStateScratch_;
  std::vector<ModeledPoint> modeledPoints_;
  std::vector<ModeledPoint> predictionPointScratch_;
};

}  // namespace margelo::nitro::inksignpdf::detail
