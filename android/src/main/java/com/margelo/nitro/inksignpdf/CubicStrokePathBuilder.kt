package com.margelo.nitro.inksignpdf

import android.graphics.Path
import kotlin.math.abs

/** One float cubic of a closed native contour, for fixtures and tests. */
internal class StrokeCubicSegment(
  val p0X: Float, val p0Y: Float, val c1X: Float, val c1Y: Float,
  val c2X: Float, val c2Y: Float, val p3X: Float, val p3Y: Float,
  val sourceStart: Long, val sourceEnd: Long,
)

/** A native contour as segment objects, for fixtures and tests. */
internal class StrokeContour(
  val segments: List<StrokeCubicSegment>,
  val sourceStart: Long,
  val sourceEnd: Long,
  val closed: Boolean,
)

/** Emits one native contour as one independent closed Android subpath. */
internal object CubicStrokePathBuilder {
  /** Packed floats per cubic: p0, c1, c2, p3. */
  const val SEGMENT_FLOATS = 8

  /**
   * Control points within this page-unit distance of their straight-edge
   * positions mark an edge that renders identically as a line.
   */
  private const val STRAIGHT_EDGE_TOLERANCE = 1e-3f

  fun build(path: Path, contour: StrokeContour): Path {
    path.set(buildData(contour).toPath())
    return path
  }

  fun buildData(contour: StrokeContour): InkPathData {
    require(contour.closed) { "Native contour must be closed" }
    val packed = FloatArray(contour.segments.size * SEGMENT_FLOATS)
    contour.segments.forEachIndexed { index, segment ->
      val offset = index * SEGMENT_FLOATS
      packed[offset] = segment.p0X; packed[offset + 1] = segment.p0Y
      packed[offset + 2] = segment.c1X; packed[offset + 3] = segment.c1Y
      packed[offset + 4] = segment.c2X; packed[offset + 5] = segment.c2Y
      packed[offset + 6] = segment.p3X; packed[offset + 7] = segment.p3Y
    }
    return buildData(packed, 0, contour.segments.size, straightEdgesAsLines = false)
  }

  /**
   * Builds one closed contour from [segmentCount] packed cubics starting at
   * segment [firstSegment]. With [straightEdgesAsLines], edges whose controls
   * sit at one and two thirds of the chord become LINE commands; history and
   * export keep the authoritative cubics.
   */
  fun buildData(
    packed: FloatArray,
    firstSegment: Int,
    segmentCount: Int,
    straightEdgesAsLines: Boolean,
  ): InkPathData {
    require(segmentCount > 0) { "Native contour must contain cubics" }
    val start = firstSegment * SEGMENT_FLOATS
    val end = start + segmentCount * SEGMENT_FLOATS
    var lineCount = 0
    var endpointX = packed[start]
    var endpointY = packed[start + 1]
    var offset = start
    while (offset < end) {
      require(endpointX == packed[offset] && endpointY == packed[offset + 1]) {
        "Native cubic contour is discontinuous"
      }
      if (straightEdgesAsLines && isStraightEdge(packed, offset)) lineCount += 1
      endpointX = packed[offset + 6]
      endpointY = packed[offset + 7]
      offset += SEGMENT_FLOATS
    }
    require(endpointX == packed[start] && endpointY == packed[start + 1]) {
      "Native cubic contour closure is discontinuous"
    }
    val cubicCount = segmentCount - lineCount
    val verbs = ByteArray(segmentCount + 2)
    val coords = FloatArray(2 + lineCount * 2 + cubicCount * 6)
    verbs[0] = InkPathCommand.MOVE.toByte()
    coords[0] = packed[start]
    coords[1] = packed[start + 1]
    var verb = 1
    var coord = 2
    offset = start
    while (offset < end) {
      if (straightEdgesAsLines && isStraightEdge(packed, offset)) {
        verbs[verb++] = InkPathCommand.LINE.toByte()
        coords[coord++] = packed[offset + 6]
        coords[coord++] = packed[offset + 7]
      } else {
        verbs[verb++] = InkPathCommand.CUBIC.toByte()
        packed.copyInto(coords, coord, offset + 2, offset + 8)
        coord += 6
      }
      offset += SEGMENT_FLOATS
    }
    verbs[verb] = InkPathCommand.CLOSE.toByte()
    return InkPathData.fromOwnedArrays(verbs, coords)
  }

  private fun isStraightEdge(packed: FloatArray, offset: Int): Boolean {
    val p0x = packed[offset]
    val p0y = packed[offset + 1]
    val dx = (packed[offset + 6] - p0x) / 3f
    val dy = (packed[offset + 7] - p0y) / 3f
    return abs(packed[offset + 2] - (p0x + dx)) <= STRAIGHT_EDGE_TOLERANCE &&
      abs(packed[offset + 3] - (p0y + dy)) <= STRAIGHT_EDGE_TOLERANCE &&
      abs(packed[offset + 4] - (p0x + 2f * dx)) <= STRAIGHT_EDGE_TOLERANCE &&
      abs(packed[offset + 5] - (p0y + 2f * dy)) <= STRAIGHT_EDGE_TOLERANCE
  }
}
