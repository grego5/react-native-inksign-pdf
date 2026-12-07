import CoreGraphics
import CoreText
import Foundation
import PDFKit
import PencilKit
import UIKit
import XCTest
@testable import ReactNativeInkSignPdf

final class SignatureExportTests: XCTestCase, InkSignViewTestSupport {
  func testNativeExportEmbedsTextAndInkWithSourcePreservation() throws {
    let sourceURL = temporaryPDFURL("native-export-source")
    let outputURL = temporaryPDFURL("native-export-output")
    defer {
      try? FileManager.default.removeItem(at: sourceURL)
      try? FileManager.default.removeItem(at: outputURL)
    }

    let sourceMediaBox = CGRect(x: 0, y: 0, width: 612, height: 792)
    let mediaBox = CGRect(x: -20, y: 16, width: 612, height: 792)
    try writeVectorSource(to: sourceURL, mediaBox: sourceMediaBox)
    let sourceDocument = try XCTUnwrap(PDFDocument(url: sourceURL))
    let sourcePage = try XCTUnwrap(sourceDocument.page(at: 0))
    sourcePage.setBounds(mediaBox, for: .mediaBox)
    let cropBox = CGRect(x: -8, y: 28, width: 580, height: 760)
    sourcePage.setBounds(cropBox, for: .cropBox)
    let sourceAnnotation = PDFAnnotation(bounds: CGRect(x: 410, y: 620, width: 30, height: 25),
                                         forType: .square, withProperties: nil)
    sourceAnnotation.contents = "Source annotation"
    sourcePage.addAnnotation(sourceAnnotation)
    sourcePage.rotation = 90
    XCTAssertTrue(sourceDocument.write(to: sourceURL))

    let committedSource = try XCTUnwrap(PDFDocument(url: sourceURL))
    let committedPage = try XCTUnwrap(committedSource.page(at: 0))
    let committedMediaBox = committedPage.bounds(for: .mediaBox)
    let committedCropBox = committedPage.bounds(for: .cropBox)
    let drawing = variableWidthDrawing()
    let signature = try XCTUnwrap(InkSignPdfSignatureVectorPath.filledStrokes(in: drawing).first)
    XCTAssertGreaterThan(signature.path.boundingBoxOfPath.height, 8)
    let geometry = PageGeometry(mediaBox: committedMediaBox,
                                rotation: committedPage.rotation, visibleBox: committedCropBox)
    let flowBounds = CGRect(x: 60, y: 190, width: 260, height: 72)
    let boundedText = "Flow first line\nFlow second line"
    let boundedVisibleBounds = InkSignPdfTextRenderer.visibleBounds(
      for: boundedText,
      fontSize: 18,
      isRTL: false,
      flowBounds: flowBounds,
      maxLines: 1,
      verticalAnchor: .bottom)
    let boundedAnnotation = InkSignPdfTextAnnotation(
      id: 10,
      text: boundedText,
      bounds: flowBounds,
      fontSize: 18,
      textColor: "#FF0000",
      flowBounds: flowBounds,
      maxLines: 1,
      verticalAnchor: .bottom)
    let singleLineBounds = InkSignPdfTextRenderer.visibleBounds(
      for: "Flow first line", fontSize: 18, isRTL: false,
      flowBounds: flowBounds, maxLines: 1, verticalAnchor: .bottom)
    XCTAssertFalse(InkSignPdfTextRenderer.fits(boundedText,
                                                fontSize: 18,
                                                isRTL: false,
                                                flowBounds: flowBounds,
                                                maxLines: 1))
    XCTAssertGreaterThan(boundedVisibleBounds.height, 0)
    assertBounds(boundedVisibleBounds, equals: singleLineBounds)
    XCTAssertEqual(boundedVisibleBounds.maxY, flowBounds.maxY, accuracy: 0.01)
    let text = [
      InkSignPdfTextAnnotation(id: 7, text: "CoreText Latin",
                               bounds: CGRect(x: 60, y: 70, width: 260, height: 32),
                               fontSize: 18),
      InkSignPdfTextAnnotation(id: 8, text: "עברית",
                               bounds: CGRect(x: 60, y: 110, width: 260, height: 32),
                               fontSize: 18, isRTL: true),
      InkSignPdfTextAnnotation(id: 9, text: "العربية",
                               bounds: CGRect(x: 60, y: 150, width: 260, height: 32),
                               fontSize: 18, isRTL: true),
      boundedAnnotation.replacingText(boundedText, pageSize: geometry.visibleBox.size),
    ]
    let snapshot = ExportPageSnapshot(pageIndex: 0,
                                      geometry: geometry,
                                      drawingData: drawing.dataRepresentation(),
                                      textAnnotations: text,
                                      sourceGeometry: geometry)
    do {
      try InkSignPdfPdfiumExporter.write(sourceURL: sourceURL,
                                         pages: [snapshot],
                                         outputURL: outputURL,
                                         validatePDFKit: true)
    } catch {
      if let pdfData = try? Data(contentsOf: outputURL) {
        let attachment = XCTAttachment(data: pdfData,
                                       uniformTypeIdentifier: "com.adobe.pdf")
        attachment.name = "native-ios-signature-export-validation-failure.pdf"
        attachment.lifetime = .keepAlways
        add(attachment)
      }
      let native = error as NSError
      XCTFail("Export failed at \(native.userInfo["exportStage"] ?? "unreported stage"): " +
              "\(native.domain) (\(native.code)): \(native.localizedDescription)")
      return
    }

    let reopened = try XCTUnwrap(PDFDocument(url: outputURL))
    XCTAssertEqual(reopened.pageCount, 1)
    let page = try XCTUnwrap(reopened.page(at: 0))
    assertBounds(page.bounds(for: .mediaBox), equals: committedMediaBox)
    assertBounds(page.bounds(for: .cropBox), equals: committedCropBox)
    XCTAssertEqual(page.rotation, 90)
    XCTAssertTrue((page.string ?? "").contains("Source page content"))

    XCTAssertEqual(page.annotations.count, committedPage.annotations.count)
    XCTAssertEqual(page.annotations.first?.contents, "Source annotation")
    let extracted = page.string ?? ""
    for value in ["CoreText Latin", "Flow first line"] {
      XCTAssertTrue(extracted.contains(value), "Exported text: \(extracted)")
    }
    XCTAssertFalse(extracted.contains("Flow second line"), "Only selected complete lines are exported")
    let reference = referenceImage(text: [text.last!], drawing: drawing, geometry: geometry)
    let exported = page.thumbnail(of: geometry.displaySize, for: .cropBox)
    let red: (UInt8, UInt8, UInt8) -> Bool = { $0 > 180 && $1 < 80 && $2 < 80 }
    let green: (UInt8, UInt8, UInt8) -> Bool = { $0 < 80 && $1 > 180 && $2 < 80 }
    assertBounds(try colorBounds(exported, matches: red),
                 equals: try colorBounds(reference, matches: red), tolerance: 2)
    assertBounds(try colorBounds(exported, matches: green),
                 equals: try colorBounds(reference, matches: green), tolerance: 2)

    let pdfBytes = try Data(contentsOf: outputURL)
    XCTAssertFalse(String(decoding: pdfBytes, as: UTF8.self).contains("/Subtype /Image"),
                    "This vector source and its module annotations contain no raster fallback.")
    let formCount: (Data) -> Int = { data in
      let text = String(decoding: data, as: UTF8.self)
      let pattern = try! NSRegularExpression(pattern: #"/Subtype\s*/Form\b"#)
      return pattern.numberOfMatches(in: text, range: NSRange(text.startIndex..., in: text))
    }
    XCTAssertEqual(formCount(pdfBytes), formCount(try Data(contentsOf: sourceURL)),
                   "Module text is drawn on the page with shared fonts, not in added forms.")
    let pdfAttachment = XCTAttachment(data: pdfBytes, uniformTypeIdentifier: "com.adobe.pdf")
    pdfAttachment.name = "bounded-text-native-ios-export.pdf"
    pdfAttachment.lifetime = .keepAlways
    add(pdfAttachment)
    attach(page.thumbnail(of: CGSize(width: 792, height: 612), for: .mediaBox),
           named: "bounded-text-native-ios-export.png")
    attach(drawing.image(from: CGRect(origin: .zero, size: mediaBox.size), scale: 1),
           named: "pencilkit-signature-reference.png")
  }

  func testFinalizeEmbedsCommittedInkAndPreservesRenderedContour() throws {
    let fixture = makeFixture(pageCount: 1, applyInitialViewport: false)
    defer {
      fixture.view.dispose()
      fixture.window.isHidden = true
    }

    let drawing = straightVariableWidthDrawing()
    let page = try XCTUnwrap(fixture.view.viewerDocument?.activePage)
    let before = page.history.content
    XCTAssertTrue(page.history.record(type: .ink,
                                      before: before,
                                      after: before.replacingDrawing(drawing)))
    let owner = try attachedDocument(fixture.view)
    let result = try owner.finalize()
    let finalized = expectation(description: "committed signature is exported")
    result.then { path in
      defer { finalized.fulfill() }
      do {
        let url = URL(string: path)!
        defer { try? FileManager.default.removeItem(at: url) }
        let document = try XCTUnwrap(PDFDocument(url: url))
        let page = try XCTUnwrap(document.page(at: 0))
        XCTAssertTrue(page.annotations.isEmpty, "Module ink is embedded page content")
        let geometry = PageGeometry(mediaBox: page.bounds(for: .mediaBox), rotation: page.rotation,
                                    visibleBox: page.bounds(for: .cropBox).intersection(page.bounds(for: .mediaBox)))
        let reference = self.referenceImage(text: [], drawing: drawing, geometry: geometry)
        let exported = page.thumbnail(of: geometry.displaySize, for: .cropBox)
        let black: (UInt8, UInt8, UInt8) -> Bool = { $0 < 60 && $1 < 60 && $2 < 60 }
        self.assertBounds(try self.colorBounds(exported, matches: black),
                          equals: try self.colorBounds(reference, matches: black), tolerance: 2)
        try self.assertSameShape(exported, reference, matches: black)
        let pdfAttachment = XCTAttachment(data: try Data(contentsOf: url),
                                          uniformTypeIdentifier: "com.adobe.pdf")
        pdfAttachment.name = "finalized-signature-workflow.pdf"
        pdfAttachment.lifetime = .keepAlways
        self.add(pdfAttachment)
        self.attach(page.thumbnail(of: CGSize(width: 792, height: 612), for: .mediaBox),
                    named: "finalized-signature-workflow.png")
      } catch {
        XCTFail("The finalized signature must reopen as embedded vector content: \(error)")
      }
    }
    result.catch { error in
      XCTFail("Finalize failed: \(error)")
      finalized.fulfill()
    }
    wait(for: [finalized], timeout: 30)
  }

  func testExporterRejectsUnsupportedInkInsteadOfOmittingIt() throws {
    let sourceURL = temporaryPDFURL("unsupported-signature-source")
    let outputURL = temporaryPDFURL("unsupported-signature-output")
    defer {
      try? FileManager.default.removeItem(at: sourceURL)
      try? FileManager.default.removeItem(at: outputURL)
    }
    try writeVectorSource(to: sourceURL, mediaBox: CGRect(x: 0, y: 0,
                                                           width: 612, height: 792))
    let source = try XCTUnwrap(PDFDocument(url: sourceURL))
    let page = try XCTUnwrap(source.page(at: 0))
    let point = PKStrokePoint(location: CGPoint(x: 100, y: 100),
                              timeOffset: 0,
                              size: CGSize(width: 12, height: 12),
                              opacity: 1,
                              force: 0.5,
                              azimuth: 0,
                              altitude: .pi / 2)
    let stroke = PKStroke(ink: PKInk(.marker, color: .black),
                          path: PKStrokePath(controlPoints: [point], creationDate: Date()),
                          transform: .identity,
                          mask: nil)
    let geometry = PageGeometry(mediaBox: page.bounds(for: .mediaBox), rotation: page.rotation)
    let snapshot = ExportPageSnapshot(pageIndex: 0,
                                      geometry: geometry,
                                      drawingData: PKDrawing(strokes: [stroke]).dataRepresentation(),
                                      textAnnotations: [],
                                      sourceGeometry: geometry)

    XCTAssertThrowsError(try InkSignPdfPdfiumExporter.write(sourceURL: sourceURL,
                                                            pages: [snapshot],
                                                            outputURL: outputURL,
                                                            validatePDFKit: true)) { error in
      guard case InkSignPdfPdfiumExporterError.unsupportedInk(let reason) = error else {
        XCTFail("Unsupported ink must fail as an explicit export error: \(error)")
        return
      }
      XCTAssertTrue(reason.contains("unsupportedInk"))
    }
  }

  func testPositionedLinesKeepRunFontSizesAndRejectOverlappingRuns() throws {
    let sourceURL = temporaryPDFURL("positioned-line-source")
    defer { try? FileManager.default.removeItem(at: sourceURL) }
    try writeVectorSource(to: sourceURL, mediaBox: CGRect(x: 0, y: 0, width: 612, height: 792))
    let source = try Data(contentsOf: sourceURL)
    let pages = try InkSignPdfPdfiumBackend.inspect(data: source)
    let resources = InkSignPdfCoreTextExportResources()
    let layout = try resources.prepare(
      InkSignPdfTextAnnotation(id: 1, text: "AB",
                               bounds: CGRect(x: 60, y: 70, width: 200, height: 40), fontSize: 18),
      pageSize: pages[0].visibleBox.size)
    let prepared = try XCTUnwrap(layout.lines.first?.runs.first)
    XCTAssertEqual(prepared.glyphs.count, 2)
    let first = prepared.glyphs[0], second = prepared.glyphs[1]
    func run(_ range: NSRange, size: CGFloat,
             _ glyphs: [InkSignPdfExportGlyph]) -> InkSignPdfPdfiumExportRun {
      let run = InkSignPdfPdfiumExportRun()
      run.sourceRange = range
      run.fontIndex = prepared.fontIndex
      run.fontSize = size
      run.glyphs = glyphs.map { value in
        let glyph = InkSignPdfPdfiumExportGlyph()
        glyph.glyphID = UInt32(value.glyphID)
        glyph.sourceOffset = value.sourceOffset
        glyph.unicode = value.unicode
        glyph.position = value.position
        return glyph
      }
      return run
    }
    func write(_ runs: [InkSignPdfPdfiumExportRun]) throws -> Data {
      let line = InkSignPdfPdfiumExportLine()
      line.pageIndex = 0
      line.text = "AB"
      line.color = 0xff000000
      line.transform = layout.transform
      line.runs = runs
      return try InkSignPdfPdfiumBackend.write(
        data: source, pages: pages, rotations: [NSNumber(value: pages[0].rotation)],
        paths: [], lines: [line], fonts: resources.fonts)
    }

    // The writer reopens the candidate and checks each glyph's saved font size.
    let mixed = try write([run(NSRange(location: 0, length: 1), size: 18, [first]),
                           run(NSRange(location: 1, length: 1), size: 30, [second])])
    let page = try XCTUnwrap(PDFDocument(data: mixed)?.page(at: 0))
    XCTAssertTrue((page.string ?? "").filter { !$0.isWhitespace }.contains("AB"),
                  "Exported text: \(page.string ?? "")")

    XCTAssertThrowsError(try write([run(NSRange(location: 0, length: 2), size: 18, [first, second]),
                                    run(NSRange(location: 1, length: 1), size: 18, [second])])) {
      XCTAssertTrue($0.localizedDescription.contains("overlap"), "\($0)")
    }
  }

  func testPathAdapterPacksCubicAndQuadraticEndPointFirst() throws {
    let shape = CGMutablePath()
    shape.move(to: CGPoint(x: 100, y: 300))
    shape.addCurve(to: CGPoint(x: 300, y: 300),
                   control1: CGPoint(x: 140, y: 120), control2: CGPoint(x: 260, y: 480))
    shape.addQuadCurve(to: CGPoint(x: 300, y: 500), control: CGPoint(x: 420, y: 400))
    shape.addLine(to: CGPoint(x: 100, y: 500))
    shape.closeSubpath()
    let path = InkSignPdfPdfiumExportPath()
    path.color = 0xff000000
    InkSignPdfPdfiumExporter.appendCommands(of: shape, to: path)

    XCTAssertEqual(path.commandTypes.map(\.intValue), [0, 2, 2, 1, 3])
    let expected: [Double] = [
      100, 300, 0, 0, 0, 0,
      300, 300, 140, 120, 260, 480,
      // Quadratic from (300, 300) via (420, 400), degree-elevated to a cubic.
      300, 500, 380, 300 + 200.0 / 3, 380, 500 - 200.0 / 3,
      100, 500, 0, 0, 0, 0,
      0, 0, 0, 0, 0, 0,
    ]
    let packed = path.coordinates.map(\.doubleValue)
    XCTAssertEqual(packed.count, expected.count)
    for (actual, value) in zip(packed, expected) {
      XCTAssertEqual(actual, value, accuracy: 0.001)
    }

    let sourceURL = temporaryPDFURL("path-order-source")
    defer { try? FileManager.default.removeItem(at: sourceURL) }
    // Blank page: only the exported contour can match the ink color.
    try writeBlankSource(to: sourceURL, mediaBox: CGRect(x: 0, y: 0, width: 612, height: 792))
    let source = try Data(contentsOf: sourceURL)
    let pages = try InkSignPdfPdfiumBackend.inspect(data: source)
    func rendered(_ path: InkSignPdfPdfiumExportPath) throws -> UIImage {
      let output = try InkSignPdfPdfiumBackend.write(
        data: source, pages: pages, rotations: [NSNumber(value: pages[0].rotation)],
        paths: [path], lines: [], fonts: [])
      let page = try XCTUnwrap(PDFDocument(data: output)?.page(at: 0))
      return page.thumbnail(of: try geometry(of: page).displaySize, for: .cropBox)
    }
    let page = try XCTUnwrap(PDFDocument(data: source)?.page(at: 0))
    let layout = try geometry(of: page)
    let format = UIGraphicsImageRendererFormat()
    format.scale = 1
    let reference = UIGraphicsImageRenderer(size: layout.displaySize, format: format).image {
      let context = $0.cgContext
      context.setFillColor(UIColor.white.cgColor)
      context.fill(CGRect(origin: .zero, size: layout.displaySize))
      context.concatenate(layout.canonicalToDisplayTransform)
      context.setFillColor(UIColor.black.cgColor)
      context.addPath(shape)
      context.fillPath()
    }
    let black: (UInt8, UInt8, UInt8) -> Bool = { $0 < 60 && $1 < 60 && $2 < 60 }
    let correct = try shapeMismatch(try rendered(path), reference, matches: black)
    XCTAssertGreaterThan(correct.total, 0)
    XCTAssertFalse(contourDiffers(correct), "Endpoint-first contour must match: \(correct)")

    // The pre-fix packing (control points first) must be caught by the shape check.
    let swapped = InkSignPdfPdfiumExportPath()
    swapped.color = 0xff000000
    swapped.move(to: CGPoint(x: 100, y: 300))
    swapped.cubic(to: CGPoint(x: 140, y: 120), control1: CGPoint(x: 260, y: 480),
                  control2: CGPoint(x: 300, y: 300))
    swapped.cubic(to: CGPoint(x: 380, y: 300 + 200.0 / 3), control1: CGPoint(x: 380, y: 500 - 200.0 / 3),
                  control2: CGPoint(x: 300, y: 500))
    swapped.line(to: CGPoint(x: 100, y: 500))
    swapped.close()
    let mismatch = try shapeMismatch(try rendered(swapped), reference, matches: black)
    XCTAssertTrue(contourDiffers(mismatch), "Control-point-first contour must not match: \(mismatch)")
  }

  private func geometry(of page: PDFPage) throws -> PageGeometry {
    PageGeometry(mediaBox: page.bounds(for: .mediaBox), rotation: page.rotation,
                 visibleBox: page.bounds(for: .cropBox).intersection(page.bounds(for: .mediaBox)))
  }

  private func writeBlankSource(to url: URL, mediaBox: CGRect) throws {
    var bounds = mediaBox
    let consumer = try XCTUnwrap(CGDataConsumer(url: url as CFURL))
    let context = try XCTUnwrap(CGContext(consumer: consumer, mediaBox: &bounds, nil))
    context.beginPDFPage(nil)
    context.endPDFPage()
    context.closePDF()
  }

  private func writeVectorSource(to url: URL, mediaBox: CGRect) throws {
    var bounds = mediaBox
    let consumer = try XCTUnwrap(CGDataConsumer(url: url as CFURL))
    let context = try XCTUnwrap(CGContext(consumer: consumer, mediaBox: &bounds, nil))
    context.beginPDFPage(nil)
    context.setFillColor(CGColor(red: 0.92, green: 0.93, blue: 0.95, alpha: 1))
    context.fill(CGRect(x: 24, y: 24, width: 564, height: 744))
    context.setFillColor(CGColor(red: 0.1, green: 0.3, blue: 0.75, alpha: 1))
    context.fill(CGRect(x: 40, y: 620, width: 160, height: 72))
    let font = CTFontCreateWithName("Helvetica" as CFString, 18, nil)
    let attributes: [NSAttributedString.Key: Any] = [
      NSAttributedString.Key(kCTFontAttributeName as String): font,
    ]
    let sourceLine = CTLineCreateWithAttributedString(
      NSAttributedString(string: "Source page content", attributes: attributes))
    context.textMatrix = .identity
    context.textPosition = CGPoint(x: 40, y: 580)
    CTLineDraw(sourceLine, context)
    context.endPDFPage()
    context.closePDF()
  }

  private func variableWidthDrawing() -> PKDrawing {
    let points = [
      PKStrokePoint(location: CGPoint(x: 80, y: 150), timeOffset: 0,
                    size: CGSize(width: 4, height: 4), opacity: 1, force: 0.2,
                    azimuth: 0, altitude: .pi / 2),
      PKStrokePoint(location: CGPoint(x: 160, y: 110), timeOffset: 0.1,
                    size: CGSize(width: 10, height: 10), opacity: 1, force: 0.5,
                    azimuth: 0, altitude: .pi / 2),
      PKStrokePoint(location: CGPoint(x: 240, y: 155), timeOffset: 0.2,
                    size: CGSize(width: 20, height: 20), opacity: 1, force: 0.9,
                    azimuth: 0, altitude: .pi / 2),
      PKStrokePoint(location: CGPoint(x: 320, y: 115), timeOffset: 0.3,
                    size: CGSize(width: 8, height: 8), opacity: 1, force: 0.4,
                    azimuth: 0, altitude: .pi / 2),
      PKStrokePoint(location: CGPoint(x: 390, y: 160), timeOffset: 0.4,
                    size: CGSize(width: 3, height: 3), opacity: 1, force: 0.1,
                    azimuth: 0, altitude: .pi / 2),
    ]
    let path = PKStrokePath(controlPoints: points, creationDate: Date())
    let stroke = PKStroke(ink: PKInk(.pen, color: .green),
                          path: path,
                          transform: .identity,
                          mask: nil)
    return PKDrawing(strokes: [stroke])
  }

  private func straightVariableWidthDrawing() -> PKDrawing {
    let points = [
      PKStrokePoint(location: CGPoint(x: 50, y: 180), timeOffset: 0,
                    size: CGSize(width: 4, height: 4), opacity: 1, force: 0.5,
                    azimuth: 0, altitude: .pi / 2),
      PKStrokePoint(location: CGPoint(x: 100, y: 180), timeOffset: 0.1,
                    size: CGSize(width: 8, height: 8), opacity: 1, force: 0.5,
                    azimuth: 0, altitude: .pi / 2),
      PKStrokePoint(location: CGPoint(x: 150, y: 180), timeOffset: 0.2,
                    size: CGSize(width: 20, height: 20), opacity: 1, force: 0.5,
                    azimuth: 0, altitude: .pi / 2),
      PKStrokePoint(location: CGPoint(x: 200, y: 180), timeOffset: 0.3,
                    size: CGSize(width: 8, height: 8), opacity: 1, force: 0.5,
                    azimuth: 0, altitude: .pi / 2),
      PKStrokePoint(location: CGPoint(x: 250, y: 180), timeOffset: 0.4,
                    size: CGSize(width: 4, height: 4), opacity: 1, force: 0.5,
                    azimuth: 0, altitude: .pi / 2),
    ]
    return PKDrawing(strokes: [PKStroke(ink: PKInk(.pen, color: .black),
                                        path: PKStrokePath(controlPoints: points,
                                                           creationDate: Date()),
                                        transform: .identity,
                                        mask: nil)])
  }

  private func temporaryPDFURL(_ label: String) -> URL {
    FileManager.default.temporaryDirectory
      .appendingPathComponent("\(label)-\(UUID().uuidString).pdf")
  }

  private func assertBounds(_ actual: CGRect, equals expected: CGRect,
                            tolerance: CGFloat = 0.01, file: StaticString = #filePath, line: UInt = #line) {
    XCTAssertEqual(actual.origin.x, expected.origin.x, accuracy: tolerance, file: file, line: line)
    XCTAssertEqual(actual.origin.y, expected.origin.y, accuracy: tolerance, file: file, line: line)
    XCTAssertEqual(actual.width, expected.width, accuracy: tolerance, file: file, line: line)
    XCTAssertEqual(actual.height, expected.height, accuracy: tolerance, file: file, line: line)
  }

  private func referenceImage(text: [InkSignPdfTextAnnotation], drawing: PKDrawing,
                              geometry: PageGeometry) -> UIImage {
    let format = UIGraphicsImageRendererFormat()
    format.scale = 1
    return UIGraphicsImageRenderer(size: geometry.displaySize, format: format).image { renderer in
      let context = renderer.cgContext
      context.setFillColor(UIColor.white.cgColor)
      context.fill(CGRect(origin: .zero, size: geometry.displaySize))
      context.concatenate(geometry.canonicalToDisplayTransform)
      XCTAssertTrue(InkSignPdfTextRenderer.drawCanonical(text, pageSize: geometry.visibleBox.size, in: context))
      do {
        for stroke in try InkSignPdfSignatureVectorPath.filledStrokes(in: drawing) {
          context.setFillColor(stroke.color.cgColor)
          context.addPath(stroke.path)
          context.fillPath()
        }
      } catch { XCTFail("Reference vectorization failed: \(error)") }
    }
  }

  private struct ColorMask {
    let width: Int, height: Int
    let pixels: [Bool]
    func contains(_ x: Int, _ y: Int) -> Bool {
      x >= 0 && y >= 0 && x < width && y < height && pixels[y * width + x]
    }
  }

  private func colorMask(_ image: UIImage,
                         matches: (UInt8, UInt8, UInt8) -> Bool) throws -> ColorMask {
    let raster = try XCTUnwrap(image.cgImage)
    let width = Int(image.size.width.rounded()), height = Int(image.size.height.rounded())
    var bytes = [UInt8](repeating: 0, count: width * height * 4)
    try bytes.withUnsafeMutableBytes { storage in
      let context = try XCTUnwrap(CGContext(data: storage.baseAddress,
        width: width, height: height, bitsPerComponent: 8, bytesPerRow: width * 4,
        space: CGColorSpaceCreateDeviceRGB(), bitmapInfo:
          CGBitmapInfo.byteOrder32Big.rawValue | CGImageAlphaInfo.premultipliedLast.rawValue))
      context.draw(raster, in: CGRect(x: 0, y: 0, width: width, height: height))
    }
    let pixels = (0..<(width * height)).map { pixel in
      let index = pixel * 4
      return bytes[index + 3] > 0 && matches(bytes[index], bytes[index + 1], bytes[index + 2])
    }
    return ColorMask(width: width, height: height, pixels: pixels)
  }

  private func colorBounds(_ image: UIImage,
                           matches: (UInt8, UInt8, UInt8) -> Bool) throws -> CGRect {
    let mask = try colorMask(image, matches: matches)
    var left = mask.width, top = mask.height, right = -1, bottom = -1
    for y in 0..<mask.height {
      for x in 0..<mask.width where mask.contains(x, y) {
        left = min(left, x); top = min(top, y)
        right = max(right, x); bottom = max(bottom, y)
      }
    }
    guard right >= left, bottom >= top else {
      XCTFail("Expected visible fixture color")
      throw InkSignPdfPdfiumExporterError.invalidOutput("Missing rendered fixture color")
    }
    return CGRect(x: left, y: top, width: right - left + 1, height: bottom - top + 1)
  }

  /// Counts matching pixels in either image with no matching neighbour within 1 px in the
  /// other; `total` is the expected image's matching pixel count.
  private func shapeMismatch(_ actual: UIImage, _ expected: UIImage,
                             matches: (UInt8, UInt8, UInt8) -> Bool) throws
    -> (extra: Int, missing: Int, total: Int) {
    let lhs = try colorMask(actual, matches: matches)
    let rhs = try colorMask(expected, matches: matches)
    XCTAssertEqual(lhs.width, rhs.width)
    XCTAssertEqual(lhs.height, rhs.height)
    func strays(_ source: ColorMask, _ other: ColorMask) -> (stray: Int, total: Int) {
      var stray = 0, total = 0
      for y in 0..<source.height {
        for x in 0..<source.width where source.contains(x, y) {
          total += 1
          let near = (-1...1).contains { dy in (-1...1).contains { dx in other.contains(x + dx, y + dy) } }
          if !near { stray += 1 }
        }
      }
      return (stray, total)
    }
    let extra = strays(lhs, rhs), missing = strays(rhs, lhs)
    return (extra.stray, missing.stray, missing.total)
  }

  /// Fails when the contours differ beyond 1 px anti-aliasing, so a contour with the right
  /// bounds but wrong curves is still caught.
  private func assertSameShape(_ actual: UIImage, _ expected: UIImage,
                               matches: (UInt8, UInt8, UInt8) -> Bool,
                               file: StaticString = #filePath, line: UInt = #line) throws {
    let mismatch = try shapeMismatch(actual, expected, matches: matches)
    XCTAssertGreaterThan(mismatch.total, 0, file: file, line: line)
    XCTAssertFalse(contourDiffers(mismatch), "Exported ink contour differs: \(mismatch)",
                   file: file, line: line)
  }

  /// One tolerance for every contour comparison: at most 1% (min 2 px) stray pixels each way.
  private func contourDiffers(_ mismatch: (extra: Int, missing: Int, total: Int)) -> Bool {
    let allowed = max(2, mismatch.total / 100)
    return mismatch.extra > allowed || mismatch.missing > allowed
  }

  private func attach(_ image: UIImage, named name: String) {
    guard let data = image.pngData() else { return }
    let attachment = XCTAttachment(data: data, uniformTypeIdentifier: "public.png")
    attachment.name = name
    attachment.lifetime = .keepAlways
    add(attachment)
  }
}
