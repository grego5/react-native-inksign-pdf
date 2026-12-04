package com.margelo.nitro.inksignpdf

import java.nio.ByteBuffer
import java.nio.ByteOrder

internal class InkStrokePredictionDiagnostics {
  var validityFlags: Int = 0
  var suppressionReason: Int = 0
  var queuedRealInputCount: Long = 0L
  var processedRealInputCount: Long = 0L
  var queuedPredictedInputCount: Long = 0L
  var processedPredictedInputCount: Long = 0L
  var stableModeledInputCount: Long = 0L
  var realModeledInputCount: Long = 0L
  var fullModeledInputCount: Long = 0L
  var realMovingSpeed: Double = 0.0
  var realNormalizedSpeed: Double = 0.0
  var predictedMovingSpeed: Double = 0.0
  var predictedNormalizedSpeed: Double = 0.0
  var latestRealRawInputX: Double = 0.0
  var latestRealRawInputY: Double = 0.0
  var latestPlatformPredictedRawInputX: Double = 0.0
  var latestPlatformPredictedRawInputY: Double = 0.0
  var stableModeledTipX: Double = 0.0
  var stableModeledTipY: Double = 0.0
  var realModeledTipX: Double = 0.0
  var realModeledTipY: Double = 0.0
  var predictedModeledEndpointX: Double = 0.0
  var predictedModeledEndpointY: Double = 0.0
  var terminalLeftEndpointX: Double = 0.0
  var terminalLeftEndpointY: Double = 0.0
  var terminalRightEndpointX: Double = 0.0
  var terminalRightEndpointY: Double = 0.0
  var renderedPredictionEndpointX: Double = 0.0
  var renderedPredictionEndpointY: Double = 0.0
  var latestRealRawTime: Double = 0.0
  var latestPlatformPredictedRawTime: Double = 0.0
  var stableModeledTime: Double = 0.0
  var realModeledTime: Double = 0.0
  var predictedModeledTime: Double = 0.0
  var renderedPredictionTime: Double = 0.0
  var realElapsedTime: Double = 0.0
  var fullElapsedTime: Double = 0.0
  var completeElapsedTime: Double = 0.0
  var inputAgeAtReplacement: Double = 0.0
  var platformPredictionTemporalLead: Double = 0.0
  var modeledPredictionTemporalLead: Double = 0.0
  var renderedPredictionTemporalLead: Double = 0.0
  var platformPredictionLongitudinalLead: Double = 0.0
  var modeledPredictionLongitudinalLead: Double = 0.0
  var renderedPredictionLongitudinalLead: Double = 0.0
  var platformPredictionLateralError: Double = 0.0
  var modeledPredictionLateralError: Double = 0.0
  var renderedPredictionLateralError: Double = 0.0
  var modelDurationNanos: Long = 0L
  var geometryDurationNanos: Long = 0L
  var rendererReplacementDurationNanos: Long = 0L
  var rendererDrawDurationNanos: Long = 0L

  internal fun readFrom(source: ByteBuffer) {
    validityFlags = source.int; suppressionReason = source.int
    queuedRealInputCount = source.long; processedRealInputCount = source.long
    queuedPredictedInputCount = source.long; processedPredictedInputCount = source.long
    stableModeledInputCount = source.long; realModeledInputCount = source.long
    fullModeledInputCount = source.long
    realMovingSpeed = source.double; realNormalizedSpeed = source.double
    predictedMovingSpeed = source.double; predictedNormalizedSpeed = source.double
    latestRealRawInputX = source.double; latestRealRawInputY = source.double
    latestPlatformPredictedRawInputX = source.double
    latestPlatformPredictedRawInputY = source.double
    stableModeledTipX = source.double; stableModeledTipY = source.double
    realModeledTipX = source.double; realModeledTipY = source.double
    predictedModeledEndpointX = source.double; predictedModeledEndpointY = source.double
    terminalLeftEndpointX = source.double; terminalLeftEndpointY = source.double
    terminalRightEndpointX = source.double; terminalRightEndpointY = source.double
    renderedPredictionEndpointX = source.double; renderedPredictionEndpointY = source.double
    latestRealRawTime = source.double; latestPlatformPredictedRawTime = source.double
    stableModeledTime = source.double; realModeledTime = source.double
    predictedModeledTime = source.double; renderedPredictionTime = source.double
    realElapsedTime = source.double; fullElapsedTime = source.double
    completeElapsedTime = source.double; inputAgeAtReplacement = source.double
    platformPredictionTemporalLead = source.double; modeledPredictionTemporalLead = source.double
    renderedPredictionTemporalLead = source.double
    platformPredictionLongitudinalLead = source.double; modeledPredictionLongitudinalLead = source.double
    renderedPredictionLongitudinalLead = source.double
    platformPredictionLateralError = source.double; modeledPredictionLateralError = source.double
    renderedPredictionLateralError = source.double
    modelDurationNanos = source.long; geometryDurationNanos = source.long
    rendererReplacementDurationNanos = source.long; rendererDrawDurationNanos = source.long
  }

  /**
   * Reads only the fields used outside tracing and skips the rest; the other
   * fields keep stale values until the next full read.
   */
  internal fun readEssentialFrom(source: ByteBuffer) {
    validityFlags = source.int; suppressionReason = source.int
    source.position(source.position() + BYTES - 2 * Int.SIZE_BYTES)
  }

  companion object {
    /** Serialized size of the diagnostics block in an NSEF header. */
    const val BYTES = 408
  }
}

internal class InkStrokeFrame {
  var type: Int = InkStrokeFrameCodec.COMMITTED_TYPE; private set
  var revision: Long = 0L; private set
  var committedPointCount: Long = 0L; private set
  /**
   * Replaced on every decode. Fields other than validityFlags and
   * suppressionReason are current only when decoded with full diagnostics.
   */
  var diagnostics = InkStrokePredictionDiagnostics(); private set
  private var spareDiagnostics = InkStrokePredictionDiagnostics()

  /** One of [InkStrokeFrameCodec.DIRTY_FULL], DIRTY_REGION, or DIRTY_UNCHANGED. */
  var dirtyKind: Int = InkStrokeFrameCodec.DIRTY_FULL; private set
  /** Page-space changed area when [dirtyKind] is DIRTY_REGION. */
  var dirtyBounds: InkBounds? = null; private set

  /** Immutable contour paths; the list itself is reused by the next decode. */
  val contours: List<InkPathData> get() = publishedContours
  private var publishedContours = ArrayList<InkPathData>()
  private var decodingContours = ArrayList<InkPathData>()
  private var segmentScratch = FloatArray(0)

  internal fun replace(
    type: Int, revision: Long, committedPointCount: Long,
    decodedContours: List<InkPathData>,
    dirtyKind: Int = InkStrokeFrameCodec.DIRTY_FULL,
    dirtyBounds: InkBounds? = null,
  ) {
    this.type = type; this.revision = revision; this.committedPointCount = committedPointCount
    this.dirtyKind = dirtyKind; this.dirtyBounds = dirtyBounds
    publishedContours.clear(); publishedContours.addAll(decodedContours)
  }

  internal fun writableDiagnostics(): InkStrokePredictionDiagnostics = spareDiagnostics

  internal fun writableContours(): ArrayList<InkPathData> =
    decodingContours.also { it.clear() }

  internal fun segmentScratch(floatCount: Int): FloatArray {
    if (segmentScratch.size < floatCount) {
      segmentScratch = FloatArray(maxOf(floatCount, segmentScratch.size * 2))
    }
    return segmentScratch
  }

  /** Publishes the decoded diagnostics and contours by swapping, not copying. */
  internal fun publishDecoded(
    type: Int, revision: Long, committedPointCount: Long,
    dirtyKind: Int, dirtyBounds: InkBounds?,
  ) {
    val diagnostics = spareDiagnostics
    spareDiagnostics = this.diagnostics
    this.diagnostics = diagnostics
    val contours = decodingContours
    decodingContours = publishedContours
    publishedContours = contours
    decodingContours.clear()
    this.type = type; this.revision = revision; this.committedPointCount = committedPointCount
    this.dirtyKind = dirtyKind; this.dirtyBounds = dirtyBounds
  }
}

/** Decodes the flattened native cubic segments and contour records (NSEF). */
internal object InkStrokeFrameCodec {
  const val COMMITTED_TYPE = 0
  const val PREDICTION_TYPE = 1
  const val FINAL_TYPE = 2
  const val DIRTY_FULL = 0
  const val DIRTY_REGION = 1
  const val DIRTY_UNCHANGED = 2
  private const val MAGIC = 0x4E534546
  internal const val VERSION = 16
  internal const val HEADER_BYTES = 496
  internal const val SEGMENT_BYTES = CubicStrokePathBuilder.SEGMENT_FLOATS * Float.SIZE_BYTES
  internal const val CONTOUR_RECORD_BYTES = 40

  /**
   * Decodes into [target]. Live frames render straight edges as lines; final
   * frames keep the authoritative cubics for history and export. Without
   * [fullDiagnostics] only the diagnostics used outside tracing are read.
   */
  fun decode(
    source: ByteBuffer,
    target: InkStrokeFrame = InkStrokeFrame(),
    fullDiagnostics: Boolean = true,
  ): InkStrokeFrame {
    val buffer = source.order(ByteOrder.nativeOrder())
    buffer.clear()
    require(buffer.remaining() >= HEADER_BYTES) { "Stroke frame header is truncated" }
    require(buffer.int == MAGIC) { "Stroke frame magic is invalid" }
    require(buffer.int == VERSION) { "Stroke frame version is unsupported" }
    val type = buffer.int
    require(type in COMMITTED_TYPE..FINAL_TYPE) { "Stroke frame type is invalid" }
    buffer.int
    val revision = buffer.long
    val committedPointCount = buffer.long
    val segmentCount = buffer.long.toCount("cubic segment")
    val contourCount = buffer.long.toCount("contour")
    val dirtyKind = buffer.int
    require(dirtyKind in DIRTY_FULL..DIRTY_UNCHANGED) { "Stroke frame dirty kind is invalid" }
    buffer.int
    val dirtyLeft = buffer.double
    val dirtyTop = buffer.double
    val dirtyRight = buffer.double
    val dirtyBottom = buffer.double
    val dirtyBounds = if (dirtyKind != DIRTY_REGION) null else {
      require(dirtyLeft.toFloat().isFinite() && dirtyTop.toFloat().isFinite() &&
        dirtyRight.toFloat().isFinite() && dirtyBottom.toFloat().isFinite() &&
        dirtyLeft <= dirtyRight && dirtyTop <= dirtyBottom) {
        "Stroke frame dirty bounds are invalid"
      }
      InkBounds(dirtyLeft.toFloat(), dirtyTop.toFloat(), dirtyRight.toFloat(), dirtyBottom.toFloat())
    }
    val diagnostics = target.writableDiagnostics()
    if (fullDiagnostics) diagnostics.readFrom(buffer) else diagnostics.readEssentialFrom(buffer)
    val payloadBytes = Math.addExact(
      Math.multiplyExact(segmentCount, SEGMENT_BYTES),
      Math.multiplyExact(contourCount, CONTOUR_RECORD_BYTES),
    )
    require(buffer.remaining() >= payloadBytes) { "Stroke frame payload is truncated" }
    val floatCount = segmentCount * CubicStrokePathBuilder.SEGMENT_FLOATS
    val segments = target.segmentScratch(floatCount)
    buffer.asFloatBuffer().get(segments, 0, floatCount)
    for (index in 0 until floatCount) {
      require(segments[index].isFinite()) { "Stroke frame cubic coordinate is not finite" }
    }
    buffer.position(buffer.position() + segmentCount * SEGMENT_BYTES)
    val straightEdgesAsLines = type != FINAL_TYPE
    val contours = target.writableContours()
    var segmentOffset = 0
    repeat(contourCount) {
      val start = buffer.long.toCount("contour segment start")
      val count = buffer.long.toCount("contour segment count")
      val sourceStart = buffer.long
      val sourceEnd = buffer.long
      val closed = buffer.int
      buffer.int
      require(start == segmentOffset) { "Stroke frame contour offsets are not ordered" }
      require(count > 0 && Math.addExact(start, count) <= segmentCount) {
        "Stroke frame contour segment range is invalid"
      }
      require(sourceStart >= 0L && sourceStart <= sourceEnd) {
        "Stroke frame contour source range is invalid"
      }
      require(closed == 1) { "Stroke frame contour is not closed" }
      contours += CubicStrokePathBuilder.buildData(segments, start, count, straightEdgesAsLines)
      segmentOffset += count
    }
    require(segmentOffset == segmentCount) { "Stroke frame has unowned cubic segments" }
    target.publishDecoded(type, revision, committedPointCount, dirtyKind, dirtyBounds)
    return target
  }

  private fun Long.toCount(label: String): Int {
    require(this in 0L..(Int.MAX_VALUE / SEGMENT_BYTES).toLong()) {
      "Stroke frame $label count is invalid"
    }
    return toInt()
  }
}
