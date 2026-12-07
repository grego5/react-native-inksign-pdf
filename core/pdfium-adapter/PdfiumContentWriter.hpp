#pragma once

#include "pdfium-adapter/PdfiumDocumentSession.hpp"
#include <array>
#include <functional>

namespace margelo::nitro::inksignpdf::pdfium {

/** One glyph. `sourceOffset` is the UTF-16 offset from its run's source start;
 * `order` is its output order within the run. Shaped glyphs carry run-relative
 * x and baseline-relative y; positioned glyphs carry layout-local x and baseline y.
 */
struct PdfiumPositionedGlyph final {
  std::uint32_t sourceOffset = 0;
  std::size_t order = 0;
  std::uint32_t glyphId = 0;
  std::u16string unicode;
  float x = 0;
  float y = 0;
};

struct PdfiumShapedRun final {
  std::vector<PdfiumPositionedGlyph> glyphs;
  float advance = 0;
  std::string error;
};

using PdfiumTextShaper = std::function<PdfiumShapedRun(
    std::span<const std::uint8_t>, std::u16string_view, bool, float)>;

/** A run already shaped and positioned by the platform layout. */
struct PdfiumPositionedRun final {
  std::uint32_t sourceStart = 0;
  std::uint32_t sourceLength = 0;
  std::int32_t fontIndex = 0;
  float fontSize = 0;
  std::vector<PdfiumPositionedGlyph> glyphs;
};

/** A complete logical line whose runs, in visual order, cover `text`. */
struct PdfiumPositionedLine final {
  std::int32_t pageIndex = 0;
  std::u16string text;
  bool baseRightToLeft = false;
  std::int32_t color = static_cast<std::int32_t>(0xFF000000u);
  std::array<float, 6> transform{1, 0, 0, 1, 0, 0};
  std::vector<PdfiumPositionedRun> runs;
};

/** Owned compact export buffers. Index/range units are UTF-16; transforms are
 * saved layout-to-canonical matrices. No platform object escapes into the writer.
 */
struct PdfiumContentInput final {
  std::vector<std::int32_t> pageIndices, pageRotations;
  std::vector<double> pageDimensions;
  /* Path commands: 0 move, 1 line, 2 cubic Bezier, 3 close. Each command owns
   * six pathCoordinates in canonical page space: x, y, c1x, c1y, c2x, c2y, where
   * (x, y) is the end point and c1/c2 are cubic control points; unused slots are 0.
   */
  std::vector<std::int32_t> pathPageIndices, pathCommandOffsets, pathCommandTypes;
  std::vector<float> pathCoordinates;
  std::vector<std::int32_t> pathColors;
  std::vector<std::int32_t> textRunPageIndices, textRunLineIds;
  std::vector<std::u16string> textRunTexts;
  std::vector<std::int32_t> textRunSourceRanges, textRunBidiLevels, textRunVisualOrder;
  std::vector<std::int32_t> textRunBaseDirections, textRunAlignments, textRunFontIndices;
  std::vector<float> textRunGeometry, textRunTransforms;
  std::vector<std::int32_t> textRunColors, explicitFontSelections;
  // Lines laid out by the platform; they bypass shaping and line alignment.
  std::vector<PdfiumPositionedLine> positionedLines;
  std::vector<std::vector<std::uint8_t>> fontResources;
  bool maySubsetFonts = true;
  bool forceSubsetSaveFailureForTesting = false;
  std::int32_t inkColor = static_cast<std::int32_t>(0xFF000000u);
};

class PdfiumContentWriter final {
 public:
  static PdfiumError write(const std::vector<std::uint8_t>& sourceBytes,
                           const PdfiumContentInput& input,
                           const PdfiumTextShaper& shapeText,
                           std::vector<std::uint8_t>& outputBytes);
};

}  // namespace margelo::nitro::inksignpdf::pdfium
