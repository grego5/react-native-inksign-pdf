package com.margelo.nitro.inksignpdf

import androidx.annotation.Keep
import com.facebook.jni.HybridData
import com.facebook.proguard.annotations.DoNotStrip
import dalvik.annotation.optimization.FastNative
import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * Kotlin owner for the shared C++ InkEngine.
 *
 * Pen configuration returns the C ABI status. Active mutations use the fused
 * mutation/frame operation so the borrowed native frame is decoded before the
 * next mutation without a second JNI transition. A predicted move also fuses
 * the prediction replacement into that crossing.
 */
@Keep
@DoNotStrip
@Suppress("KotlinJniMissingFunction")
internal class InkEngine {
  private val mHybridData: HybridData = initHybrid()
  private var closed = false
  private var frameBuffer = ByteBuffer.allocateDirect(INITIAL_FRAME_BYTES)
    .order(ByteOrder.nativeOrder())
  private val decodedFrame = InkStrokeFrame()

  @FastNative
  private external fun initHybrid(): HybridData

  @FastNative
  private external fun configurePenNative(
    minWidth: Double,
    maxWidth: Double,
    smoothing: Double,
    logicalDisplayUnitsPerPageUnit: Double,
  ): Int

  @FastNative
  private external fun cancelNative()

  @FastNative
  private external fun copyFrameNative(buffer: ByteBuffer): Int

  @FastNative
  private external fun closeNative()

  @FastNative
  private external fun mutateAndCopyNative(
    operation: Int,
    x: Double,
    y: Double,
    time: Double,
    pressure: Double,
    tilt: Double,
    orientation: Double,
    buffer: ByteBuffer,
  ): Int

  @FastNative
  private external fun mutateBatchAndCopyNative(
    operation: Int,
    inputBuffer: ByteBuffer,
    inputCount: Int,
    buffer: ByteBuffer,
  ): Int

  @FastNative
  private external fun replacePredictedInputsNative(
    inputBuffer: ByteBuffer,
    inputCount: Int,
    currentTime: Double,
    buffer: ByteBuffer,
  ): Int

  @FastNative
  private external fun mutateBatchWithPredictionAndCopyNative(
    realBuffer: ByteBuffer,
    realCount: Int,
    predictedBuffer: ByteBuffer,
    predictedCount: Int,
    currentTime: Double,
    buffer: ByteBuffer,
  ): Int

  @FastNative
  private external fun republishRealContoursAndCopyNative(buffer: ByteBuffer): Int

  internal fun configurePen(
    minWidth: Double,
    maxWidth: Double,
    smoothing: Double,
    logicalDisplayUnitsPerPageUnit: Double,
  ): Int {
    checkOpen()
    return configurePenNative(
      minWidth, maxWidth, smoothing, logicalDisplayUnitsPerPageUnit,
    )
  }

  internal fun beginAndRead(
    x: Double,
    y: Double,
    time: Double,
    pressure: Double = -1.0,
    tilt: Double = -1.0,
    orientation: Double = -1.0,
  ): InkStrokeFrame = mutateAndRead(
    operation = OPERATION_BEGIN,
    x = x,
    y = y,
    time = time,
    pressure = pressure,
    tilt = tilt,
    orientation = orientation,
  )

  internal fun updateAndRead(
    x: Double,
    y: Double,
    time: Double,
    pressure: Double = -1.0,
    tilt: Double = -1.0,
    orientation: Double = -1.0,
  ): InkStrokeFrame = mutateAndRead(
    operation = OPERATION_UPDATE,
    x = x,
    y = y,
    time = time,
    pressure = pressure,
    tilt = tilt,
    orientation = orientation,
  )

  internal fun endAndRead(
    x: Double,
    y: Double,
    time: Double,
    pressure: Double = -1.0,
    tilt: Double = -1.0,
    orientation: Double = -1.0,
  ): InkStrokeFrame = mutateAndRead(
    operation = OPERATION_END,
    x = x,
    y = y,
    time = time,
    pressure = pressure,
    tilt = tilt,
    orientation = orientation,
  )

  internal fun mutateRealBatchAndRead(
    operation: Int,
    batch: RealInputBatch,
  ): InkStrokeFrame {
    checkOpen()
    require(batch.count in 1..RealInputBatch.MAX_INPUTS)
    batch.limitToInputs()
    return readFrame("InkSign/JNI real batch mutate+frame", ::InkStrokeMutationException) {
      mutateBatchAndCopyNative(operation, batch.buffer, batch.count, frameBuffer)
    }
  }

  /**
   * Applies one real Move batch and replaces prediction in one crossing. The
   * frame is PREDICTION when prediction produced contours, otherwise the
   * complete COMMITTED frame; a rejected prediction does not throw.
   */
  internal fun mutateRealBatchWithPredictionAndRead(
    real: RealInputBatch,
    predicted: PredictedInputBatch,
    currentTimeMillis: Double,
  ): InkStrokeFrame {
    checkOpen()
    require(real.count in 1..RealInputBatch.MAX_INPUTS)
    require(predicted.count in 0..PredictedInputBatch.MAX_INPUTS)
    real.limitToInputs()
    predicted.limitToInputs()
    return readFrame(
      "InkSign/JNI real batch + prediction", ::InkStrokeMutationException,
    ) {
      mutateBatchWithPredictionAndCopyNative(
        real.buffer, real.count, predicted.buffer, predicted.count,
        currentTimeMillis, frameBuffer,
      )
    }
  }

  /** Discards any prediction and reads the active stroke's committed frame. */
  internal fun republishRealContoursAndRead(): InkStrokeFrame {
    checkOpen()
    return readFrame("InkSign/JNI republish real contours", ::InkStrokeMutationException) {
      republishRealContoursAndCopyNative(frameBuffer)
    }
  }

  internal fun replacePredictedInputs(
    batch: PredictedInputBatch,
    currentTimeMillis: Double,
  ): InkStrokeFrame {
    checkOpen()
    require(batch.count in 0..PredictedInputBatch.MAX_INPUTS)
    batch.limitToInputs()
    return readFrame("InkSign/JNI replace prediction", ::InkStrokePredictionException) {
      replacePredictedInputsNative(batch.buffer, batch.count, currentTimeMillis, frameBuffer)
    }
  }

  internal fun cancel() {
    checkOpen()
    cancelNative()
  }

  internal fun close() {
    if (closed) return
    closed = true
    closeNative()
    mHybridData.resetNative()
  }

  private fun mutateAndRead(
    operation: Int,
    x: Double,
    y: Double,
    time: Double,
    pressure: Double,
    tilt: Double,
    orientation: Double,
  ): InkStrokeFrame {
    checkOpen()
    return readFrame("InkSign/JNI mutate+frame", ::InkStrokeMutationException) {
      mutateAndCopyNative(operation, x, y, time, pressure, tilt, orientation, frameBuffer)
    }
  }

  /**
   * Runs [mutate] once, then decodes the borrowed native frame, growing the
   * frame buffer and re-copying when the frame does not fit.
   */
  private inline fun readFrame(
    traceName: String,
    mutationFailure: (Int) -> RuntimeException,
    mutate: () -> Int,
  ): InkStrokeFrame = InkPerfetto.section(traceName) {
    var result = mutate()
    while (result > COPY_SUCCESS) {
      frameBuffer = ByteBuffer.allocateDirect(nextFrameBufferCapacity(result))
        .order(ByteOrder.nativeOrder())
      result = copyFrameNative(frameBuffer)
    }
    when {
      result == COPY_SUCCESS -> InkPerfetto.section("InkSign/frame decode") {
        // Diagnostics beyond suppression are only reported to traces.
        InkStrokeFrameCodec.decode(frameBuffer, decodedFrame, InkPerfetto.isEnabled)
      }
      result <= MUTATION_ERROR_BASE -> throw mutationFailure(MUTATION_ERROR_BASE - result)
      else -> throw InkEngineException(-result)
    }
  }

  private fun RealInputBatch.limitToInputs() {
    buffer.position(0)
    buffer.limit(count * REAL_INPUT_DOUBLES * Double.SIZE_BYTES)
  }

  private fun PredictedInputBatch.limitToInputs() {
    buffer.position(0)
    buffer.limit(count * PREDICTED_INPUT_DOUBLES * Double.SIZE_BYTES)
  }

  private fun checkOpen() {
    check(!closed) { "InkEngine is closed" }
  }

  private fun nextFrameBufferCapacity(required: Int): Int {
    var capacity = frameBuffer.capacity().coerceAtLeast(1)
    while (capacity < required) {
      if (capacity > Int.MAX_VALUE / 2) return required
      capacity *= 2
    }
    return capacity
  }

  companion object {
    private const val INITIAL_FRAME_BYTES = 128
    private const val COPY_SUCCESS = 0
    private const val MUTATION_ERROR_BASE = -1000
    private const val OPERATION_BEGIN = 0
    private const val OPERATION_UPDATE = 1
    private const val OPERATION_END = 2
    private const val PREDICTED_INPUT_DOUBLES = 6
    private const val REAL_INPUT_DOUBLES = 6

    const val STATUS_OK = 0
    const val STATUS_NOT_IN_PROGRESS = 2
    const val BATCH_OPERATION_UPDATE = 1
    const val BATCH_OPERATION_END = 2
  }
}

internal class InkEngineException(
  val status: Int,
) : IllegalStateException("InkEngine frame copy failed with status $status")

internal class InkStrokeMutationException(
  val status: Int,
) : IllegalStateException("InkEngine mutation failed with status $status")

internal class InkStrokePredictionException(
  val status: Int,
) : IllegalStateException("InkEngine prediction replacement failed with status $status")
