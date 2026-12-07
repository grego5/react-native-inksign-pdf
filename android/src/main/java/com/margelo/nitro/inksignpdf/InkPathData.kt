package com.margelo.nitro.inksignpdf

import android.graphics.Path
import kotlin.math.max
import kotlin.math.min

/** One Android path command; used to build or inspect [InkPathData] off the hot path. */
internal data class InkPathCommand(
  val type: Int,
  val x: Float = 0f,
  val y: Float = 0f,
  val c1x: Float = 0f,
  val c1y: Float = 0f,
  val c2x: Float = 0f,
  val c2y: Float = 0f,
) {
  companion object {
    const val MOVE = 0
    const val LINE = 1
    const val CUBIC = 2
    const val CLOSE = 3
  }
}

/**
 * Exact, detached path data used by front-buffer callbacks, history, and export.
 *
 * Commands are primitive verbs ([InkPathCommand] types) and coordinates: MOVE
 * and LINE take `x, y`; CUBIC takes `c1x, c1y, c2x, c2y, x, y`; CLOSE takes
 * none. The arrays are never mutated after construction, so instances may be
 * shared across threads and between copies.
 */
internal class InkPathData private constructor(
  private val verbs: ByteArray,
  private val coords: FloatArray,
  val bounds: InkBounds,
  val color: Int,
  val cubicSegmentCount: Int,
) {
  constructor(
    commands: List<InkPathCommand>,
    bounds: InkBounds,
    color: Int = android.graphics.Color.BLACK,
  ) : this(verbsOf(commands), coordsOf(commands), bounds, color, cubicCountOf(commands))

  init {
    require(verbs.isNotEmpty())
  }

  val commandCount: Int get() = verbs.size

  /** Allocates one object per command; prefer [forEachCommand] or [fillPath]. */
  val commands: List<InkPathCommand>
    get() = ArrayList<InkPathCommand>(verbs.size).also { result ->
      forEachCommand { type, x, y, c1x, c1y, c2x, c2y ->
        result += InkPathCommand(type, x, y, c1x, c1y, c2x, c2y)
      }
    }

  /** Visits commands with the [InkPathCommand] field layout; absent values are zero. */
  inline fun forEachCommand(
    action: (type: Int, x: Float, y: Float, c1x: Float, c1y: Float, c2x: Float, c2y: Float) -> Unit,
  ) {
    var offset = 0
    for (index in 0 until commandCount) {
      when (val type = verbAt(index)) {
        InkPathCommand.MOVE, InkPathCommand.LINE -> {
          action(type, coordAt(offset), coordAt(offset + 1), 0f, 0f, 0f, 0f)
          offset += 2
        }
        InkPathCommand.CUBIC -> {
          action(
            type, coordAt(offset + 4), coordAt(offset + 5),
            coordAt(offset), coordAt(offset + 1), coordAt(offset + 2), coordAt(offset + 3),
          )
          offset += 6
        }
        else -> action(type, 0f, 0f, 0f, 0f, 0f, 0f)
      }
    }
  }

  @PublishedApi internal fun verbAt(index: Int): Int = verbs[index].toInt()

  @PublishedApi internal fun coordAt(index: Int): Float = coords[index]

  fun toPath(): Path = Path().also(::fillPath)

  /** Replaces [target] with these commands so callers can reuse one Path. */
  fun fillPath(target: Path) {
    target.rewind()
    target.fillType = Path.FillType.WINDING
    var offset = 0
    for (verb in verbs) {
      when (verb.toInt()) {
        InkPathCommand.MOVE -> {
          target.moveTo(coords[offset], coords[offset + 1]); offset += 2
        }
        InkPathCommand.LINE -> {
          target.lineTo(coords[offset], coords[offset + 1]); offset += 2
        }
        InkPathCommand.CUBIC -> {
          target.cubicTo(
            coords[offset], coords[offset + 1], coords[offset + 2],
            coords[offset + 3], coords[offset + 4], coords[offset + 5],
          )
          offset += 6
        }
        InkPathCommand.CLOSE -> target.close()
        else -> error("Unknown immutable ink path command: $verb")
      }
    }
  }

  /** Shares the immutable command arrays. */
  fun copy(color: Int = this.color): InkPathData =
    InkPathData(verbs, coords, bounds, color, cubicSegmentCount)

  override fun equals(other: Any?): Boolean =
    other is InkPathData && color == other.color && bounds == other.bounds &&
      verbs.contentEquals(other.verbs) && coords.contentEquals(other.coords)

  override fun hashCode(): Int {
    var result = verbs.contentHashCode()
    result = 31 * result + coords.contentHashCode()
    result = 31 * result + bounds.hashCode()
    return 31 * result + color
  }

  override fun toString(): String =
    "InkPathData(commands=$commandCount, cubics=$cubicSegmentCount, bounds=$bounds, color=$color)"

  companion object {
    fun fromCommands(commands: List<InkPathCommand>): InkPathData {
      val verbs = verbsOf(commands)
      return fromOwnedArrays(verbs, coordsOf(commands))
    }

    /** Adopts [verbs] and [coords] without copying; the caller must not mutate them afterwards. */
    internal fun fromOwnedArrays(verbs: ByteArray, coords: FloatArray): InkPathData {
      require(verbs.isNotEmpty()) { "Cannot snapshot an empty ink path" }
      val bounds = BoundsAccumulator()
      var cubicCount = 0
      var offset = 0
      var currentX = 0.0
      var currentY = 0.0
      for (verb in verbs) {
        when (verb.toInt()) {
          InkPathCommand.MOVE -> {
            currentX = coords[offset].toDouble(); currentY = coords[offset + 1].toDouble()
            bounds.include(currentX, currentY)
            offset += 2
          }
          InkPathCommand.LINE -> {
            bounds.include(currentX, currentY)
            currentX = coords[offset].toDouble(); currentY = coords[offset + 1].toDouble()
            bounds.include(currentX, currentY)
            offset += 2
          }
          InkPathCommand.CUBIC -> {
            val endX = coords[offset + 4].toDouble()
            val endY = coords[offset + 5].toDouble()
            bounds.includeCubic(
              currentX, currentY,
              coords[offset].toDouble(), coords[offset + 1].toDouble(),
              coords[offset + 2].toDouble(), coords[offset + 3].toDouble(),
              endX, endY,
            )
            currentX = endX; currentY = endY
            cubicCount += 1
            offset += 6
          }
          InkPathCommand.CLOSE -> Unit
          else -> error("Unknown immutable ink path command: $verb")
        }
      }
      require(offset == coords.size) { "Ink path coordinates do not match its commands" }
      return InkPathData(verbs, coords, bounds.value(), android.graphics.Color.BLACK, cubicCount)
    }

    private fun verbsOf(commands: List<InkPathCommand>) =
      ByteArray(commands.size) { commands[it].type.toByte() }

    private fun cubicCountOf(commands: List<InkPathCommand>) =
      commands.count { it.type == InkPathCommand.CUBIC }

    private fun coordsOf(commands: List<InkPathCommand>): FloatArray {
      var size = 0
      commands.forEach { size += coordinateCount(it.type) }
      val coords = FloatArray(size)
      var offset = 0
      commands.forEach { command ->
        when (command.type) {
          InkPathCommand.MOVE, InkPathCommand.LINE -> {
            coords[offset] = command.x; coords[offset + 1] = command.y
          }
          InkPathCommand.CUBIC -> {
            coords[offset] = command.c1x; coords[offset + 1] = command.c1y
            coords[offset + 2] = command.c2x; coords[offset + 3] = command.c2y
            coords[offset + 4] = command.x; coords[offset + 5] = command.y
          }
        }
        offset += coordinateCount(command.type)
      }
      return coords
    }

    private fun coordinateCount(type: Int): Int = when (type) {
      InkPathCommand.MOVE, InkPathCommand.LINE -> 2
      InkPathCommand.CUBIC -> 6
      InkPathCommand.CLOSE -> 0
      else -> error("Unknown immutable ink path command: $type")
    }
  }

  private class BoundsAccumulator {
    private var left = 0.0
    private var top = 0.0
    private var right = 0.0
    private var bottom = 0.0
    private var initialized = false

    fun include(x: Double, y: Double) {
      if (!initialized) {
        left = x; top = y; right = x; bottom = y; initialized = true
      } else {
        left = min(left, x); top = min(top, y)
        right = max(right, x); bottom = max(bottom, y)
      }
    }

    fun includeCubic(
      p0x: Double, p0y: Double,
      c1x: Double, c1y: Double,
      c2x: Double, c2y: Double,
      p3x: Double, p3y: Double,
    ) {
      include(p0x, p0y)
      include(p3x, p3y)
      // A cubic stays inside its control hull, so an axis whose control points lie between
      // the endpoints has no interior extremum.
      if (!controlsWithinEndpoints(p0x, c1x, c2x, p3x)) includeAtRoots(p0x, c1x, c2x, p3x, true)
      if (!controlsWithinEndpoints(p0y, c1y, c2y, p3y)) includeAtRoots(p0y, c1y, c2y, p3y, false)
    }

    private fun controlsWithinEndpoints(p0: Double, c1: Double, c2: Double, p3: Double): Boolean {
      val low = min(p0, p3)
      val high = max(p0, p3)
      return c1 in low..high && c2 in low..high
    }

    private fun includeAtRoots(p0: Double, c1: Double, c2: Double, p3: Double, xAxis: Boolean) {
      val a = -p0 + 3.0 * c1 - 3.0 * c2 + p3
      val b = 2.0 * (p0 - 2.0 * c1 + c2)
      val c = c1 - p0
      val discriminant = b * b - 4.0 * a * c
      if (a == 0.0) {
        if (b != 0.0) includeRoot(-c / b, p0, c1, c2, p3, xAxis)
      } else if (discriminant >= 0.0) {
        val root = kotlin.math.sqrt(discriminant)
        includeRoot((-b - root) / (2.0 * a), p0, c1, c2, p3, xAxis)
        includeRoot((-b + root) / (2.0 * a), p0, c1, c2, p3, xAxis)
      }
    }

    private fun includeRoot(
      t: Double, p0: Double, c1: Double, c2: Double, p3: Double, xAxis: Boolean,
    ) {
      if (t <= 0.0 || t >= 1.0 || !t.isFinite()) return
      val u = 1.0 - t
      val value = u * u * u * p0 + 3.0 * u * u * t * c1 +
        3.0 * u * t * t * c2 + t * t * t * p3
      if (xAxis) include(value, top) else include(left, value)
    }

    fun value(): InkBounds {
      check(initialized) { "Path bounds are empty" }
      return InkBounds(left.toFloat(), top.toFloat(), right.toFloat(), bottom.toFloat())
    }
  }
}
