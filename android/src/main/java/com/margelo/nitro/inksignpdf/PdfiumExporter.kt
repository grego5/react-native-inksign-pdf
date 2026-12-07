package com.margelo.nitro.inksignpdf

import java.io.File

/** Serializes resolved PDFium text runs and validates the saved candidate. */
internal object PdfiumExporter {
  fun export(snapshot: PdfExportSnapshot, text: PdfiumTextSnapshot, destination: File) =
    exportInternal(snapshot, text, destination, forceSubsetSaveFailureForTesting = false)

  internal fun exportForTesting(
    snapshot: PdfExportSnapshot,
    text: PdfiumTextSnapshot,
    destination: File,
    forceSubsetSaveFailure: Boolean,
  ) = exportInternal(snapshot, text, destination, forceSubsetSaveFailure)

  private fun exportInternal(
    snapshot: PdfExportSnapshot,
    text: PdfiumTextSnapshot,
    destination: File,
    forceSubsetSaveFailureForTesting: Boolean,
  ) {
    val pageIndices = IntArray(snapshot.pages.size) { snapshot.pages[it].pageIndex }
    val pageRotations = IntArray(snapshot.pages.size) { snapshot.pages[it].dimensions.rotation }
    val pageDimensions = DoubleArray(snapshot.pages.size * 2) { index ->
      val page = snapshot.pages[index / 2]
      if (index % 2 == 0) page.dimensions.width else page.dimensions.height
    }
    val paths = snapshot.pages.flatMap { page ->
      page.strokes.flatMap { stroke -> stroke.contourPathData.map { page.pageIndex to it } }
    }
    val pathPageIndices = IntArray(paths.size) { paths[it].first }
    val pathColors = snapshot.pages.flatMap { page ->
      page.strokes.flatMap { stroke -> stroke.contourPathData.map { stroke.color } }
    }.toIntArray()
    val pathCommandOffsets = IntArray(paths.size + 1)
    var commandOffset = 0
    paths.indices.forEach { index ->
      pathCommandOffsets[index] = commandOffset
      commandOffset += paths[index].second.commandCount
    }
    pathCommandOffsets[paths.size] = commandOffset
    // Six coordinates per command in InkPathCommand order: x, y, c1x, c1y, c2x, c2y.
    val pathCommandTypes = IntArray(commandOffset)
    val pathCoordinates = FloatArray(commandOffset * 6)
    var command = 0
    paths.forEach { (_, data) ->
      data.forEachCommand { type, x, y, c1x, c1y, c2x, c2y ->
        pathCommandTypes[command] = type
        val offset = command * 6
        pathCoordinates[offset] = x; pathCoordinates[offset + 1] = y
        pathCoordinates[offset + 2] = c1x; pathCoordinates[offset + 3] = c1y
        pathCoordinates[offset + 4] = c2x; pathCoordinates[offset + 5] = c2y
        command += 1
      }
    }

    val textRuns = text.runs
    val textRunPageIndices = IntArray(textRuns.size) { textRuns[it].pageIndex }
    val textRunLineIds = IntArray(textRuns.size) { textRuns[it].lineId }
    val textRunTexts = Array(textRuns.size) { textRuns[it].text }
    val textRunSourceRanges = IntArray(textRuns.size * 2) { index ->
      val run = textRuns[index / 2]
      if (index % 2 == 0) run.sourceStart else run.sourceLength
    }
    val textRunBidiLevels = IntArray(textRuns.size) { textRuns[it].bidiLevel }
    val textRunVisualOrder = IntArray(textRuns.size) { textRuns[it].visualOrder }
    val textRunBaseDirections = IntArray(textRuns.size) {
      if (textRuns[it].baseDirectionRtl) 1 else 0
    }
    val textRunAlignments = IntArray(textRuns.size) { textRuns[it].textAlignment }
    val textRunFontIndices = IntArray(textRuns.size) { textRuns[it].fontIndex }
    val textRunGeometry = FloatArray(textRuns.size * 5) { index ->
      val run = textRuns[index / 5]
      when (index % 5) {
        0 -> run.boundsLeft
        1 -> run.boundsRight
        2 -> run.baselineFromTop
        3 -> run.fontSize
        else -> run.estimatedAdvance
      }
    }
    val textRunColors = IntArray(textRuns.size) { textRuns[it].color }
    val textRunTransforms = FloatArray(textRuns.size * 6) { index ->
      val transform = textRuns[index / 6].layoutToCanonical
      when (index % 6) {
        0 -> transform.a.toFloat()
        1 -> transform.b.toFloat()
        2 -> transform.c.toFloat()
        3 -> transform.d.toFloat()
        4 -> transform.tx.toFloat()
        else -> transform.ty.toFloat()
      }
    }
    val fontResources = Array(text.fonts.size) { text.fonts[it].bytes.copyOf() }
    val explicitFontSelections = IntArray(text.fonts.size) { if (text.fonts[it].explicitSelection) 1 else 0 }
    val maySubsetFonts = text.fonts.all { it.fsType and 0x0100 == 0 }

    nativeExport(
      snapshot.sourcePath,
      destination.path,
      pageIndices,
      pageDimensions,
      pageRotations,
      pathPageIndices,
      pathCommandOffsets,
      pathCommandTypes,
      pathCoordinates,
      textRunPageIndices,
      textRunLineIds,
      textRunTexts,
      textRunSourceRanges,
      textRunBidiLevels,
      textRunVisualOrder,
      textRunBaseDirections,
      textRunAlignments,
      textRunFontIndices,
      textRunGeometry,
      textRunColors,
      textRunTransforms,
      fontResources,
      explicitFontSelections,
      maySubsetFonts,
      forceSubsetSaveFailureForTesting,
      pathColors,
    )
  }

  private external fun nativeExport(
    sourcePath: String,
    destinationPath: String,
    pageIndices: IntArray,
    pageDimensions: DoubleArray,
    pageRotations: IntArray,
    pathPageIndices: IntArray,
    pathCommandOffsets: IntArray,
    pathCommandTypes: IntArray,
    pathCoordinates: FloatArray,
    textRunPageIndices: IntArray,
    textRunLineIds: IntArray,
    textRunTexts: Array<String>,
    textRunSourceRanges: IntArray,
    textRunBidiLevels: IntArray,
    textRunVisualOrder: IntArray,
    textRunBaseDirections: IntArray,
    textRunAlignments: IntArray,
    textRunFontIndices: IntArray,
    textRunGeometry: FloatArray,
    textRunColors: IntArray,
    textRunTransforms: FloatArray,
    fontResources: Array<ByteArray>,
    explicitFontSelections: IntArray,
    maySubsetFonts: Boolean,
    forceSubsetSaveFailureForTesting: Boolean,
    pathColors: IntArray,
  )
}
