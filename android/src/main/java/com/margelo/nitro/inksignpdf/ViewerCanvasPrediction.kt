package com.margelo.nitro.inksignpdf

import android.os.SystemClock
import android.view.MotionEvent
import kotlin.math.max

/**
 * Applies one accepted real move batch together with the platform prediction.
 * Opaque ink keeps the committed real contours and composites the prediction
 * snapshot behind them, so it needs both frames: the real batch is applied,
 * then prediction is replaced. Translucent ink presents either snapshot alone,
 * so one fused crossing returns the prediction or, without a usable one, the
 * committed frame. Returns false when the real mutation failed.
 */
internal fun ViewerCanvas.applyMoveBatch(): Boolean {
  if ((strokeColor() ushr 24) == 0xFF) {
    val frame = try {
      inkEngine.mutateRealBatchAndRead(InkEngine.BATCH_OPERATION_UPDATE, realInputBatch)
    } catch (_: InkStrokeMutationException) {
      return false
    }
    recordRealBatch(frame, realInputBatch.count)
    applyCommittedFrame(frame)
    replacePrediction()
    return true
  }
  val predictionRequested = preparePrediction()
  val frame = try {
    inkEngine.mutateRealBatchWithPredictionAndRead(
      realInputBatch,
      predictedInputBatch,
      predictionCurrentTimeMillis(),
    )
  } catch (_: InkStrokeMutationException) {
    return false
  }
  recordRealBatch(frame, realInputBatch.count)
  presentPrediction(frame, predictionRequested)
  return true
}

/**
 * Replaces prediction after a committed frame was applied. Prediction is
 * presentation-only: a skipped or failed replacement leaves it hidden.
 */
internal fun ViewerCanvas.replacePrediction() {
  if (activePointerId == ViewerCanvas.noPointer) return
  val predictionRequested = preparePrediction()
  val frame = if (!predictionRequested) {
    null
  } else {
    try {
      val currentTimeMillis = predictionCurrentTimeMillis()
      InkPerfetto.section("InkSign/platform prediction replacement") {
        inkEngine.replacePredictedInputs(predictedInputBatch, currentTimeMillis)
      }.also {
        InkPerfetto.counter(
          "InkSign prediction replacement current time ms",
          currentTimeMillis.toLong(),
        )
        perfetto.marker("InkSign/platform prediction")
      }
    } catch (_: InkStrokePredictionException) {
      null
    }
  }
  presentPrediction(frame, predictionRequested)
}

/** Fills the predicted batch and reports whether it should reach native prediction. */
private fun ViewerCanvas.preparePrediction(): Boolean {
  val startedAt = SystemClock.elapsedRealtimeNanos()
  val usable = preparePredictedInputBatch()
  predictionDurationNanos += (SystemClock.elapsedRealtimeNanos() - startedAt).coerceAtLeast(0L)
  return usable
}

/**
 * Presents the engine's answer to one prediction opportunity: a usable
 * PREDICTION frame is installed; a COMMITTED frame (fused move without
 * prediction) replaces the real contours; anything else hides prediction.
 */
private fun ViewerCanvas.presentPrediction(frame: InkStrokeFrame?, predictionRequested: Boolean) {
  val installed = when {
    frame == null -> false
    frame.type == InkStrokeFrameCodec.COMMITTED_TYPE -> {
      applyCommittedFrame(frame)
      false
    }
    frame.type != InkStrokeFrameCodec.PREDICTION_TYPE ->
      error("Prediction returned frame type ${frame.type}")
    frame.diagnostics.suppressionReason == ViewerCanvas.PREDICTION_SUPPRESSION_NONE &&
      frame.contours.isNotEmpty() -> {
      applyPredictionFrame(frame)
      true
    }
    else -> false
  }
  if (installed) {
    predictionFrameCount += 1L
    perfetto.marker("InkSign/prediction installed")
  } else {
    // A suppressed PREDICTION frame describes the engine's restored real tail,
    // but the display falls back to retained committed contours that lag that
    // tail, so clearPrediction() repaints the composition bounds instead.
    frontBufferComposition.clearPrediction()
    predictionSuppressedCount += 1L
    perfetto.marker("InkSign/prediction suppressed")
  }
  if (predictionRequested && frame != null) reportPredictionDiagnostics(frame)
  reportPredictionCounters()
}

/**
 * Fills [ViewerCanvas.predictedInputBatch] from the platform predictor,
 * anchored on the latest admitted real sample. Returns whether the batch is
 * usable; any sample the batch cannot admit invalidates it.
 */
private fun ViewerCanvas.preparePredictedInputBatch(): Boolean {
  predictionRequestCount += 1L
  predictedInputBatch.clear()
  val predictedEvent = motionEventPredictor.value.predict() ?: return false
  try {
    val pointerIndex = predictedEvent.findPointerIndex(activePointerId)
    if (predictedEvent.actionMasked != MotionEvent.ACTION_MOVE ||
      pointerIndex < 0 ||
      predictedEvent.getToolType(pointerIndex) != activeToolType
    ) {
      return false
    }
    predictedInputBatch.begin(realSampleAdmission)
    for (historyPosition in 0 until predictedEvent.historySize) {
      if (!admitPredictedSample(predictedEvent, pointerIndex, historyPosition)) return false
    }
    admitPredictedSample(
      predictedEvent,
      pointerIndex,
      InkMotionEventSamples.CURRENT_SAMPLE_POSITION,
    )
    return predictedInputBatch.isUsable
  } finally {
    predictedEvent.recycle()
  }
}

/** The engine clock for prediction replacement, never behind the latest real sample. */
private fun ViewerCanvas.predictionCurrentTimeMillis(): Double = max(
  SystemClock.uptimeMillis().toDouble(),
  realSampleAdmission.timeMillis,
)

private fun ViewerCanvas.reportPredictionCounters() {
  if (!InkPerfetto.isEnabled) return
  InkPerfetto.counter("InkSign prediction requests", predictionRequestCount)
  InkPerfetto.counter("InkSign prediction frames", predictionFrameCount)
  InkPerfetto.counter("InkSign prediction suppressed", predictionSuppressedCount)
  InkPerfetto.counter("InkSign prediction duration ns", predictionDurationNanos)
}

private fun ViewerCanvas.reportPredictionDiagnostics(frame: InkStrokeFrame) {
  if (!InkPerfetto.isEnabled) return
  val diagnostics = frame.diagnostics
  InkPerfetto.counter("InkSign queued real input count", diagnostics.queuedRealInputCount)
  InkPerfetto.counter("InkSign processed real input count", diagnostics.processedRealInputCount)
  InkPerfetto.counter("InkSign queued predicted input count", diagnostics.queuedPredictedInputCount)
  InkPerfetto.counter("InkSign processed predicted input count", diagnostics.processedPredictedInputCount)
  InkPerfetto.counter("InkSign stable modeled input count", diagnostics.stableModeledInputCount)
  InkPerfetto.counter("InkSign real modeled input count", diagnostics.realModeledInputCount)
  InkPerfetto.counter("InkSign full modeled input count", diagnostics.fullModeledInputCount)
  InkPerfetto.counter("InkSign real moving speed", diagnostics.realMovingSpeed.toLong())
  InkPerfetto.counter("InkSign real normalized speed x1000",
    (diagnostics.realNormalizedSpeed * 1000.0).toLong())
  InkPerfetto.counter("InkSign predicted normalized speed x1000",
    (diagnostics.predictedNormalizedSpeed * 1000.0).toLong())
  InkPerfetto.counter("InkSign prediction suppression reason",
    diagnostics.suppressionReason.toLong())
  InkPerfetto.counter("InkSign input age us",
    (diagnostics.inputAgeAtReplacement * 1_000_000.0).toLong())
  InkPerfetto.counter("InkSign platform lead us",
    (diagnostics.platformPredictionTemporalLead * 1_000_000.0).toLong())
  InkPerfetto.counter("InkSign modeled lead us",
    (diagnostics.modeledPredictionTemporalLead * 1_000_000.0).toLong())
  InkPerfetto.counter("InkSign rendered lead us",
    (diagnostics.renderedPredictionTemporalLead * 1_000_000.0).toLong())
  InkPerfetto.counter("InkSign platform longitudinal lead um",
    (diagnostics.platformPredictionLongitudinalLead * 1_000_000.0).toLong())
  InkPerfetto.counter("InkSign modeled longitudinal lead um",
    (diagnostics.modeledPredictionLongitudinalLead * 1_000_000.0).toLong())
  InkPerfetto.counter("InkSign rendered longitudinal lead um",
    (diagnostics.renderedPredictionLongitudinalLead * 1_000_000.0).toLong())
  InkPerfetto.counter("InkSign platform lateral error um",
    (diagnostics.platformPredictionLateralError * 1_000_000.0).toLong())
  InkPerfetto.counter("InkSign modeled lateral error um",
    (diagnostics.modeledPredictionLateralError * 1_000_000.0).toLong())
  InkPerfetto.counter("InkSign rendered lateral error um",
    (diagnostics.renderedPredictionLateralError * 1_000_000.0).toLong())
  InkPerfetto.counter("InkSign C++ model duration ns", diagnostics.modelDurationNanos)
  InkPerfetto.counter("InkSign C++ geometry duration ns", diagnostics.geometryDurationNanos)
  InkPerfetto.counter("InkSign direction valid",
    if (diagnostics.validityFlags and (1 shl 7) != 0) 1L else 0L)
}

private fun ViewerCanvas.admitPredictedSample(
  event: MotionEvent,
  pointerIndex: Int,
  historyPosition: Int,
): Boolean {
  val admitted = InkMotionEventSamples.withMotionSample(
    event, pointerIndex, historyPosition,
  ) {
      x, y, eventTime, samplePressure, sampleTilt, sampleOrientation ->
    documentController.mapPagePoint(x, y, mappedPagePoint) &&
      predictedInputBatch.admit(
        mappedPagePoint.x,
        mappedPagePoint.y,
        eventTime,
        stylusSampleFrame.pressure(samplePressure),
        stylusSampleFrame.tilt(sampleTilt),
        stylusSampleFrame.orientation(sampleOrientation),
      )
  }
  if (!admitted) predictedInputBatch.invalidate()
  return admitted
}

internal fun ViewerCanvas.stopPrediction(): Boolean {
  val wasVisible = frontBufferComposition.frontBufferBounds().prediction != null
  frontBufferComposition.clearPrediction()
  return wasVisible
}
