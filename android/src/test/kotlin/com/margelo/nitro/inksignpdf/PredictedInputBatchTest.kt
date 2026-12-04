package com.margelo.nitro.inksignpdf

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class PredictedInputBatchTest {
  @Test
  fun admitKeepsSamplesWithinHorizon() {
    val batch = PredictedInputBatch()
    batch.begin(anchor(0.0, 0.0, 100.0, 0.5, 0.2, 0.4))
    assertTrue(batch.admit(4.0, 2.0, 104.0, 0.5, 0.2, 0.4))
    assertTrue(batch.admit(10.0, 5.0, 110.0, 0.6, 0.3, 0.5))
    assertEquals(2, batch.count)
    batch.buffer.rewind()
    assertEquals(4.0, batch.buffer.getDouble(), 1e-9)
    assertEquals(2.0, batch.buffer.getDouble(), 1e-9)
    assertEquals(104.0, batch.buffer.getDouble(), 1e-9)
  }

  @Test
  fun admitInterpolatesSingleSampleBeyondHorizon() {
    val batch = PredictedInputBatch()
    batch.begin(anchor(10.0, 20.0, 100.0, 0.2, -1.0, 0.0))
    assertTrue(batch.admit(34.0, 68.0, 124.0, 0.8, 0.5, 1.0))
    assertEquals(1, batch.count)
    batch.buffer.rewind()
    assertEquals(20.0, batch.buffer.getDouble(), 1e-9)
    assertEquals(40.0, batch.buffer.getDouble(), 1e-9)
    assertEquals(110.0, batch.buffer.getDouble(), 1e-9)
    assertEquals(0.2 + 0.6 * (10.0 / 24.0), batch.buffer.getDouble(), 1e-9)
    assertEquals(-1.0, batch.buffer.getDouble(), 1e-9)
  }

  @Test
  fun admitDropsExtraSamplesPastInterpolatedBoundary() {
    val batch = PredictedInputBatch()
    batch.begin(anchor(0.0, 0.0, 100.0, 0.5, 0.2, 0.4))
    assertTrue(batch.admit(6.0, 0.0, 106.0, 0.5, 0.2, 0.4))
    assertTrue(batch.admit(14.0, 8.0, 114.0, 0.5, 0.2, 0.4))
    assertTrue(batch.admit(22.0, 16.0, 122.0, 0.5, 0.2, 0.4))
    assertEquals(2, batch.count)
    batch.buffer.position(6 * Double.SIZE_BYTES)
    assertEquals(10.0, batch.buffer.getDouble(), 1e-9)
    assertEquals(4.0, batch.buffer.getDouble(), 1e-9)
    assertEquals(110.0, batch.buffer.getDouble(), 1e-9)
  }

  @Test
  fun admitRejectsNonIncreasingTime() {
    val batch = PredictedInputBatch()
    batch.begin(anchor(0.0, 0.0, 100.0, 0.5, 0.2, 0.4))
    assertFalse(batch.admit(1.0, 1.0, 100.0, 0.5, 0.2, 0.4))
    assertFalse(batch.admit(1.0, 1.0, 99.0, 0.5, 0.2, 0.4))
    assertEquals(0, batch.count)
  }

  @Test
  fun sampleExactlyOnHorizonEndsBatchWithoutDuplicateTime() {
    val batch = PredictedInputBatch()
    batch.begin(anchor(0.0, 0.0, 100.0, 0.5, 0.2, 0.4))
    assertTrue(batch.admit(5.0, 0.0, 105.0, 0.5, 0.2, 0.4))
    assertTrue(batch.admit(10.0, 0.0, 110.0, 0.5, 0.2, 0.4))
    assertTrue(batch.admit(20.0, 0.0, 120.0, 0.5, 0.2, 0.4))
    assertEquals(2, batch.count)
    assertTrue(batch.isUsable)
    batch.buffer.position(6 * Double.SIZE_BYTES + 2 * Double.SIZE_BYTES)
    assertEquals(110.0, batch.buffer.getDouble(), 1e-9)
  }

  @Test
  fun rejectedSampleInvalidatesWholeBatch() {
    val batch = PredictedInputBatch()
    batch.begin(anchor(0.0, 0.0, 100.0, 0.5, 0.2, 0.4))
    assertTrue(batch.admit(4.0, 2.0, 104.0, 0.5, 0.2, 0.4))
    assertFalse(batch.admit(Double.NaN, 2.0, 106.0, 0.5, 0.2, 0.4))
    assertFalse(batch.isUsable)
    assertEquals(0, batch.count)
    assertFalse(batch.admit(6.0, 2.0, 108.0, 0.5, 0.2, 0.4))
  }

  @Test
  fun unbegunOrEmptyBatchIsNotUsable() {
    val batch = PredictedInputBatch()
    assertFalse(batch.isUsable)
    batch.begin(anchor(0.0, 0.0, 100.0, 0.5, 0.2, 0.4))
    assertFalse(batch.isUsable)
    assertTrue(batch.admit(1.0, 0.0, 101.0, 0.5, 0.2, 0.4))
    assertTrue(batch.isUsable)
    batch.invalidate()
    assertFalse(batch.isUsable)
  }

  private fun anchor(
    x: Double, y: Double, timeMillis: Double,
    pressure: Double, tilt: Double, orientation: Double,
  ) = RealSampleAdmission().apply { begin(x, y, timeMillis, pressure, tilt, orientation) }
}
