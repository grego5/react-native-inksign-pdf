package com.margelo.nitro.inksignpdf

/**
 * Filters platform samples that the engine would reject as a whole-batch
 * failure: repeated moves and moves older than the last admitted sample.
 * Values are compared after clamping and page mapping, exactly as submitted.
 */
internal class RealSampleAdmission {
  internal var timeMillis = 0.0
    private set
  internal var x = 0.0
    private set
  internal var y = 0.0
    private set
  internal var pressure = 0.0
    private set
  internal var tilt = 0.0
    private set
  internal var orientation = 0.0
    private set

  fun begin(
    x: Double,
    y: Double,
    timeMillis: Double,
    pressure: Double,
    tilt: Double,
    orientation: Double,
  ) {
    record(x, y, timeMillis, pressure, tilt, orientation)
  }

  /**
   * Returns the time to submit for an admitted sample, or NaN when the sample
   * must be dropped. A terminal sample is always admitted, never earlier than
   * the last admitted sample.
   */
  fun admit(
    x: Double,
    y: Double,
    timeMillis: Double,
    pressure: Double,
    tilt: Double,
    orientation: Double,
    terminal: Boolean,
  ): Double {
    val admittedTime = if (terminal) {
      maxOf(timeMillis, this.timeMillis)
    } else {
      if (timeMillis < this.timeMillis) return Double.NaN
      if (timeMillis == this.timeMillis && x == this.x && y == this.y &&
        pressure == this.pressure && tilt == this.tilt && orientation == this.orientation
      ) {
        return Double.NaN
      }
      timeMillis
    }
    record(x, y, admittedTime, pressure, tilt, orientation)
    return admittedTime
  }

  private fun record(
    x: Double,
    y: Double,
    timeMillis: Double,
    pressure: Double,
    tilt: Double,
    orientation: Double,
  ) {
    this.timeMillis = timeMillis
    this.x = x
    this.y = y
    this.pressure = pressure
    this.tilt = tilt
    this.orientation = orientation
  }
}
