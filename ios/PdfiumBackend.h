#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>

NS_ASSUME_NONNULL_BEGIN

/// Owned values only; callers invoke the backend on their serial PDF queue.
@interface InkSignPdfPdfiumPageMetadata : NSObject
@property(nonatomic, readonly) NSInteger pageIndex;
@property(nonatomic, readonly) CGRect mediaBox;
@property(nonatomic, readonly) CGRect visibleBox;
@property(nonatomic, readonly) NSInteger rotation;
@property(nonatomic, readonly) CGSize displaySize;
@end

/// Detached export values built and consumed on the serial PDF queue during one write.
/// Positions are layout-local; sourceOffset is a UTF-16 offset in the line text.
@interface InkSignPdfPdfiumExportGlyph : NSObject
@property(nonatomic) uint32_t glyphID;
@property(nonatomic) NSInteger sourceOffset;
@property(nonatomic, copy) NSString *unicode;
@property(nonatomic) CGPoint position;
@end

/// One CoreText run with its resolved font and size.
@interface InkSignPdfPdfiumExportRun : NSObject
@property(nonatomic) NSRange sourceRange;
@property(nonatomic) NSInteger fontIndex;
@property(nonatomic) CGFloat fontSize;
@property(nonatomic, copy) NSArray<InkSignPdfPdfiumExportGlyph *> *glyphs;
@end

/// One complete logical line; runs are in visual order and cover the text.
@interface InkSignPdfPdfiumExportLine : NSObject
@property(nonatomic) NSInteger pageIndex;
@property(nonatomic, copy) NSString *text;
@property(nonatomic) BOOL baseRightToLeft;
@property(nonatomic) uint32_t color;
@property(nonatomic) CGAffineTransform transform;
@property(nonatomic, copy) NSArray<InkSignPdfPdfiumExportRun *> *runs;
@end

@interface InkSignPdfPdfiumExportPath : NSObject
@property(nonatomic) NSInteger pageIndex;
@property(nonatomic) uint32_t color;
/// Packed writer commands, appended only through the builder methods below.
@property(nonatomic, readonly) NSArray<NSNumber *> *commandTypes;
/// Six coordinates per command: x, y, c1x, c1y, c2x, c2y (end point first).
@property(nonatomic, readonly) NSArray<NSNumber *> *coordinates;
- (void)moveTo:(CGPoint)point NS_SWIFT_NAME(move(to:));
- (void)lineTo:(CGPoint)point NS_SWIFT_NAME(line(to:));
- (void)cubicTo:(CGPoint)end control1:(CGPoint)control1 control2:(CGPoint)control2
    NS_SWIFT_NAME(cubic(to:control1:control2:));
- (void)close;
@end

@interface InkSignPdfPdfiumGlyph : NSObject
@property(nonatomic, readonly) uint32_t scalar;
@property(nonatomic, readonly) BOOL hasBounds;
@property(nonatomic, readonly) CGRect bounds;
@property(nonatomic, readonly) NSInteger visualRow;
@end

@interface InkSignPdfPdfiumRule : NSObject
@property(nonatomic, readonly) CGPoint start;
@property(nonatomic, readonly) CGPoint end;
@end

@interface InkSignPdfPdfiumAnalysis : NSObject
@property(nonatomic, readonly, strong) InkSignPdfPdfiumPageMetadata *metadata;
@property(nonatomic, readonly, copy) NSArray<InkSignPdfPdfiumGlyph *> *glyphs;
@property(nonatomic, readonly, copy) NSArray<NSNumber *> *rowTops;
@property(nonatomic, readonly, copy) NSArray<NSNumber *> *rowBottoms;
@property(nonatomic, readonly, copy) NSArray<InkSignPdfPdfiumRule *> *rules;
@end

typedef NS_ENUM(NSInteger, InkSignPdfPdfiumAssemblyOperation) {
  InkSignPdfPdfiumAssemblyOperationCreate,
  InkSignPdfPdfiumAssemblyOperationAppend,
  InkSignPdfPdfiumAssemblyOperationRemove,
  InkSignPdfPdfiumAssemblyOperationMove
};

@interface InkSignPdfPdfiumInput : NSObject
@property(nonatomic, readonly, copy) NSData *data;
@property(nonatomic, readonly) BOOL image;
@property(nonatomic, readonly) CGSize pageSize;
@property(nonatomic, readonly) NSInteger rotation;
@property(nonatomic, readonly) CGAffineTransform placement;
- (instancetype)initWithPdfData:(NSData *)data NS_SWIFT_NAME(init(pdfData:));
- (instancetype)initWithImageData:(NSData *)data pageSize:(CGSize)size
                         rotation:(NSInteger)rotation placement:(CGAffineTransform)placement
    NS_SWIFT_NAME(init(imageData:pageSize:rotation:placement:));
@end

@interface InkSignPdfPdfiumBackend : NSObject
+ (nullable NSData *)encodeGrayscalePng:(NSData *)pixels width:(NSInteger)width
                                height:(NSInteger)height rowStride:(NSInteger)rowStride
                                 error:(NSError * _Nullable * _Nullable)error
    NS_SWIFT_NAME(encodeGrayscalePng(pixels:width:height:rowStride:));
+ (nullable NSData *)writeData:(NSData *)data
                         pages:(NSArray<InkSignPdfPdfiumPageMetadata *> *)pages
                     rotations:(NSArray<NSNumber *> *)rotations
                         paths:(NSArray<InkSignPdfPdfiumExportPath *> *)paths
                         lines:(NSArray<InkSignPdfPdfiumExportLine *> *)lines
                         fonts:(NSArray<NSData *> *)fonts
                         error:(NSError * _Nullable * _Nullable)error
    NS_SWIFT_NAME(write(data:pages:rotations:paths:lines:fonts:));
+ (nullable NSArray<InkSignPdfPdfiumPageMetadata *> *)inspectData:(NSData *)data
                                                          error:(NSError * _Nullable * _Nullable)error
    NS_SWIFT_NAME(inspect(data:));
+ (nullable NSArray<InkSignPdfPdfiumAnalysis *> *)analyzeData:(NSData *)data
                                                pageIndices:(nullable NSArray<NSNumber *> *)indices
                                                      error:(NSError * _Nullable * _Nullable)error
    NS_SWIFT_NAME(analyze(data:pageIndices:));
+ (nullable NSArray<InkSignPdfPdfiumPageMetadata *> *)assembleData:(nullable NSData *)data
                                                       operation:(InkSignPdfPdfiumAssemblyOperation)operation
                                                          inputs:(NSArray<InkSignPdfPdfiumInput *> *)inputs
                                                       pageIndex:(NSInteger)pageIndex
                                                destinationIndex:(NSInteger)destinationIndex
                                                       outputURL:(NSURL *)outputURL
                                                           error:(NSError * _Nullable * _Nullable)error
    NS_SWIFT_NAME(assemble(data:operation:inputs:pageIndex:destinationIndex:outputURL:));
@end

NS_ASSUME_NONNULL_END
