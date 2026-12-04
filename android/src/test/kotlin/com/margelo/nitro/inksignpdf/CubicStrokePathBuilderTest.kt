package com.margelo.nitro.inksignpdf

import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Test

class CubicStrokePathBuilderTest {
  @Test
  fun contourPreservesNativeCommandAndEndpointOrder() {
    val data = CubicStrokePathBuilder.buildData(contour())
    assertEquals(
      listOf(
        InkPathCommand.MOVE,
        InkPathCommand.CUBIC,
        InkPathCommand.CUBIC,
        InkPathCommand.CUBIC,
        InkPathCommand.CUBIC,
        InkPathCommand.CLOSE,
      ),
      data.commands.map { it.type },
    )
    assertEquals(0f, data.commands[0].x)
    assertEquals(0f, data.commands[0].y)
    assertEndpoint(data.commands[1], 10f, 0f)
    assertEndpoint(data.commands[2], 10f, 10f)
    assertEndpoint(data.commands[3], 0f, 10f)
    assertEndpoint(data.commands[4], 0f, 0f)
  }

  @Test
  fun discontinuousNativeContourFailsInsteadOfAddingARepairLine() {
    assertThrows(IllegalArgumentException::class.java) {
      CubicStrokePathBuilder.buildData(
        contour(listOf(segment(1f, 0f, 2f, 4f, 8f, 4f, 10f, 0f))),
      )
    }
  }

  @Test
  fun openNativeContourIsRejected() {
    assertThrows(IllegalArgumentException::class.java) {
      CubicStrokePathBuilder.buildData(contour(closed = false))
    }
  }

  @Test
  fun cubicBoundsMatchSampledExtremaWithAndWithoutOvershoot() {
    val cubics = listOf(
      // Collinear and monotone controls: the endpoints are the bounds.
      floatArrayOf(0f, 0f, 10f, 0f, 20f, 0f, 30f, 0f),
      floatArrayOf(0f, 0f, 5f, 2f, 20f, 8f, 30f, 10f),
      // Controls overshoot the endpoints on one or both axes.
      floatArrayOf(0f, 0f, 0f, 30f, 30f, 30f, 30f, 0f),
      floatArrayOf(0f, 0f, 40f, -10f, 40f, 20f, 10f, 10f),
      floatArrayOf(10f, 10f, -15f, 12f, 25f, -20f, 0f, 0f),
    )
    cubics.forEach { values ->
      val data = InkPathData.fromCommands(listOf(
        InkPathCommand(InkPathCommand.MOVE, values[0], values[1]),
        InkPathCommand(
          InkPathCommand.CUBIC, values[6], values[7], values[2], values[3], values[4], values[5],
        ),
      ))
      var left = Double.MAX_VALUE
      var top = Double.MAX_VALUE
      var right = -Double.MAX_VALUE
      var bottom = -Double.MAX_VALUE
      for (step in 0..10_000) {
        val t = step / 10_000.0
        val u = 1.0 - t
        fun at(p0: Float, c1: Float, c2: Float, p3: Float) =
          u * u * u * p0 + 3.0 * u * u * t * c1 + 3.0 * u * t * t * c2 + t * t * t * p3
        val x = at(values[0], values[2], values[4], values[6])
        val y = at(values[1], values[3], values[5], values[7])
        left = minOf(left, x); top = minOf(top, y)
        right = maxOf(right, x); bottom = maxOf(bottom, y)
      }
      assertEquals(left, data.bounds.left.toDouble(), 1e-3)
      assertEquals(top, data.bounds.top.toDouble(), 1e-3)
      assertEquals(right, data.bounds.right.toDouble(), 1e-3)
      assertEquals(bottom, data.bounds.bottom.toDouble(), 1e-3)
    }
  }

  private fun assertEndpoint(command: InkPathCommand, x: Float, y: Float) {
    assertEquals(x, command.x)
    assertEquals(y, command.y)
  }

  private fun contour(
    segments: List<StrokeCubicSegment> = listOf(
      segment(0f, 0f, 2f, 4f, 8f, 4f, 10f, 0f),
      segment(10f, 0f, 12f, 2f, 12f, 8f, 10f, 10f),
      segment(10f, 10f, 8f, 12f, 2f, 12f, 0f, 10f),
      segment(0f, 10f, -2f, 8f, -2f, 2f, 0f, 0f),
    ),
    closed: Boolean = true,
  ) = StrokeContour(segments, 0L, 1L, closed)

  private fun segment(vararg values: Float) = StrokeCubicSegment(
    values[0], values[1], values[2], values[3], values[4], values[5], values[6], values[7],
    0L, 1L,
  )
}
