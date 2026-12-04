#include "InkEngineJni.hpp"

#include <cstring>
#include <array>
#include <limits>
#include <new>

#include "tracing/PerfettoTrace.hpp"

namespace margelo::nitro::inksignpdf {

namespace {

using detail::ScopedPerfettoTrace;

constexpr std::uint32_t kFrameMagic = 0x4E534546;  // "NSEF"
constexpr std::uint32_t kFrameVersion = 16;
// 48 bytes of frame fields, 40 bytes of dirty bounds, 408 of diagnostics.
constexpr std::size_t kFrameHeaderBytes = 496;
// p0, c1, c2, p3 as floats; source ranges travel only in contour records.
constexpr std::size_t kCubicSegmentBytes = sizeof(float) * 8;
constexpr std::size_t kContourRecordBytes = sizeof(std::uint64_t) * 4 + sizeof(std::uint32_t) * 2;
constexpr jint kInvalidFrameBuffer = -InkEngineStatusInvalidInput;
constexpr jint kFrameSizeOverflow = -InkEngineStatusException;
constexpr jint kMutationErrorBase = -1000;
constexpr std::size_t kInputValueCount = 6;
constexpr std::size_t kInputBytes = kInputValueCount * sizeof(double);
constexpr std::size_t kMaxRealInputs = INK_ENGINE_MAX_REAL_INPUT_BATCH;
constexpr std::size_t kMaxPredictedInputs = 64;

struct InputValues {
  double x;
  double y;
  double time;
  double pressure;
  double tilt;
  double orientation;
};
static_assert(sizeof(InputValues) == kInputBytes);

constexpr double kMillisToSeconds = 0.001;

InkEngineInput makeInput(const InputValues& values) noexcept {
  return {.x = values.x,
          .y = values.y,
          .time = values.time * kMillisToSeconds,
          .pressure = values.pressure,
          .tilt = values.tilt,
          .orientation = values.orientation};
}

bool checkedAdd(std::size_t left, std::size_t right, std::size_t& result) {
  if (right > std::numeric_limits<std::size_t>::max() - left) return false;
  result = left + right;
  return true;
}

bool checkedSegmentBytes(std::size_t count, std::size_t& result) {
  if (count > std::numeric_limits<std::size_t>::max() /
                  kCubicSegmentBytes) {
    return false;
  }
  result = count * kCubicSegmentBytes;
  return true;
}

bool checkedFrameBytes(
    const InkEngineFrameView& frame,
    std::size_t& result) {
  std::size_t segmentCount = 0;
  if (!checkedAdd(segmentCount, frame.segmentCount, segmentCount)) return false;
  std::size_t contourBytes = 0;
  if (frame.contourCount > std::numeric_limits<std::size_t>::max() /
          kContourRecordBytes ||
      !checkedAdd(0, frame.contourCount * kContourRecordBytes, contourBytes))
    return false;

  std::size_t segmentBytes = 0;
  if (!checkedSegmentBytes(segmentCount, segmentBytes) ||
      !checkedAdd(kFrameHeaderBytes, segmentBytes, result) ||
      !checkedAdd(result, contourBytes, result)) {
    return false;
  }
  return true;
}

template <typename Value>
void writeValue(std::uint8_t*& cursor, Value value) noexcept {
  std::memcpy(cursor, &value, sizeof(Value));
  cursor += sizeof(Value);
}

void writeSegments(std::uint8_t*& cursor,
                   const InkEngineCubicSegment* segments,
                   std::size_t count) noexcept {
  // Android paths are float, so narrowing here halves the copied bytes.
  for (std::size_t index = 0; index < count; ++index) {
    const auto& segment = segments[index];
    const float values[] = {
        static_cast<float>(segment.p0.x), static_cast<float>(segment.p0.y),
        static_cast<float>(segment.c1.x), static_cast<float>(segment.c1.y),
        static_cast<float>(segment.c2.x), static_cast<float>(segment.c2.y),
        static_cast<float>(segment.p3.x), static_cast<float>(segment.p3.y)};
    static_assert(sizeof(values) == kCubicSegmentBytes);
    std::memcpy(cursor, values, sizeof(values));
    cursor += sizeof(values);
  }
}

void serializeFrame(
    const InkEngineFrameView& frame,
    std::uint8_t* destination) noexcept {
  std::uint8_t* cursor = destination;
  writeValue(cursor, kFrameMagic);
  writeValue(cursor, kFrameVersion);
  writeValue(cursor, frame.type);
  writeValue(cursor, std::uint32_t{0});
  writeValue(cursor, frame.revision);
  writeValue(cursor, frame.committedPointCount);
  writeValue(cursor, static_cast<std::uint64_t>(frame.segmentCount));
  writeValue(cursor, static_cast<std::uint64_t>(frame.contourCount));
  writeValue(cursor, frame.dirtyKind);
  writeValue(cursor, std::uint32_t{0});
  writeValue(cursor, frame.dirtyMin.x);
  writeValue(cursor, frame.dirtyMin.y);
  writeValue(cursor, frame.dirtyMax.x);
  writeValue(cursor, frame.dirtyMax.y);
  const auto& diagnostics = frame.diagnostics;
  writeValue(cursor, diagnostics.validityFlags);
  writeValue(cursor, static_cast<std::uint32_t>(diagnostics.suppressionReason));
  writeValue(cursor, diagnostics.queuedRealInputCount);
  writeValue(cursor, diagnostics.processedRealInputCount);
  writeValue(cursor, diagnostics.queuedPredictedInputCount);
  writeValue(cursor, diagnostics.processedPredictedInputCount);
  writeValue(cursor, diagnostics.stableModeledInputCount);
  writeValue(cursor, diagnostics.realModeledInputCount);
  writeValue(cursor, diagnostics.fullModeledInputCount);
  writeValue(cursor, diagnostics.realMovingSpeed);
  writeValue(cursor, diagnostics.realNormalizedSpeed);
  writeValue(cursor, diagnostics.predictedMovingSpeed);
  writeValue(cursor, diagnostics.predictedNormalizedSpeed);
  const InkEnginePoint points[] = {
      {diagnostics.latestRealRawInput.x, diagnostics.latestRealRawInput.y},
      {diagnostics.latestPlatformPredictedRawInput.x,
       diagnostics.latestPlatformPredictedRawInput.y},
      {diagnostics.stableModeledTip.x, diagnostics.stableModeledTip.y},
      {diagnostics.realModeledTip.x, diagnostics.realModeledTip.y},
      {diagnostics.predictedModeledEndpoint.x,
       diagnostics.predictedModeledEndpoint.y},
      {diagnostics.terminalLeftEndpoint.x, diagnostics.terminalLeftEndpoint.y},
      {diagnostics.terminalRightEndpoint.x, diagnostics.terminalRightEndpoint.y},
      {diagnostics.renderedPredictionEndpoint.x,
       diagnostics.renderedPredictionEndpoint.y},
  };
  for (const auto& point : points) {
    writeValue(cursor, point.x);
    writeValue(cursor, point.y);
  }
  writeValue(cursor, diagnostics.latestRealRawTime);
  writeValue(cursor, diagnostics.latestPlatformPredictedRawTime);
  writeValue(cursor, diagnostics.stableModeledTime);
  writeValue(cursor, diagnostics.realModeledTime);
  writeValue(cursor, diagnostics.predictedModeledTime);
  writeValue(cursor, diagnostics.renderedPredictionTime);
  writeValue(cursor, diagnostics.realElapsedTime);
  writeValue(cursor, diagnostics.fullElapsedTime);
  writeValue(cursor, diagnostics.completeElapsedTime);
  writeValue(cursor, diagnostics.inputAgeAtReplacement);
  writeValue(cursor, diagnostics.platformPredictionTemporalLead);
  writeValue(cursor, diagnostics.modeledPredictionTemporalLead);
  writeValue(cursor, diagnostics.renderedPredictionTemporalLead);
  writeValue(cursor, diagnostics.platformPredictionLongitudinalLead);
  writeValue(cursor, diagnostics.modeledPredictionLongitudinalLead);
  writeValue(cursor, diagnostics.renderedPredictionLongitudinalLead);
  writeValue(cursor, diagnostics.platformPredictionLateralError);
  writeValue(cursor, diagnostics.modeledPredictionLateralError);
  writeValue(cursor, diagnostics.renderedPredictionLateralError);
  writeValue(cursor, diagnostics.modelDurationNanos);
  writeValue(cursor, diagnostics.geometryDurationNanos);
  writeValue(cursor, diagnostics.rendererReplacementDurationNanos);
  writeValue(cursor, diagnostics.rendererDrawDurationNanos);
  writeSegments(cursor, frame.segments, frame.segmentCount);
  for (std::size_t index = 0; index < frame.contourCount; ++index) {
    const auto& contour = frame.contours[index];
    writeValue(cursor, static_cast<std::uint64_t>(contour.segmentStart));
    writeValue(cursor, static_cast<std::uint64_t>(contour.segmentCount));
    writeValue(cursor, static_cast<std::uint64_t>(contour.sourceStart));
    writeValue(cursor, static_cast<std::uint64_t>(contour.sourceEnd));
    writeValue(cursor, contour.closed ? std::uint32_t{1} : std::uint32_t{0});
    writeValue(cursor, std::uint32_t{0});
  }
}

jint toJInt(std::size_t value) noexcept {
  constexpr auto max = static_cast<std::size_t>(std::numeric_limits<jint>::max());
  return value > max ? kFrameSizeOverflow : static_cast<jint>(value);
}

// Decodes count packed millisecond inputs from a direct buffer.
bool readInputs(jni::alias_ref<jni::JByteBuffer> buffer, std::size_t count,
                InkEngineInput* destination) noexcept {
  if (count == 0) return true;
  if (buffer == nullptr) return false;
  auto* environment = jni::Environment::current();
  const auto capacity = environment->GetDirectBufferCapacity(buffer.get());
  const auto* source = static_cast<const std::uint8_t*>(
      environment->GetDirectBufferAddress(buffer.get()));
  if (capacity < 0 || source == nullptr ||
      static_cast<std::size_t>(capacity) < count * kInputBytes) {
    return false;
  }
  for (std::size_t index = 0; index < count; ++index) {
    InputValues values{};
    std::memcpy(&values, source + index * kInputBytes, kInputBytes);
    destination[index] = makeInput(values);
  }
  return true;
}

}  // namespace

JInkEngine::JInkEngine()
    : engine_(ink_engine_create()) {
  if (engine_ == nullptr) throw std::bad_alloc();
}

JInkEngine::~JInkEngine() { close(); }

jint JInkEngine::configurePen(
    jdouble minWidth,
    jdouble maxWidth,
    jdouble smoothing,
    jdouble logicalDisplayUnitsPerPageUnit) noexcept {
  return ink_engine_configure_pen(
      engine_, minWidth, maxWidth, smoothing,
      logicalDisplayUnitsPerPageUnit);
}

void JInkEngine::cancel() noexcept {
  ink_engine_cancel(engine_);
}

namespace {

jint copyFrameImpl(
    InkEngineRef engine,
    jni::alias_ref<jni::JByteBuffer> buffer) noexcept {
  const auto* frame = ink_engine_frame(engine);
  if (frame == nullptr) return kInvalidFrameBuffer;

  std::size_t requiredBytes = 0;
  if (!checkedFrameBytes(*frame, requiredBytes)) return kFrameSizeOverflow;
  const auto required = toJInt(requiredBytes);
  if (required < 0) return required;
  if (buffer == nullptr) return kInvalidFrameBuffer;

  auto* environment = jni::Environment::current();
  const auto capacity = environment->GetDirectBufferCapacity(buffer.get());
  auto* destination = static_cast<std::uint8_t*>(
      environment->GetDirectBufferAddress(buffer.get()));
  if (capacity < 0 || destination == nullptr) return kInvalidFrameBuffer;
  if (capacity < required) return required;

  serializeFrame(*frame, destination);
  detail::perfettoCounter("InkSign C++ serialized frame bytes", requiredBytes);
  return 0;
}

}  // namespace

jint JInkEngine::copyFrame(
    jni::alias_ref<jni::JByteBuffer> buffer) noexcept {
  ScopedPerfettoTrace trace("InkSign/C++ frame copy");
  return copyFrameImpl(engine_, buffer);
}

jint JInkEngine::mutateAndCopy(
    jint operation,
    jdouble x,
    jdouble y,
    jdouble time,
    jdouble pressure,
    jdouble tilt,
    jdouble orientation,
    jni::alias_ref<jni::JByteBuffer> buffer) noexcept {
  ScopedPerfettoTrace trace("InkSign/C++ mutate+frame");
  const auto input = makeInput({x, y, time, pressure, tilt, orientation});
  jint status = InkEngineStatusInvalidInput;
  switch (operation) {
    case 0:
      status = ink_engine_begin(engine_, input);
      break;
    case 1:
      status = ink_engine_update(engine_, input);
      break;
    case 2:
      status = ink_engine_end(engine_, input);
      break;
    default:
      return kMutationErrorBase - InkEngineStatusInvalidInput;
  }
  if (status != InkEngineStatusOk) {
    return kMutationErrorBase - status;
  }
  ScopedPerfettoTrace frameTrace("InkSign/C++ frame copy");
  return copyFrameImpl(engine_, buffer);
}

jint JInkEngine::mutateBatchAndCopy(
    jint operation,
    jni::alias_ref<jni::JByteBuffer> inputBuffer,
    jint inputCount,
    jni::alias_ref<jni::JByteBuffer> buffer) noexcept {
  ScopedPerfettoTrace trace("InkSign/C++ real batch mutation");
  std::array<InkEngineInput, kMaxRealInputs> inputs{};
  if (inputCount <= 0 || static_cast<std::size_t>(inputCount) > kMaxRealInputs ||
      (operation != INK_ENGINE_BATCH_OPERATION_UPDATE &&
       operation != INK_ENGINE_BATCH_OPERATION_END) ||
      inputBuffer == nullptr ||
      !readInputs(inputBuffer, static_cast<std::size_t>(inputCount), inputs.data())) {
    return kMutationErrorBase - InkEngineStatusInvalidInput;
  }

  const auto status = ink_engine_mutate_batch(
      engine_, static_cast<std::uint32_t>(operation), inputs.data(),
      static_cast<std::size_t>(inputCount));
  if (status != InkEngineStatusOk) return kMutationErrorBase - status;
  ScopedPerfettoTrace frameTrace("InkSign/C++ frame copy");
  return copyFrameImpl(engine_, buffer);
}

jint JInkEngine::replacePredictedInputs(
    jni::alias_ref<jni::JByteBuffer> inputBuffer,
    jint inputCount,
    jdouble currentTime,
    jni::alias_ref<jni::JByteBuffer> buffer) noexcept {
  ScopedPerfettoTrace trace("InkSign/C++ replace prediction");
  std::array<InkEngineInput, kMaxPredictedInputs> inputs{};
  if (inputCount < 0 || static_cast<std::size_t>(inputCount) > kMaxPredictedInputs ||
      inputBuffer == nullptr ||
      !readInputs(inputBuffer, static_cast<std::size_t>(inputCount), inputs.data())) {
    return kMutationErrorBase - InkEngineStatusInvalidInput;
  }

  const auto status = ink_engine_replace_predicted_inputs(
      engine_, inputs.data(), static_cast<std::size_t>(inputCount),
      currentTime * kMillisToSeconds);
  if (status != InkEngineStatusOk) {
    return kMutationErrorBase - status;
  }
  ScopedPerfettoTrace frameTrace("InkSign/C++ frame copy");
  return copyFrameImpl(engine_, buffer);
}

jint JInkEngine::mutateBatchWithPredictionAndCopy(
    jni::alias_ref<jni::JByteBuffer> realBuffer,
    jint realCount,
    jni::alias_ref<jni::JByteBuffer> predictedBuffer,
    jint predictedCount,
    jdouble currentTime,
    jni::alias_ref<jni::JByteBuffer> buffer) noexcept {
  ScopedPerfettoTrace trace("InkSign/C++ real batch + prediction");
  std::array<InkEngineInput, kMaxRealInputs> real{};
  std::array<InkEngineInput, kMaxPredictedInputs> predicted{};
  if (realCount <= 0 || static_cast<std::size_t>(realCount) > kMaxRealInputs ||
      predictedCount < 0 ||
      static_cast<std::size_t>(predictedCount) > kMaxPredictedInputs ||
      realBuffer == nullptr ||
      !readInputs(realBuffer, static_cast<std::size_t>(realCount), real.data()) ||
      !readInputs(predictedBuffer, static_cast<std::size_t>(predictedCount),
                  predicted.data())) {
    return kMutationErrorBase - InkEngineStatusInvalidInput;
  }
  const auto status = ink_engine_mutate_batch_with_prediction(
      engine_, real.data(), static_cast<std::size_t>(realCount),
      predicted.data(), static_cast<std::size_t>(predictedCount),
      currentTime * kMillisToSeconds);
  if (status != InkEngineStatusOk) return kMutationErrorBase - status;
  ScopedPerfettoTrace frameTrace("InkSign/C++ frame copy");
  return copyFrameImpl(engine_, buffer);
}

jint JInkEngine::republishRealContoursAndCopy(
    jni::alias_ref<jni::JByteBuffer> buffer) noexcept {
  ScopedPerfettoTrace trace("InkSign/C++ republish real contours");
  const auto status = ink_engine_republish_real_contours(engine_);
  if (status != InkEngineStatusOk) return kMutationErrorBase - status;
  return copyFrameImpl(engine_, buffer);
}

void JInkEngine::close() noexcept {
  if (engine_ == nullptr) return;
  ink_engine_destroy(engine_);
  engine_ = nullptr;
}

void JInkEngine::registerNatives() {
  registerHybrid({
      makeNativeMethod("initHybrid", JInkEngine::initHybrid),
      makeNativeMethod(
          "configurePenNative", JInkEngine::configurePen),
      makeNativeMethod("cancelNative", JInkEngine::cancel),
      makeNativeMethod("copyFrameNative", JInkEngine::copyFrame),
      makeNativeMethod(
          "mutateAndCopyNative", JInkEngine::mutateAndCopy),
      makeNativeMethod(
          "mutateBatchAndCopyNative", JInkEngine::mutateBatchAndCopy),
      makeNativeMethod(
          "replacePredictedInputsNative",
          JInkEngine::replacePredictedInputs),
      makeNativeMethod(
          "mutateBatchWithPredictionAndCopyNative",
          JInkEngine::mutateBatchWithPredictionAndCopy),
      makeNativeMethod(
          "republishRealContoursAndCopyNative",
          JInkEngine::republishRealContoursAndCopy),
      makeNativeMethod("closeNative", JInkEngine::close),
  });
}

}  // namespace margelo::nitro::inksignpdf
