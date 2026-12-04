package com.margelo.nitro.inksignpdf

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class RealSampleAdmissionTest {
  @Test
  fun subMillisecondHighRateSamplesStayDistinctAndMonotonic() {
    val admission = begun(time = 1_000.0)
    val period = 1_000.0 / 480.0
    var previous = 1_000.0
    for (index in 1..8) {
      val time = 1_000.0 + index * period
      val admitted = admission.move(x = 10.0, y = 10.0, time = time)
      assertEquals(time, admitted, 0.0)
      assertTrue(admitted > previous)
      previous = admitted
    }
  }

  @Test
  fun repeatedMoveIsDroppedAndLaterMovesStillAdmit() {
    val admission = begun(time = 1_000.0)
    assertEquals(1_004.0, admission.move(x = 11.0, y = 10.0, time = 1_004.0), 0.0)
    assertTrue(admission.move(x = 11.0, y = 10.0, time = 1_004.0).isNaN())
    assertEquals(1_008.0, admission.move(x = 12.0, y = 10.0, time = 1_008.0), 0.0)
  }

  @Test
  fun moveRepeatingTheDownSampleIsDropped() {
    val admission = begun(time = 1_000.0)
    assertTrue(admission.move(x = 10.0, y = 10.0, time = 1_000.0).isNaN())
  }

  @Test
  fun sameTimeMoveWithChangedValuesIsAdmitted() {
    val admission = begun(time = 1_000.0)
    assertEquals(1_000.0, admission.move(x = 10.5, y = 10.0, time = 1_000.0), 0.0)
  }

  @Test
  fun outOfOrderHistoricalMoveIsDroppedWithoutBlockingLaterMoves() {
    val admission = begun(time = 1_000.0)
    assertEquals(1_006.0, admission.move(x = 11.0, y = 10.0, time = 1_006.0), 0.0)
    assertTrue(admission.move(x = 12.0, y = 10.0, time = 1_005.0).isNaN())
    assertEquals(1_009.0, admission.move(x = 13.0, y = 10.0, time = 1_009.0), 0.0)
  }

  @Test
  fun terminalSampleMatchingTheLastMoveIsAdmitted() {
    val admission = begun(time = 1_000.0)
    admission.move(x = 11.0, y = 10.0, time = 1_004.0)
    val admitted = admission.admit(11.0, 10.0, 1_004.0, PRESSURE, TILT, ORIENTATION, terminal = true)
    assertEquals(1_004.0, admitted, 0.0)
  }

  @Test
  fun olderTerminalSampleIsClampedToTheLastAdmittedTime() {
    val admission = begun(time = 1_000.0)
    admission.move(x = 11.0, y = 10.0, time = 1_004.0)
    val admitted = admission.admit(12.0, 10.0, 1_003.0, PRESSURE, TILT, ORIENTATION, terminal = true)
    assertEquals(1_004.0, admitted, 0.0)
  }

  private fun begun(time: Double) = RealSampleAdmission().apply {
    begin(10.0, 10.0, time, PRESSURE, TILT, ORIENTATION)
  }

  private fun RealSampleAdmission.move(x: Double, y: Double, time: Double): Double =
    admit(x, y, time, PRESSURE, TILT, ORIENTATION, terminal = false)

  private companion object {
    const val PRESSURE = 0.5
    const val TILT = -1.0
    const val ORIENTATION = -1.0
  }
}
