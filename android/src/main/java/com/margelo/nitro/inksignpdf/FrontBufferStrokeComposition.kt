package com.margelo.nitro.inksignpdf

/** UI-thread-owned contour collection for active real ink and disposable prediction. */
internal class FrontBufferStrokeComposition {
    internal data class RetainedDiagnostics(
        val committedContourCount: Int,
        val predictionContourCount: Int,
    )

    // Frame paths are immutable, so the composition retains them without copying.
    private val committedContours = ArrayList<InkPathData>()
    private val predictionContours = ArrayList<InkPathData>()
    private var latestCommittedRevision = 0L
    var activeGeneration = 0L
        private set
    private var latestAcknowledgedSequence = -1L
    private var currentMutableBounds: InkBounds? = null
    private var currentPredictionBounds: InkBounds? = null

    // Page-space area changed since the last built request, as reported by the
    // engine. Changes the engine cannot describe fall back to the previous and
    // current composition bounds.
    private var incrementalDirtyBounds: InkBounds? = null
    private var requiresBoundsDirtyRegion = true

    fun retainedDiagnostics() = RetainedDiagnostics(
        committedContours.size, predictionContours.size,
    )

    fun reset(generation: Long) {
        require(generation >= 0L)
        activeGeneration = generation
        clearState()
    }

    fun clear() = clearState()

    fun applyCommittedFrame(frame: InkStrokeFrame, generation: Long = activeGeneration) {
        require(frame.type == InkStrokeFrameCodec.COMMITTED_TYPE)
        requireActiveGeneration(generation)
        require(frame.revision >= latestCommittedRevision) {
            "Committed frame revision moved backwards"
        }
        dropPrediction()
        committedContours.clear()
        committedContours.addAll(frame.contours)
        latestCommittedRevision = frame.revision
        currentMutableBounds = boundsFor(committedContours)
        noteFrameDirtyRegion(frame)
    }

    fun applyPredictionFrame(frame: InkStrokeFrame, generation: Long = activeGeneration) {
        require(frame.type == InkStrokeFrameCodec.PREDICTION_TYPE)
        requireActiveGeneration(generation)
        predictionContours.clear()
        predictionContours.addAll(frame.contours)
        currentPredictionBounds = boundsFor(predictionContours)
        noteFrameDirtyRegion(frame)
    }

    /** Records the engine-reported change area of an applied frame. */
    private fun noteFrameDirtyRegion(frame: InkStrokeFrame) {
        when (frame.dirtyKind) {
            InkStrokeFrameCodec.DIRTY_REGION -> {
                val bounds = checkNotNull(frame.dirtyBounds)
                incrementalDirtyBounds = incrementalDirtyBounds?.union(bounds) ?: bounds
            }
            InkStrokeFrameCodec.DIRTY_UNCHANGED -> Unit
            else -> requiresBoundsDirtyRegion = true
        }
    }

    /** Hides prediction without an engine frame, so the change area is the bounds. */
    fun clearPrediction() {
        if (predictionContours.isNotEmpty()) requiresBoundsDirtyRegion = true
        dropPrediction()
    }

    private fun dropPrediction() {
        predictionContours.clear()
        currentPredictionBounds = null
    }

    fun frontBufferBounds() = LowLatencyInkBoundsSnapshot(
        currentMutableBounds, currentPredictionBounds, null,
    )

    /** Builds the next request and consumes the pending changed area. */
    fun buildFrontBufferRequest(
        generation: Long, sequence: Long, previousBounds: LowLatencyInkBoundsSnapshot?,
        pageToView: PageTransform, viewWidth: Int, viewHeight: Int, color: Int,
        dirtyRegionOverride: InkDirtyRegion? = null,
        eventAgeAtDeliveryMillis: Long = 0L,
        submitRequestedAtNanos: Long = 0L,
    ): LowLatencyInkDrawRequest {
        val changed = if (requiresBoundsDirtyRegion) frontBufferBounds()
        else LowLatencyInkBoundsSnapshot(incrementalDirtyBounds, null, null)
        val calculated = LowLatencyInkDirtyRegionCalculator.calculate(
            if (requiresBoundsDirtyRegion) previousBounds else null,
            changed, pageToView, viewWidth, viewHeight,
        )
        requiresBoundsDirtyRegion = false
        incrementalDirtyBounds = null
        val dirty = dirtyRegionOverride?.let { calculated?.union(it) ?: it } ?: calculated
        ?: InkDirtyRegion(0, 0, 0, 0)
        val presentation = predictionPresentation(color)
        val paths = if (dirty.isEmpty) emptyList()
        else snapshotIntersectingPaths(dirty.pageBounds(pageToView), color, presentation)
        var realPathCount = 0
        var predictionPathCount = 0
        var copiedGeometryCount = 0
        paths.forEach { path ->
            when (path.role) {
                LowLatencyInkPathRole.REAL -> realPathCount += 1
                LowLatencyInkPathRole.PREDICTION -> predictionPathCount += 1
            }
            copiedGeometryCount += path.data.commandCount
        }
        return LowLatencyInkDrawRequest(
            generation, sequence, dirty, pageToView, viewWidth, viewHeight, paths,
            realPathCount,
            predictionPathCount,
            predictionPresentation = presentation,
            eventAgeAtDeliveryMillis = eventAgeAtDeliveryMillis,
            submitRequestedAtNanos = submitRequestedAtNanos,
            changedGeometryCount = paths.size,
            copiedGeometryCount = copiedGeometryCount,
        )
    }

    fun acknowledgePresentation(generation: Long, sequence: Long): Boolean {
        require(generation >= 0L && sequence >= 0L)
        if (generation != activeGeneration || sequence <= latestAcknowledgedSequence) return false
        latestAcknowledgedSequence = sequence
        return true
    }

    /**
     * Decided from the whole composition, not from the paths clipped into a request,
     * so a region that intersects only prediction keeps the same blending.
     */
    private fun predictionPresentation(color: Int) =
        // For opaque ink, draw the real contours first and composite prediction
        // behind them with DST_OVER so only the protruding tip renders at reduced
        // alpha without an overlap seam. For translucent ink, prediction remains a
        // complete replacement snapshot so translucent ink is never applied twice.
        if (predictionContours.isNotEmpty() && (color ushr 24) == 0xFF &&
            committedContours.isNotEmpty()
        ) {
            LowLatencyInkPredictionPresentation.BEHIND_REAL
        } else {
            LowLatencyInkPredictionPresentation.REPLACEMENT
        }

    private fun snapshotIntersectingPaths(
        pageRegion: InkBounds, color: Int,
        presentation: LowLatencyInkPredictionPresentation,
    ): List<LowLatencyInkDrawPath> {
        val result = ArrayList<LowLatencyInkDrawPath>()
        if (predictionContours.isNotEmpty()) {
            if (presentation == LowLatencyInkPredictionPresentation.BEHIND_REAL) {
                appendRealSnapshot(result, pageRegion, color)
            }
            predictionContours.forEachIndexed { index, data ->
                if (data.bounds.intersects(pageRegion)) {
                    addPath(
                        result, "prediction-$index", data, color,
                        LowLatencyInkPathRole.PREDICTION
                    )
                }
            }
        } else {
            appendRealSnapshot(result, pageRegion, color)
        }
        return result
    }

    private fun appendRealSnapshot(
        destination: MutableList<LowLatencyInkDrawPath>, pageRegion: InkBounds,
        color: Int,
    ) {
        committedContours.forEachIndexed { index, data ->
            if (data.bounds.intersects(pageRegion)) {
                addPath(destination, "real-$index", data, color, LowLatencyInkPathRole.REAL)
            }
        }
    }

    private fun addPath(
        destination: MutableList<LowLatencyInkDrawPath>, key: String,
        data: InkPathData, color: Int, role: LowLatencyInkPathRole,
    ) {
        destination += LowLatencyInkDrawPath(key, data, role, color)
    }

    private fun clearState() {
        committedContours.clear(); predictionContours.clear()
        latestCommittedRevision = 0L; latestAcknowledgedSequence = -1L
        currentMutableBounds = null; currentPredictionBounds = null
        incrementalDirtyBounds = null; requiresBoundsDirtyRegion = true
    }

    private fun requireActiveGeneration(generation: Long) = require(generation == activeGeneration)

    private fun boundsFor(contours: List<InkPathData>): InkBounds? {
        var result: InkBounds? = null
        contours.forEach { data ->
            result = result?.union(data.bounds) ?: data.bounds
        }
        return result
    }
}
