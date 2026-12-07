#import "PdfiumBackend.h"

#include "pdfium-adapter/PdfiumDocumentSession.hpp"
#include "pdfium-adapter/PdfiumPageAssembler.hpp"
#include "pdfium-adapter/PdfiumPngImage.hpp"
#include "pdfium-adapter/PdfiumContentWriter.hpp"
#include <cmath>
#include <cstring>
#include <exception>
#include <limits>
#include <string_view>

namespace pdfium = margelo::nitro::inksignpdf::pdfium;

namespace {
NSString *errorName(pdfium::PdfiumErrorCode code) {
  switch (code) {
    case pdfium::PdfiumErrorCode::InvalidInput: return @"invalid_pdf";
    case pdfium::PdfiumErrorCode::InvalidPageIndex: return @"page_not_found";
    case pdfium::PdfiumErrorCode::DocumentOpenFailed: return @"pdf_load_failed";
    case pdfium::PdfiumErrorCode::PageOpenFailed: return @"pdf_page_load_failed";
    case pdfium::PdfiumErrorCode::Closed: return @"operation_cancelled";
    case pdfium::PdfiumErrorCode::LastPageRequired: return @"last_page_required";
    case pdfium::PdfiumErrorCode::InvalidAssemblyCommand: return @"invalid_page_operation";
    case pdfium::PdfiumErrorCode::SaveFailed: return @"pdf_write_failed";
    case pdfium::PdfiumErrorCode::ValidationFailed: return @"pdf_validation_failed";
    case pdfium::PdfiumErrorCode::UnsupportedText: return @"unsupported_text";
    default: return @"pdfium_operation_failed";
  }
}

void report(NSError **error, const pdfium::PdfiumError& failure) {
  if (!error) return;
  NSString *message = [[NSString alloc] initWithBytes:failure.message.data()
                                             length:failure.message.size()
                                           encoding:NSUTF8StringEncoding];
  NSString *name = errorName(failure.code);
  *error = [NSError errorWithDomain:@"InkSignPdf.Pdfium" code:static_cast<NSInteger>(failure.code)
                           userInfo:@{NSLocalizedDescriptionKey:
                               [NSString stringWithFormat:@"%@: %@", name, message ?: @"PDFium operation failed"],
                                      @"code": name}];
}

std::vector<std::uint8_t> ownedBytes(NSData *data) {
  std::vector<std::uint8_t> bytes(data.length);
  if (data.length) std::memcpy(bytes.data(), data.bytes, data.length);
  return bytes;
}
}

@interface InkSignPdfPdfiumPageMetadata ()
- (instancetype)initWithMetadata:(const pdfium::PdfiumPageMetadata&)metadata;
@end
@implementation InkSignPdfPdfiumPageMetadata
- (instancetype)initWithMetadata:(const pdfium::PdfiumPageMetadata&)metadata {
  if ((self = [super init])) {
    _pageIndex = static_cast<NSInteger>(metadata.pageIndex);
    _visibleBox = CGRectMake(metadata.visibleLeft, metadata.visibleBottom,
      metadata.visibleRight - metadata.visibleLeft, metadata.visibleTop - metadata.visibleBottom);
    _mediaBox = CGRectMake(metadata.mediaBoxLeft, metadata.mediaBoxBottom,
                           metadata.mediaBoxRight - metadata.mediaBoxLeft,
                           metadata.mediaBoxTop - metadata.mediaBoxBottom);
    _rotation = metadata.rotation * 90;
    _displaySize = CGSizeMake(metadata.width, metadata.height);
  }
  return self;
}
@end

@interface InkSignPdfPdfiumGlyph ()
- (instancetype)initWithSnapshot:(const pdfium::PdfiumPageAnalysisSnapshot&)snapshot index:(std::size_t)index;
@end
@implementation InkSignPdfPdfiumGlyph
- (instancetype)initWithSnapshot:(const pdfium::PdfiumPageAnalysisSnapshot&)snapshot index:(std::size_t)index {
  if ((self = [super init])) {
    _scalar = static_cast<uint32_t>(snapshot.text[index]);
    _visualRow = snapshot.visualRows[index];
    const auto& bounds = snapshot.characterBounds[index];
    _hasBounds = bounds.has_value();
    _bounds = bounds ? CGRectMake(bounds->left, bounds->top, bounds->right - bounds->left,
                                  bounds->bottom - bounds->top) : CGRectZero;
  }
  return self;
}
@end

@interface InkSignPdfPdfiumRule ()
- (instancetype)initWithSegment:(const pdfium::PdfiumRuleSegment&)segment;
@end
@implementation InkSignPdfPdfiumRule
- (instancetype)initWithSegment:(const pdfium::PdfiumRuleSegment&)segment {
  if ((self = [super init])) {
    _start = CGPointMake(segment.startX, segment.startY);
    _end = CGPointMake(segment.endX, segment.endY);
  }
  return self;
}
@end

@interface InkSignPdfPdfiumAnalysis ()
- (instancetype)initWithMetadata:(const pdfium::PdfiumPageMetadata&)metadata
                        snapshot:(const pdfium::PdfiumPageAnalysisSnapshot&)snapshot;
@end
@implementation InkSignPdfPdfiumAnalysis
- (instancetype)initWithMetadata:(const pdfium::PdfiumPageMetadata&)metadata
                        snapshot:(const pdfium::PdfiumPageAnalysisSnapshot&)snapshot {
  if ((self = [super init])) {
    _metadata = [[InkSignPdfPdfiumPageMetadata alloc] initWithMetadata:metadata];
    NSMutableArray *glyphs = [NSMutableArray arrayWithCapacity:snapshot.text.size()];
    for (std::size_t index = 0; index < snapshot.text.size(); ++index)
      [glyphs addObject:[[InkSignPdfPdfiumGlyph alloc] initWithSnapshot:snapshot index:index]];
    _glyphs = [glyphs copy];
    NSMutableArray *tops = [NSMutableArray arrayWithCapacity:snapshot.visualRowTops.size()];
    NSMutableArray *bottoms = [NSMutableArray arrayWithCapacity:snapshot.visualRowBottoms.size()];
    for (double value : snapshot.visualRowTops) [tops addObject:@(value)];
    for (double value : snapshot.visualRowBottoms) [bottoms addObject:@(value)];
    _rowTops = [tops copy];
    _rowBottoms = [bottoms copy];
    NSMutableArray *rules = [NSMutableArray arrayWithCapacity:snapshot.rules.size()];
    for (const auto& segment : snapshot.rules)
      [rules addObject:[[InkSignPdfPdfiumRule alloc] initWithSegment:segment]];
    _rules = [rules copy];
  }
  return self;
}
@end

@implementation InkSignPdfPdfiumInput
- (instancetype)initWithPdfData:(NSData *)data {
  if ((self = [super init])) { _data = [data copy]; _image = NO; _placement = CGAffineTransformIdentity; }
  return self;
}
- (instancetype)initWithImageData:(NSData *)data pageSize:(CGSize)size
                         rotation:(NSInteger)rotation placement:(CGAffineTransform)placement {
  if ((self = [super init])) {
    _data = [data copy]; _image = YES; _pageSize = size; _rotation = rotation; _placement = placement;
  }
  return self;
}
@end

@implementation InkSignPdfPdfiumExportGlyph
- (instancetype)init {
  if ((self = [super init])) _unicode = @"";
  return self;
}
@end

@implementation InkSignPdfPdfiumExportRun
- (instancetype)init {
  if ((self = [super init])) _glyphs = @[];
  return self;
}
@end

@implementation InkSignPdfPdfiumExportLine
- (instancetype)init {
  if ((self = [super init])) {
    _text = @"";
    _runs = @[];
    _transform = CGAffineTransformIdentity;
  }
  return self;
}
@end

/// Bridge-only access to the packed buffers, consumed without NSNumber boxing.
@interface InkSignPdfPdfiumExportPath ()
- (const std::vector<std::int32_t> &)packedTypes;
- (const std::vector<float> &)packedCoordinates;
@end

@implementation InkSignPdfPdfiumExportPath {
  std::vector<std::int32_t> _types;
  std::vector<float> _points;
}
- (void)append:(std::int32_t)type end:(CGPoint)end control1:(CGPoint)c1 control2:(CGPoint)c2 {
  _types.push_back(type);
  for (CGPoint point : {end, c1, c2}) {
    _points.push_back(static_cast<float>(point.x));
    _points.push_back(static_cast<float>(point.y));
  }
}
- (void)moveTo:(CGPoint)point { [self append:0 end:point control1:CGPointZero control2:CGPointZero]; }
- (void)lineTo:(CGPoint)point { [self append:1 end:point control1:CGPointZero control2:CGPointZero]; }
- (void)cubicTo:(CGPoint)end control1:(CGPoint)control1 control2:(CGPoint)control2 {
  [self append:2 end:end control1:control1 control2:control2];
}
- (void)close { [self append:3 end:CGPointZero control1:CGPointZero control2:CGPointZero]; }
- (NSArray<NSNumber *> *)commandTypes {
  NSMutableArray<NSNumber *> *result = [NSMutableArray arrayWithCapacity:_types.size()];
  for (std::int32_t type : _types) [result addObject:@(type)];
  return result;
}
- (NSArray<NSNumber *> *)coordinates {
  NSMutableArray<NSNumber *> *result = [NSMutableArray arrayWithCapacity:_points.size()];
  for (float value : _points) [result addObject:@(value)];
  return result;
}
- (const std::vector<std::int32_t> &)packedTypes { return _types; }
- (const std::vector<float> &)packedCoordinates { return _points; }
@end

@implementation InkSignPdfPdfiumBackend
+ (NSData *)encodeGrayscalePng:(NSData *)pixels width:(NSInteger)width
                        height:(NSInteger)height rowStride:(NSInteger)rowStride
                         error:(NSError **)error {
  try {
    if (width <= 0 || width > 8192 || height <= 0 || height > 8192 || rowStride <= 0) {
      report(error, {pdfium::PdfiumErrorCode::InvalidInput, "Grayscale PNG dimensions are invalid"});
      return nil;
    }
    std::vector<std::uint8_t> png;
    auto result = pdfium::encodeGrayscalePng4(
        {static_cast<const std::uint8_t*>(pixels.bytes), pixels.length},
        static_cast<int>(width), static_cast<int>(height), rowStride, 1, png);
    if (!result) { report(error, result); return nil; }
    return [NSData dataWithBytes:png.data() length:png.size()];
  } catch (const std::exception& exception) {
    report(error, {pdfium::PdfiumErrorCode::MutationFailed, exception.what()});
    return nil;
  }
}

+ (NSData *)writeData:(NSData *)data
                pages:(NSArray<InkSignPdfPdfiumPageMetadata *> *)pages
            rotations:(NSArray<NSNumber *> *)rotations
                paths:(NSArray<InkSignPdfPdfiumExportPath *> *)paths
                lines:(NSArray<InkSignPdfPdfiumExportLine *> *)lines
                fonts:(NSArray<NSData *> *)fonts
                error:(NSError **)error {
  try {
    auto invalid = [&](const char *message) -> NSData * {
      report(error, {pdfium::PdfiumErrorCode::InvalidInput, message});
      return nil;
    };
    const auto maxIndex = std::numeric_limits<std::int32_t>::max();
    if (data.length > maxIndex || pages.count > maxIndex || lines.count > maxIndex ||
        rotations.count != pages.count) return invalid("Invalid export snapshot size");
    auto indexFits = [maxIndex](NSInteger value) { return value >= 0 && value <= maxIndex; };
    pdfium::PdfiumContentInput input;
    input.pathCommandOffsets.push_back(0);
    for (NSUInteger index = 0; index < pages.count; ++index) {
      const auto page = pages[index];
      const NSInteger rotation = rotations[index].integerValue;
      if (page.pageIndex != static_cast<NSInteger>(index) || rotation < 0 || rotation > 270 ||
          rotation % 90 != 0) return invalid("Invalid export page order or rotation");
      input.pageIndices.push_back(static_cast<std::int32_t>(index));
      input.pageRotations.push_back(static_cast<std::int32_t>(rotation / 90));
      input.pageDimensions.push_back(rotation % 180 ? page.visibleBox.size.height : page.visibleBox.size.width);
      input.pageDimensions.push_back(rotation % 180 ? page.visibleBox.size.width : page.visibleBox.size.height);
    }
    for (NSData *font in fonts) {
      input.fontResources.push_back(ownedBytes(font));
      // An exact CoreText face is mandatory; no standard-font substitution.
      input.explicitFontSelections.push_back(1);
    }
    for (InkSignPdfPdfiumExportPath *path in paths) {
      const auto &types = [path packedTypes];
      const auto &coordinates = [path packedCoordinates];
      if (!indexFits(path.pageIndex) ||
          input.pathCommandTypes.size() + types.size() > static_cast<std::size_t>(maxIndex))
        return invalid("Invalid export path buffers");
      input.pathPageIndices.push_back(static_cast<std::int32_t>(path.pageIndex));
      input.pathColors.push_back(static_cast<std::int32_t>(path.color));
      input.pathCommandTypes.insert(input.pathCommandTypes.end(), types.begin(), types.end());
      input.pathCoordinates.insert(input.pathCoordinates.end(), coordinates.begin(), coordinates.end());
      input.pathCommandOffsets.push_back(static_cast<std::int32_t>(input.pathCommandTypes.size()));
    }
    auto utf16 = [](NSString *value) {
      std::u16string result(value.length, 0);
      [value getCharacters:reinterpret_cast<unichar *>(result.data()) range:NSMakeRange(0, value.length)];
      return result;
    };
    input.positionedLines.reserve(lines.count);
    for (InkSignPdfPdfiumExportLine *line in lines) {
      if (!indexFits(line.pageIndex) || line.text.length > static_cast<NSUInteger>(maxIndex))
        return invalid("Invalid export text line");
      pdfium::PdfiumPositionedLine positioned;
      positioned.pageIndex = static_cast<std::int32_t>(line.pageIndex);
      positioned.text = utf16(line.text);
      positioned.baseRightToLeft = line.baseRightToLeft;
      positioned.color = static_cast<std::int32_t>(line.color);
      const auto matrix = line.transform;
      positioned.transform = {
          static_cast<float>(matrix.a), static_cast<float>(matrix.b), static_cast<float>(matrix.c),
          static_cast<float>(matrix.d), static_cast<float>(matrix.tx), static_cast<float>(matrix.ty)};
      positioned.runs.reserve(line.runs.count);
      for (InkSignPdfPdfiumExportRun *run in line.runs) {
        if (!indexFits(run.fontIndex) || run.sourceRange.location > line.text.length ||
            run.sourceRange.length > line.text.length - run.sourceRange.location)
          return invalid("Invalid export text range");
        pdfium::PdfiumPositionedRun positionedRun;
        positionedRun.sourceStart = static_cast<std::uint32_t>(run.sourceRange.location);
        positionedRun.sourceLength = static_cast<std::uint32_t>(run.sourceRange.length);
        positionedRun.fontIndex = static_cast<std::int32_t>(run.fontIndex);
        positionedRun.fontSize = static_cast<float>(run.fontSize);
        positionedRun.glyphs.reserve(run.glyphs.count);
        for (InkSignPdfPdfiumExportGlyph *glyph in run.glyphs) {
          if (glyph.sourceOffset < static_cast<NSInteger>(run.sourceRange.location) ||
              static_cast<NSUInteger>(glyph.sourceOffset) >= NSMaxRange(run.sourceRange))
            return invalid("Invalid export glyph cluster");
          positionedRun.glyphs.push_back({
              static_cast<std::uint32_t>(glyph.sourceOffset - run.sourceRange.location),
              positionedRun.glyphs.size(), glyph.glyphID, utf16(glyph.unicode),
              static_cast<float>(glyph.position.x), static_cast<float>(glyph.position.y)});
        }
        positioned.runs.push_back(std::move(positionedRun));
      }
      input.positionedLines.push_back(std::move(positioned));
    }
    std::vector<std::uint8_t> output;
    const auto failure = pdfium::PdfiumContentWriter::write(ownedBytes(data), input, {}, output);
    if (!failure) { report(error, failure); return nil; }
    return [NSData dataWithBytes:output.data() length:output.size()];
  } catch (const std::exception& exception) {
    report(error, {pdfium::PdfiumErrorCode::MutationFailed, exception.what()});
    return nil;
  }
}

+ (NSArray<InkSignPdfPdfiumPageMetadata *> *)assembleData:(NSData *)data
                                               operation:(InkSignPdfPdfiumAssemblyOperation)operation
                                                  inputs:(NSArray<InkSignPdfPdfiumInput *> *)inputs
                                               pageIndex:(NSInteger)pageIndex
                                        destinationIndex:(NSInteger)destinationIndex
                                               outputURL:(NSURL *)outputURL error:(NSError **)error {
  try {
    if (!outputURL.isFileURL || pageIndex < 0 || destinationIndex < 0) {
      report(error, {pdfium::PdfiumErrorCode::InvalidAssemblyCommand, "Invalid assembly indices or output URL"});
      return nil;
    }
    pdfium::PdfiumPageAssemblyCommand command;
    switch (operation) {
      case InkSignPdfPdfiumAssemblyOperationCreate: command.operation = pdfium::PdfiumPageAssemblyOperation::Create; break;
      case InkSignPdfPdfiumAssemblyOperationAppend: command.operation = pdfium::PdfiumPageAssemblyOperation::Append; break;
      case InkSignPdfPdfiumAssemblyOperationRemove: command.operation = pdfium::PdfiumPageAssemblyOperation::Remove; break;
      case InkSignPdfPdfiumAssemblyOperationMove: command.operation = pdfium::PdfiumPageAssemblyOperation::Move; break;
      default:
        report(error, {pdfium::PdfiumErrorCode::InvalidAssemblyCommand, "Unknown assembly operation"});
        return nil;
    }
    command.pageIndex = static_cast<std::size_t>(pageIndex);
    command.destinationIndex = static_cast<std::size_t>(destinationIndex);
    for (InkSignPdfPdfiumInput *source in inputs) {
      pdfium::PdfiumAppendInput input;
      input.type = source.image ? pdfium::PdfiumAppendInputType::Image : pdfium::PdfiumAppendInputType::Pdf;
      input.bytes = ownedBytes(source.data);
      input.pageWidth = source.pageSize.width;
      input.pageHeight = source.pageSize.height;
      if (source.image && (source.rotation < 0 || source.rotation > 270 || source.rotation % 90 != 0)) {
        report(error, {pdfium::PdfiumErrorCode::InvalidInput, "Invalid image page rotation"});
        return nil;
      }
      input.rotation = static_cast<int>(source.rotation / 90);
      const auto transform = source.placement;
      input.placement = {transform.a, transform.b, transform.c, transform.d, transform.tx, transform.ty};
      command.appendInputs.push_back(std::move(input));
    }
    auto result = pdfium::PdfiumPageAssembler::assemble(data ? ownedBytes(data) : std::vector<std::uint8_t>{},
      std::move(command), outputURL.path.fileSystemRepresentation);
    if (!result) { report(error, result.error); return nil; }
    NSMutableArray *pages = [NSMutableArray arrayWithCapacity:result.pages.size()];
    for (const auto& metadata : result.pages)
      [pages addObject:[[InkSignPdfPdfiumPageMetadata alloc] initWithMetadata:metadata]];
    return [pages copy];
  } catch (const std::exception& exception) {
    report(error, {pdfium::PdfiumErrorCode::MutationFailed, exception.what()});
    return nil;
  }
}

+ (NSArray<InkSignPdfPdfiumPageMetadata *> *)inspectData:(NSData *)data error:(NSError **)error {
  try {
    auto opened = pdfium::PdfiumDocumentSession::open(ownedBytes(data));
    if (!opened) { report(error, opened.error); return nil; }
    NSMutableArray *pages = [NSMutableArray arrayWithCapacity:opened.session->pageCount()];
    for (std::size_t index = 0; index < opened.session->pageCount(); ++index) {
      pdfium::PdfiumPageMetadata metadata;
      const auto result = opened.session->inspectPage(index, metadata);
      if (!result) { report(error, result); return nil; }
      [pages addObject:[[InkSignPdfPdfiumPageMetadata alloc] initWithMetadata:metadata]];
    }
    return [pages copy];
  } catch (const std::exception& exception) {
    report(error, {pdfium::PdfiumErrorCode::MutationFailed, exception.what()});
    return nil;
  }
}

+ (NSArray<InkSignPdfPdfiumAnalysis *> *)analyzeData:(NSData *)data
                                       pageIndices:(NSArray<NSNumber *> *)indices error:(NSError **)error {
  try {
    auto opened = pdfium::PdfiumDocumentSession::open(ownedBytes(data));
    if (!opened) { report(error, opened.error); return nil; }
    NSMutableArray *allIndices = nil;
    if (!indices) {
      allIndices = [NSMutableArray arrayWithCapacity:opened.session->pageCount()];
      for (std::size_t index = 0; index < opened.session->pageCount(); ++index) [allIndices addObject:@(index)];
      indices = allIndices;
    }
    NSMutableArray *pages = [NSMutableArray arrayWithCapacity:indices.count];
    for (NSNumber *value in indices) {
      const double index = value.doubleValue;
      if (!std::isfinite(index) || index < 0 || std::floor(index) != index || index >= opened.session->pageCount()) {
        report(error, {pdfium::PdfiumErrorCode::InvalidPageIndex, "The page index is outside this document"});
        return nil;
      }
      pdfium::PdfiumPageMetadata metadata;
      auto result = opened.session->inspectPage(static_cast<std::size_t>(index), metadata);
      if (!result) { report(error, result); return nil; }
      pdfium::PdfiumPageAnalysisSnapshot snapshot;
      result = opened.session->preparePageAnalysis(static_cast<std::size_t>(index), snapshot);
      if (!result) { report(error, result); return nil; }
      pdfium::projectVisiblePageAnalysis(snapshot);
      [pages addObject:[[InkSignPdfPdfiumAnalysis alloc] initWithMetadata:metadata snapshot:snapshot]];
    }
    return [pages copy];
  } catch (const std::exception& exception) {
    report(error, {pdfium::PdfiumErrorCode::MutationFailed, exception.what()});
    return nil;
  }
}
@end
