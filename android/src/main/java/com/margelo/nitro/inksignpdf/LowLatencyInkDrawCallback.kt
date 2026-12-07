package com.margelo.nitro.inksignpdf

import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Matrix
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RenderNode
import android.os.Handler
import android.os.Looper
import androidx.graphics.lowlatency.CanvasFrontBufferedRenderer
import androidx.graphics.surface.SurfaceControlCompat
import java.util.ArrayDeque
import java.util.concurrent.atomic.AtomicLong
import java.util.concurrent.atomic.AtomicReference
import kotlin.math.roundToInt

private sealed interface LowLatencyInkMultiBufferCompletion {
  data class Final(val token: LowLatencyInkRenderToken?, val drawn: Boolean) :
    LowLatencyInkMultiBufferCompletion
  data class Clear(val generation: Long) : LowLatencyInkMultiBufferCompletion
}

private class LowLatencyInkMultiBufferCompletionQueue {
  private val lock = Any()
  private val entries = ArrayDeque<LowLatencyInkMultiBufferCompletion>()

  fun append(entry: LowLatencyInkMultiBufferCompletion) = synchronized(lock) {
    entries.addLast(entry)
  }

  fun removeFirst(): LowLatencyInkMultiBufferCompletion? = synchronized(lock) {
    if (entries.isEmpty()) null else entries.removeFirst()
  }
}

/**
 * Worker-side modified-region callback. The offscreen RenderNode, scratch Path, and matrix values
 * are worker-owned; only immutable request data crosses the AndroidX callback boundary.
 */
internal class LowLatencyInkDrawCallback(
  private val currentGeneration: AtomicLong,
  private val lastConsumedSequence: AtomicLong,
  private val payloads: LowLatencyInkPayloadMailbox,
  private val acknowledgeOnUi: (LowLatencyInkPresentationAcknowledgement) -> Unit = {},
  private val mainHandler: Handler = Handler(Looper.getMainLooper()),
  private val finalSnapshotFor: (LowLatencyInkRenderToken) -> LowLatencyInkFinalSnapshot? = { null },
  private val beforeDiagnosticsPublish: () -> Unit = {},
  private val onMultiBufferedLayerPrepared: (Long, Long, Boolean) -> Unit = { _, _, _ -> },
) : CanvasFrontBufferedRenderer.Callback<LowLatencyInkRenderToken> {
  private val diagnosticsSnapshot = AtomicReference(LowLatencyInkDrawDiagnostics())
  private val sourcePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
    style = Paint.Style.FILL
    isDither = true
  }
  private val predictionPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
    style = Paint.Style.FILL
    isDither = true
    blendMode = android.graphics.BlendMode.DST_OVER
  }
  private val replacementPaint = Paint().apply { blendMode = android.graphics.BlendMode.SRC }
  private val pageMatrix = Matrix()
  private val pageMatrixValues = FloatArray(9).apply { this[8] = 1f }
  private val scratchPath = Path()
  private var offscreenFrameBuffer: RenderNode? = null
  private var offscreenWidth = 0
  private var offscreenHeight = 0
  private var workerStateGeneration = Long.MIN_VALUE
  private var resetCount = 0L
  private var staleRequestCount = 0L
  private var callbackCount = 0L
  private var drawingCallbackCount = 0L
  private var staleCallbackCount = 0L
  private var renderedRegionCount = 0L
  private var submitToCallbackStartDurationNanos = 0L
  private var offscreenRecordingDurationNanos = 0L
  private var replacementDurationNanos = 0L
  private var finalSnapshotDrawCount = 0L
  @Volatile private var committedFinalToken: LowLatencyInkRenderToken? = null
  private val completions = LowLatencyInkCompletionQueue()
  private val multiBufferCompletions = LowLatencyInkMultiBufferCompletionQueue()

  // Matrix rows are [scaleX, skewX, transX, skewY, scaleY, transY]; PageTransform
  // maps x' = a·x + c·y + tx and y' = b·x + d·y + ty.
  private fun setPageMatrix(transform: PageTransform) {
    pageMatrixValues[0] = transform.a.toFloat()
    pageMatrixValues[1] = transform.c.toFloat()
    pageMatrixValues[2] = transform.tx.toFloat()
    pageMatrixValues[3] = transform.b.toFloat()
    pageMatrixValues[4] = transform.d.toFloat()
    pageMatrixValues[5] = transform.ty.toFloat()
    pageMatrix.setValues(pageMatrixValues)
  }

  private fun withPredictionAlpha(color: Int): Int {
    val alpha = ((color ushr 24) * PREDICTION_ALPHA_FACTOR).roundToInt().coerceIn(0, 255)
    return (alpha shl 24) or (color and 0x00FFFFFF)
  }

  private fun drawRequestPaths(canvas: Canvas, request: LowLatencyInkDrawRequest) {
    val compositePredictionBehindReal =
      request.predictionPresentation == LowLatencyInkPredictionPresentation.BEHIND_REAL
    for (drawPath in request.paths) {
      if (compositePredictionBehindReal && drawPath.role == LowLatencyInkPathRole.PREDICTION) {
        predictionPaint.color = withPredictionAlpha(drawPath.color)
        drawPath.data.fillPath(scratchPath)
        canvas.drawPath(scratchPath, predictionPaint)
      } else {
        sourcePaint.color = drawPath.color
        drawPath.data.fillPath(scratchPath)
        canvas.drawPath(scratchPath, sourcePaint)
      }
    }
  }

  fun installFinalSnapshot(token: LowLatencyInkRenderToken) {
    committedFinalToken = token
  }

  fun clearFinalSnapshot() {
    committedFinalToken = null
  }

  fun enqueueFinalClear(generation: Long) {
    multiBufferCompletions.append(LowLatencyInkMultiBufferCompletion.Clear(generation))
  }

  override fun onDrawFrontBufferedLayer(
    canvas: Canvas,
    bufferWidth: Int,
    bufferHeight: Int,
    param: LowLatencyInkRenderToken,
  ) {
    callbackCount += 1L
    InkPerfetto.counter("InkSign front-buffer callback received", callbackCount)
    InkPerfetto.instantMarker("InkSign/front-buffer callback received")
    val callbackStart = InkPerfetto.nowNanos()
    var requestParam: LowLatencyInkDrawRequest? = null
    var completion: LowLatencyInkPresentationAcknowledgement? = null
    try {
      requestParam = payloads.resolve(param)
      if (requestParam == null) {
        staleRequestCount += 1L
        staleCallbackCount += 1L
        InkPerfetto.counter("InkSign front-buffer callback stale", staleCallbackCount)
        InkPerfetto.instantMarker("InkSign/front-buffer callback missing payload")
        return
      }
      val request = requestParam
      if (request.submitRequestedAtNanos > 0L) {
        submitToCallbackStartDurationNanos +=
          (callbackStart - request.submitRequestedAtNanos).coerceAtLeast(0L)
      }
      if (request.generation != currentGeneration.get() ||
        request.sequence <= lastConsumedSequence.get()
      ) {
        staleRequestCount += 1L
        staleCallbackCount += 1L
        InkPerfetto.counter("InkSign front-buffer callback stale", staleCallbackCount)
        InkPerfetto.instantMarker("InkSign/front-buffer callback stale")
        return
      }
      lastConsumedSequence.set(request.sequence)
      if (request.dirtyRegion.isEmpty && !request.reset) return
      workerStateGeneration = request.generation
      drawingCallbackCount += 1L
      InkPerfetto.instantMarker("InkSign/front-buffer callback drawing")
      InkPerfetto.counter("InkSign front-buffer callback drawing", drawingCallbackCount)
      require(request.bufferWidth == bufferWidth && request.bufferHeight == bufferHeight)
      ensureOffscreenFrameBuffer(bufferWidth, bufferHeight)

      val offscreen = checkNotNull(offscreenFrameBuffer)
      val recordingStart = InkPerfetto.nowNanos()
      val offscreenCanvas = offscreen.beginRecording(bufferWidth, bufferHeight)
      try {
        offscreenCanvas.save()
        offscreenCanvas.clipRect(
          request.dirtyRegion.left.toFloat(),
          request.dirtyRegion.top.toFloat(),
          request.dirtyRegion.right.toFloat(),
          request.dirtyRegion.bottom.toFloat(),
        )
        offscreenCanvas.drawColor(Color.TRANSPARENT, android.graphics.BlendMode.CLEAR)
        setPageMatrix(request.pageToView)
        offscreenCanvas.concat(pageMatrix)
        drawRequestPaths(offscreenCanvas, request)
        offscreenCanvas.restore()
      } finally {
        offscreen.endRecording()
        offscreenRecordingDurationNanos +=
          (InkPerfetto.nowNanos() - recordingStart).coerceAtLeast(0L)
      }

      val replacementStart = InkPerfetto.nowNanos()
      canvas.save()
      canvas.clipRect(
        request.dirtyRegion.left.toFloat(),
        request.dirtyRegion.top.toFloat(),
        request.dirtyRegion.right.toFloat(),
        request.dirtyRegion.bottom.toFloat(),
      )
      // The SRC compositing layer replaces transparent pixels too, so obsolete tail and
      // prediction pixels are removed atomically with the redraw in this clip.
      if (canvas.isHardwareAccelerated) {
        canvas.drawRenderNode(offscreen)
      } else {
        // Instrumented bitmap tests use a software Canvas. AndroidX supplies a hardware Canvas in
        // production, but replay the same request paths here so the replacement contract remains
        // testable without asking software rendering to execute a RenderNode display list.
        canvas.drawColor(Color.TRANSPARENT, android.graphics.BlendMode.CLEAR)
        canvas.concat(pageMatrix)
        drawRequestPaths(canvas, request)
      }
      canvas.restore()
      replacementDurationNanos +=
        (InkPerfetto.nowNanos() - replacementStart).coerceAtLeast(0L)
      InkPerfetto.counter("InkSign front-buffer callback real paths", request.realPathCount)
      InkPerfetto.counter(
        "InkSign front-buffer callback prediction paths",
        request.predictionPathCount,
      )
      InkPerfetto.counter(
        "InkSign front-buffer callback has prediction",
        if (request.predictionPathCount > 0) 1 else 0,
      )
      renderedRegionCount += 1L
      InkPerfetto.counter("InkSign front-buffer rendered regions", renderedRegionCount)
      InkPerfetto.instantMarker("InkSign/front-buffer rendered region")
      if (request.reset) resetCount += 1L
      completion = LowLatencyInkPresentationAcknowledgement(
        generation = request.generation,
        sequence = request.sequence,
      )
    } finally {
      requestParam?.let { payloads.complete(param) }
      completions.append(completion)
      InkPerfetto.endAsyncUpdate(requestParam?.sequence ?: param.sequence)
      publishDiagnostics()
    }
  }

  override fun onFrontBufferedLayerRenderComplete(
    frontBufferedLayerSurfaceControl: SurfaceControlCompat,
    transaction: SurfaceControlCompat.Transaction,
  ) {
    completeFrontBufferedLayer()
  }

  internal fun completeFrontBufferedLayerForTest() {
    completeFrontBufferedLayer()
  }

  private fun completeFrontBufferedLayer() {
    val acknowledgement = completions.removeFirst() ?: return
    mainHandler.post { acknowledgeOnUi(acknowledgement) }
  }

  override fun onDrawMultiBufferedLayer(
    canvas: Canvas,
    bufferWidth: Int,
    bufferHeight: Int,
    params: Collection<LowLatencyInkRenderToken>,
  ) {
    val token = committedFinalToken
    var drawn = false
    try {
      val snapshot = token?.let(finalSnapshotFor)
      if (snapshot == null) {
        staleCallbackCount += 1L
      } else {
        require(snapshot.generation == token.generation && snapshot.sequence == token.sequence)
        require(snapshot.bufferWidth == bufferWidth && snapshot.bufferHeight == bufferHeight)
        setPageMatrix(snapshot.pageToView)
        sourcePaint.color = snapshot.color
        canvas.concat(pageMatrix)
        snapshot.paths.forEach { path ->
          sourcePaint.color = path.color
          path.fillPath(scratchPath)
          canvas.drawPath(scratchPath, sourcePaint)
        }
        finalSnapshotDrawCount += 1L
        drawn = true
        InkPerfetto.counter("InkSign final multi-buffer snapshots drawn", finalSnapshotDrawCount)
      }
    } finally {
      multiBufferCompletions.append(
        LowLatencyInkMultiBufferCompletion.Final(token, drawn),
      )
      publishDiagnostics()
    }
  }

  override fun onMultiBufferedLayerRenderComplete(
    frontBufferedLayerSurfaceControl: SurfaceControlCompat,
    multiBufferedLayerSurfaceControl: SurfaceControlCompat,
    transaction: SurfaceControlCompat.Transaction,
  ) {
    completeMultiBufferedLayer()
  }

  internal fun completeMultiBufferedLayerForTest() {
    completeMultiBufferedLayer()
  }

  private fun completeMultiBufferedLayer() {
    when (val completion = multiBufferCompletions.removeFirst()) {
      is LowLatencyInkMultiBufferCompletion.Final -> {
        completion.token?.let { token ->
          onMultiBufferedLayerPrepared(token.generation, token.sequence, completion.drawn)
        } ?: run { staleCallbackCount += 1L }
      }
      is LowLatencyInkMultiBufferCompletion.Clear -> {
        if (completion.generation == workerStateGeneration) {
          clearWorkerState()
        } else {
          staleCallbackCount += 1L
        }
      }
      null -> staleCallbackCount += 1L
    }
    publishDiagnostics()
  }

  fun diagnostics(): LowLatencyInkDrawDiagnostics = diagnosticsSnapshot.get()

  private fun publishDiagnostics() {
    beforeDiagnosticsPublish()
    diagnosticsSnapshot.set(LowLatencyInkDrawDiagnostics(
      resetCount = resetCount,
      staleRequestCount = staleRequestCount,
      callbackCount = callbackCount,
      drawingCallbackCount = drawingCallbackCount,
      staleCallbackCount = staleCallbackCount,
      renderedRegionCount = renderedRegionCount,
      submitToCallbackStartDurationNanos = submitToCallbackStartDurationNanos,
      offscreenRecordingDurationNanos = offscreenRecordingDurationNanos,
      replacementDurationNanos = replacementDurationNanos,
      finalMultiBufferSnapshotDrawCount = finalSnapshotDrawCount,
      workerOffscreenPresent = offscreenFrameBuffer != null,
    ))
  }

  private fun clearWorkerState() {
    workerStateGeneration = Long.MIN_VALUE
    scratchPath.rewind()
    offscreenFrameBuffer?.discardDisplayList()
    offscreenFrameBuffer = null
    offscreenWidth = 0
    offscreenHeight = 0
    committedFinalToken = null
    publishDiagnostics()
  }

  private fun ensureOffscreenFrameBuffer(width: Int, height: Int) {
    if (offscreenFrameBuffer != null && offscreenWidth == width && offscreenHeight == height) return
    offscreenFrameBuffer?.discardDisplayList()
    offscreenFrameBuffer = RenderNode("LowLatencyInkPresenter-OffScreen").apply {
      setPosition(0, 0, width, height)
      setHasOverlappingRendering(true)
      setUseCompositingLayer(true, replacementPaint)
    }
    offscreenWidth = width
    offscreenHeight = height
  }

  companion object {
    internal const val PREDICTION_ALPHA_FACTOR = 0.45f
  }
}
