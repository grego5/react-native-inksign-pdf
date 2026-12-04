package com.margelo.nitro.inksignpdf

import java.nio.ByteBuffer
import java.nio.ByteOrder
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertSame
import org.junit.Assert.assertThrows
import org.junit.Test

class InkStrokeFrameCodecTest {
  @Test
  fun invalidContourOffsetsFailDuringDecode() {
    assertThrows(IllegalArgumentException::class.java) {
      InkStrokeFrameCodec.decode(frame(contours = listOf(square()), recordStart = 1))
    }
  }

  @Test
  fun invalidContourRangeFailsDuringDecode() {
    assertThrows(IllegalArgumentException::class.java) {
      InkStrokeFrameCodec.decode(frame(contours = listOf(square()), recordCountDelta = 1))
    }
  }

  @Test
  fun negativeCountsFailDuringDecode() {
    assertThrows(IllegalArgumentException::class.java) {
      InkStrokeFrameCodec.decode(frame(segmentCountOverride = -1L))
    }
  }

  @Test
  fun reversedSourceRangesFailDuringDecode() {
    assertThrows(IllegalArgumentException::class.java) {
      InkStrokeFrameCodec.decode(
        frame(contours = listOf(square()), sourceStart = 2L, sourceEnd = 1L),
      )
    }
  }

  @Test
  fun truncatedCubicPayloadFailsDuringDecode() {
    assertThrows(IllegalArgumentException::class.java) {
      InkStrokeFrameCodec.decode(frame(contours = listOf(square()), truncatePayload = true))
    }
  }

  @Test
  fun nonFiniteCubicCoordinatesFailDuringDecode() {
    assertThrows(IllegalArgumentException::class.java) {
      InkStrokeFrameCodec.decode(frame(contours = listOf(square(firstX = Float.NaN))))
    }
  }

  @Test
  fun discontinuousContoursFailDuringDecode() {
    val broken = square().toMutableList().also { it[1] = it[1].copyOf().also { s -> s[0] += 1f } }
    assertThrows(IllegalArgumentException::class.java) {
      InkStrokeFrameCodec.decode(frame(contours = listOf(broken)))
    }
  }

  @Test
  fun reusableTargetReplacesPreviousContents() {
    val target = InkStrokeFrame()
    val first = InkStrokeFrameCodec.decode(frame(contours = listOf(square())), target)
    assertSame(target, first)
    assertEquals(1, target.contours.size)
    assertEquals(6, target.contours.single().commandCount)

    InkStrokeFrameCodec.decode(frame(), target)
    assertEquals(0, target.contours.size)
  }

  @Test
  fun fusedMoveFramesAlternateTypesInOneReusableTarget() {
    val target = InkStrokeFrame()
    InkStrokeFrameCodec.decode(
      frame(type = InkStrokeFrameCodec.PREDICTION_TYPE, contours = listOf(square())), target,
    )
    assertEquals(InkStrokeFrameCodec.PREDICTION_TYPE, target.type)
    assertEquals(1, target.contours.size)

    InkStrokeFrameCodec.decode(frame(type = InkStrokeFrameCodec.COMMITTED_TYPE), target)
    assertEquals(InkStrokeFrameCodec.COMMITTED_TYPE, target.type)
    assertEquals(0, target.contours.size)

    InkStrokeFrameCodec.decode(
      frame(type = InkStrokeFrameCodec.PREDICTION_TYPE, contours = listOf(square(), square(20f))),
      target,
    )
    assertEquals(InkStrokeFrameCodec.PREDICTION_TYPE, target.type)
    assertEquals(2, target.contours.size)
    assertEquals(InkBounds(20f, 0f, 30f, 10f), target.contours[1].bounds)
  }

  @Test
  fun liveFramesDrawStraightEdgesAsLinesAndFinalFramesKeepCubics() {
    val contours = listOf(square() + curvedEdgeBack())
    val live = InkStrokeFrameCodec.decode(frame(contours = contours)).contours.single()
    assertEquals(
      listOf(
        InkPathCommand.MOVE, InkPathCommand.LINE, InkPathCommand.LINE, InkPathCommand.LINE,
        InkPathCommand.LINE, InkPathCommand.CUBIC, InkPathCommand.CUBIC, InkPathCommand.CLOSE,
      ),
      live.commands.map { it.type },
    )
    assertEquals(2, live.cubicSegmentCount)

    val final = InkStrokeFrameCodec.decode(
      frame(type = InkStrokeFrameCodec.FINAL_TYPE, contours = contours),
    ).contours.single()
    assertEquals(6, final.cubicSegmentCount)
    assertEquals(live.bounds, final.bounds)
    assertEquals(InkPathCommand.CUBIC, final.commands[1].type)
    assertEquals(10f / 3f, final.commands[1].c1x)
  }

  @Test
  fun dirtyBoundsDecodeByKind() {
    val region = InkStrokeFrameCodec.decode(
      frame(dirtyKind = InkStrokeFrameCodec.DIRTY_REGION, dirty = doubleArrayOf(1.0, 2.0, 3.0, 4.0)),
    )
    assertEquals(InkStrokeFrameCodec.DIRTY_REGION, region.dirtyKind)
    assertEquals(InkBounds(1f, 2f, 3f, 4f), region.dirtyBounds)

    val unchanged = InkStrokeFrameCodec.decode(frame(dirtyKind = InkStrokeFrameCodec.DIRTY_UNCHANGED))
    assertEquals(InkStrokeFrameCodec.DIRTY_UNCHANGED, unchanged.dirtyKind)
    assertNull(unchanged.dirtyBounds)

    assertThrows(IllegalArgumentException::class.java) {
      InkStrokeFrameCodec.decode(frame(dirtyKind = 3))
    }
    assertThrows(IllegalArgumentException::class.java) {
      InkStrokeFrameCodec.decode(
        frame(dirtyKind = InkStrokeFrameCodec.DIRTY_REGION, dirty = doubleArrayOf(3.0, 0.0, 1.0, 1.0)),
      )
    }
  }

  @Test
  fun diagnosticsArePublishedBySwappingAndEssentialReadsSkipTheRest() {
    val target = InkStrokeFrame()
    InkStrokeFrameCodec.decode(frame(suppression = 4, modelNanos = 11L), target)
    val first = target.diagnostics
    assertEquals(4, first.suppressionReason)
    assertEquals(11L, first.modelDurationNanos)

    InkStrokeFrameCodec.decode(frame(suppression = 2, modelNanos = 22L), target, false)
    assertEquals(2, target.diagnostics.suppressionReason)
    // The previous diagnostics instance is not overwritten by the next decode.
    assertEquals(4, first.suppressionReason)

    InkStrokeFrameCodec.decode(frame(suppression = 0, modelNanos = 33L), target)
    assertSame(first, target.diagnostics)
    assertEquals(33L, target.diagnostics.modelDurationNanos)
  }

  @Test
  fun rejectedDecodeDoesNotMutatePublishedFrame() {
    val target = InkStrokeFrame()
    InkStrokeFrameCodec.decode(frame(contours = listOf(square()), suppression = 1), target)
    val contour = target.contours.single()
    val diagnostics = target.diagnostics

    assertThrows(IllegalArgumentException::class.java) {
      InkStrokeFrameCodec.decode(
        frame(contours = listOf(square(firstX = Float.NaN)), suppression = 5), target,
      )
    }

    assertSame(contour, target.contours.single())
    assertSame(diagnostics, target.diagnostics)
    assertEquals(1, target.diagnostics.suppressionReason)
  }

  /** A closed 10x10 square of straight cubics starting at (left, 0). */
  private fun square(left: Float = 0f, firstX: Float = left): List<FloatArray> {
    val corners = listOf(firstX to 0f, left + 10f to 0f, left + 10f to 10f, left to 10f)
    return corners.indices.map { index ->
      val (x0, y0) = corners[index]
      val (x1, y1) = corners[(index + 1) % corners.size]
      floatArrayOf(
        x0, y0, x0 + (x1 - x0) / 3f, y0 + (y1 - y0) / 3f,
        x0 + 2f * (x1 - x0) / 3f, y0 + 2f * (y1 - y0) / 3f, x1, y1,
      )
    }
  }

  /** Two bulging cubics from the square's origin out and back again. */
  private fun curvedEdgeBack(): List<FloatArray> = listOf(
    floatArrayOf(0f, 0f, -2f, 2f, -2f, 4f, 0f, 5f),
    floatArrayOf(0f, 5f, 2f, 4f, 2f, 2f, 0f, 0f),
  )

  private fun frame(
    type: Int = InkStrokeFrameCodec.COMMITTED_TYPE,
    contours: List<List<FloatArray>> = emptyList(),
    segmentCountOverride: Long? = null,
    recordStart: Long = 0L,
    recordCountDelta: Long = 0L,
    sourceStart: Long = 0L,
    sourceEnd: Long = 1L,
    truncatePayload: Boolean = false,
    dirtyKind: Int = InkStrokeFrameCodec.DIRTY_FULL,
    dirty: DoubleArray = DoubleArray(4),
    suppression: Int = 0,
    modelNanos: Long = 0L,
  ): ByteBuffer {
    val segments = contours.flatten()
    val segmentCount = segmentCountOverride ?: segments.size.toLong()
    val payloadBytes = segments.size * InkStrokeFrameCodec.SEGMENT_BYTES +
      contours.size * InkStrokeFrameCodec.CONTOUR_RECORD_BYTES
    val capacity = InkStrokeFrameCodec.HEADER_BYTES +
      if (truncatePayload) (payloadBytes - 1).coerceAtLeast(0) else payloadBytes
    val buffer = ByteBuffer.allocateDirect(capacity).order(ByteOrder.nativeOrder())
    buffer.putInt(0x4E534546)
    buffer.putInt(InkStrokeFrameCodec.VERSION)
    buffer.putInt(type)
    buffer.putInt(0)
    buffer.putLong(1L)
    buffer.putLong(0L)
    buffer.putLong(segmentCount)
    buffer.putLong(contours.size.toLong())
    buffer.putInt(dirtyKind)
    buffer.putInt(0)
    dirty.forEach(buffer::putDouble)
    val diagnosticsStart = buffer.position()
    buffer.putInt(0)
    buffer.putInt(suppression)
    // modelDurationNanos is the fourth-from-last field of the diagnostics block.
    buffer.position(diagnosticsStart + InkStrokePredictionDiagnostics.BYTES - 4 * Long.SIZE_BYTES)
    buffer.putLong(modelNanos)
    buffer.position(InkStrokeFrameCodec.HEADER_BYTES)
    segments.forEach { segment ->
      if (buffer.remaining() >= InkStrokeFrameCodec.SEGMENT_BYTES) segment.forEach(buffer::putFloat)
    }
    var start = recordStart
    contours.forEach { contour ->
      if (buffer.remaining() >= InkStrokeFrameCodec.CONTOUR_RECORD_BYTES) {
        buffer.putLong(start)
        buffer.putLong(contour.size + recordCountDelta)
        buffer.putLong(sourceStart)
        buffer.putLong(sourceEnd)
        buffer.putInt(1)
        buffer.putInt(0)
      }
      start += contour.size
    }
    return buffer
  }
}
