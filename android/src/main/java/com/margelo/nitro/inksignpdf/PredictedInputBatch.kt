package com.margelo.nitro.inksignpdf

import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * Reusable packed page-space inputs for one replaceable prediction batch. The
 * batch owns prediction admission: it is anchored on the latest admitted real
 * sample, accepts only strictly later finite samples, clips the batch at the
 * prediction horizon, and decides whether the result may reach native.
 */
internal class PredictedInputBatch {
  internal val buffer: ByteBuffer = ByteBuffer.allocateDirect(
    MAX_INPUTS * DOUBLES_PER_INPUT * Double.SIZE_BYTES,
  ).order(ByteOrder.nativeOrder())
  internal var count: Int = 0
    private set
  private var prevX: Double = 0.0
  private var prevY: Double = 0.0
  private var prevTimeMillis: Double = 0.0
  private var prevPressure: Double = -1.0
  private var prevTilt: Double = -1.0
  private var prevOrientation: Double = -1.0
  private var horizonEndMillis: Double = 0.0
  private var horizonReached: Boolean = false
  private var valid: Boolean = false

  /** Only a valid, non-empty batch is sent to native prediction. */
  internal val isUsable: Boolean get() = valid && count > 0

  /** Empties the batch; it stays unusable until the next [begin]. */
  internal fun clear() {
    count = 0
    buffer.clear()
    horizonReached = false
    valid = false
  }

  /** Starts a batch anchored on the latest admitted real sample. */
  internal fun begin(
    anchor: RealSampleAdmission,
    maxHorizonMillis: Double = MAX_HORIZON_MILLIS,
  ) {
    clear()
    valid = true
    recordPrev(
      anchor.x, anchor.y, anchor.timeMillis,
      anchor.pressure, anchor.tilt, anchor.orientation,
    )
    horizonEndMillis = anchor.timeMillis + maxHorizonMillis
  }

  /** Rejects the whole batch, e.g. when a sample cannot be mapped to the page. */
  internal fun invalidate() {
    clear()
  }

  /**
   * Admits one predicted sample. Samples past the horizon are clipped to it
   * (once) and later ones ignored. A non-finite or non-increasing sample, or
   * one beyond capacity, invalidates the whole batch and returns false.
   */
  internal fun admit(
    x: Double,
    y: Double,
    timeMillis: Double,
    pressure: Double,
    tilt: Double,
    orientation: Double,
  ): Boolean {
    if (!valid) return false
    if (timeMillis <= prevTimeMillis ||
      !x.isFinite() || !y.isFinite() || !timeMillis.isFinite() ||
      !pressure.isFinite() || !tilt.isFinite() || !orientation.isFinite()
    ) {
      invalidate()
      return false
    }
    if (horizonReached) return true
    if (count >= MAX_INPUTS) {
      invalidate()
      return false
    }
    if (timeMillis <= horizonEndMillis) {
      add(x, y, timeMillis, pressure, tilt, orientation)
      recordPrev(x, y, timeMillis, pressure, tilt, orientation)
      // A sample exactly on the horizon ends the batch; clipping a later
      // sample would repeat it with the same time.
      horizonReached = timeMillis == horizonEndMillis
      return true
    }
    val span = timeMillis - prevTimeMillis
    val t = ((horizonEndMillis - prevTimeMillis) / span).coerceIn(0.0, 1.0)
    val capX = prevX + (x - prevX) * t
    val capY = prevY + (y - prevY) * t
    val capPressure = interpolateOptional(prevPressure, pressure, t)
    val capTilt = interpolateOptional(prevTilt, tilt, t)
    val capOrientation = interpolateOptional(prevOrientation, orientation, t)
    add(capX, capY, horizonEndMillis, capPressure, capTilt, capOrientation)
    recordPrev(capX, capY, horizonEndMillis, capPressure, capTilt, capOrientation)
    horizonReached = true
    return true
  }

  private fun recordPrev(
    x: Double,
    y: Double,
    timeMillis: Double,
    pressure: Double,
    tilt: Double,
    orientation: Double,
  ) {
    prevX = x
    prevY = y
    prevTimeMillis = timeMillis
    prevPressure = pressure
    prevTilt = tilt
    prevOrientation = orientation
  }

  private fun interpolateOptional(first: Double, second: Double, t: Double): Double =
    if (first >= 0.0 && second >= 0.0) first + (second - first) * t else -1.0

  private fun add(
    x: Double,
    y: Double,
    timeMillis: Double,
    pressure: Double,
    tilt: Double,
    orientation: Double,
  ) {
    check(count < MAX_INPUTS) { "Predicted input batch is full" }
    buffer.putDouble(x)
    buffer.putDouble(y)
    buffer.putDouble(timeMillis)
    buffer.putDouble(pressure)
    buffer.putDouble(tilt)
    buffer.putDouble(orientation)
    count += 1
  }

  internal companion object {
    const val MAX_INPUTS = 64
    const val MAX_HORIZON_MILLIS = 10.0
    private const val DOUBLES_PER_INPUT = 6
  }
}
