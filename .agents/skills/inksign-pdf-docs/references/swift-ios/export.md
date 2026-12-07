# iOS PDF export

- `finalize()` exports an immutable snapshot of committed page content and
  returns the published output as a `file://` URI. Artifact ownership uses URLs.
- The core ends its admitted text transaction before capture. Live ink,
  selection, and viewport state are excluded.
- Export writes a separate output; source and working documents retain their
  current state.
- Export applies pending page rotation to a detached PDF after verifying source
  geometry. CoreText shapes and selects lines in saved local layout, and the
  renderer maps that layout to canonical content. `PageGeometry` converts
  canonical content to PDF coordinates, including the visible-box origin. Captured
  current rotation is applied once as output page metadata. PencilKit ink keeps
  its canonical content mapping; text retains its captured wrapping.

- PDFium carries source pages and annotations into the output and embeds module
  text and vector ink. CoreText supplies positioned glyphs and exact font tables;
  unsupported font instances reject export. Resources belong to one export.
- The bridge submits one positioned line per committed line: text, base direction,
  color, and transform, with visual-order runs carrying source ranges, font indices,
  resolved font sizes, and layout-local glyph positions. The shared writer places
  them as given, without shaping or line alignment.
  Equal resolved CoreText fonts reuse prepared resources; distinct instances
  still deduplicate identical font bytes after validation.
- The default editor, preview, and export face is static `ArialMT`. CoreText
  resolves missing glyphs; each resolved fallback must be exactly embeddable.
- A bounded text annotation uses its fixed flow rectangle as its PDF bounds;
  measured visible text may occupy less of that rectangle.
- Text flow regions, line limits, and vertical anchors determine the same
  complete lines shown in the committed preview.
- `InkSignPdfTextRenderer.positionedLines` owns committed line selection and baselines.
  CoreText resource preparation uses those lines and retains UTF-16 clusters,
  glyph positions, and captured transforms as owned values.
- Logical start/end alignment resolves against the saved text direction and
  places each line inside the unchanged physical flow rectangle.
- Module text uses embedded glyphs with Unicode mappings and logical ActualText.
  Glyphs are unclipped page objects sharing one embedded font per resource; the
  common writer subsets it when glyph mappings and font rights allow.
- Signatures use filled vector contours approximating the app's opaque circular
  pen and recorded variable diameter.
- Unsupported PencilKit ink fails export. Signature output is not pixel-identical
  PencilKit rendering and does not support general brushes.
- Advanced source-PDF semantics follow the scope in
  [architecture.md](../architecture.md#scope-and-validation).

- The common PDFium writer reopens output to check geometry, vector counts, and
  composed text placement before publication. Export tests explicitly enable
  additional PDFKit reopening to check viewer interoperability, page boxes,
  and source annotation identity.
- Export admission, cancellation, and close follow
  [core command lifetime](../architecture.md#commands-and-lifetime).
