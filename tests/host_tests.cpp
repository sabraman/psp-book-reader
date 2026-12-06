#include "app_paths.h"
#include "css_parser.h"
#include "document_model.h"
#include "layout_engine.h"
#include "viewport.h"
#include "xhtml_parser.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string>

namespace {

class FakeMeasurer : public layout::TextMeasurer {
public:
  int Measure(const std::string &text,
              const document::TextStyle &style) const override {
    const int base = static_cast<int>(text.size()) * 8;
    return std::max(1, base * style.fontScalePercent / 100);
  }

  int LineHeight(const document::TextStyle &style) const override {
    return std::max(8, 16 * style.fontScalePercent / 100);
  }
};

class WideGlyphMeasurer : public layout::TextMeasurer {
public:
  int Measure(const std::string &,
              const document::TextStyle &) const override {
    return 100;
  }

  int LineHeight(const document::TextStyle &) const override { return 8; }
};


void Expect(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << "\n";
    std::exit(1);
  }
}

void CompleteLayout(layout::IncrementalLayout *layout,
                    const layout::TextMeasurer &measurer,
                    std::size_t workBudget = 2) {
  for (int i = 0; i < 1000 && !layout->IsComplete(); ++i)
    layout->Step(measurer, workBudget);
  Expect(layout->IsComplete(), "layout should finish within bounded work");
}

void ExpectNoEmptyPages(const layout::IncrementalLayout &layout) {
  const std::vector<layout::Page> &pages = layout.Pages();
  for (std::size_t i = 0; i < pages.size(); ++i) {
    Expect(!pages[i].lines.empty(), "layout must not emit an empty page");
    Expect(pages[i].visibleStart == pages[i].lines.front().visibleStart,
           "page offset should come from its first line");
    if (i > 0)
      Expect(pages[i - 1].visibleStart <= pages[i].visibleStart,
             "page visible offsets should remain ordered");
    for (std::size_t j = 0; j < pages[i].lines.size(); ++j) {
      const layout::Line &line = pages[i].lines[j];
      Expect(!line.text.empty() || !line.images.empty(),
             "layout must not emit an empty line");
      if (!line.text.empty())
        Expect(line.visibleStart == line.text.front().visibleOffset,
               "text line offset should come from its first text item");
      else
        Expect(line.visibleStart == line.images.front().visibleOffset,
               "image line offset should come from its image item");
    }
  }
}

void TestBareExecutableUsesFallback() {
  const AppPaths paths = ResolveAppPaths("PSP-BookReader", "/app");
  Expect(paths.root == "/app", "bare executable should use fallback root");
  Expect(paths.books == "/app/books", "books path should be rooted");
  Expect(paths.fonts == "/app/fonts", "fonts path should be rooted");
  Expect(paths.settings == "/app/data/settings.bin",
         "settings should live below data");
  Expect(paths.bookmarks == "/app/data/bookmarks.bin",
         "bookmarks should live below data");
}

void TestLaunchPathUsesExecutableParent() {
  const AppPaths paths = ResolveAppPaths(
      "ms0:/PSP/GAME/PSP-BookReader/EBOOT.PBP", "/wrong");
  Expect(paths.root == "ms0:/PSP/GAME/PSP-BookReader",
         "launch path parent should become application root");
  Expect(paths.libraryCache ==
             "ms0:/PSP/GAME/PSP-BookReader/data/library.cache",
         "library cache should be inside data");
}

void TestJoiningDoesNotDuplicateSeparators() {
  Expect(JoinAppPath("/app/", "books") == "/app/books",
         "joining should avoid duplicate separators");
  Expect(JoinAppPath("ms0:", "books") == "ms0:/books",
         "PSP device roots should remain valid");
}

void TestViewportRoundTrip() {
  Viewport viewport(ViewportOrientation::Tate);
  Expect(viewport.Width() == 272 && viewport.Height() == 480,
         "TATE should expose portrait logical dimensions");
  const ViewportPoint logical = {20, 30};
  const ViewportPoint physical = viewport.TransformPoint(logical);
  const ViewportPoint roundTrip = viewport.InverseTransformPoint(physical);
  Expect(roundTrip.x == logical.x && roundTrip.y == logical.y,
         "TATE point transform should round-trip");
}

void TestCssCascade() {
  css::Parser parser;
  parser.Parse("p { font-size: 20px; color: #123456; }"
               ".lead { font-style: italic; }"
               "article p { text-align: center; }"
               "#hidden { display: none; }");
  css::Element current;
  current.tag = "p";
  current.id = "hidden";
  current.classes.push_back("lead");
  css::Element article;
  article.tag = "article";
  const css::ComputedStyle style = parser.Resolve(
      current, std::vector<css::Element>(1, article), nullptr,
      "font-weight: bold; text-align: right;");
  Expect(style.displayNone, "ID display rule should apply");
  Expect(style.text.italic && style.text.weight == 700,
         "class and inline font rules should apply");
  Expect(style.alignment == document::TextAlignment::RIGHT,
         "inline style should override descendant alignment");
  Expect(style.text.fontScalePercent > 100,
         "absolute font size should be represented");
}

void TestXhtmlSemanticParsing() {
  css::Parser stylesheet;
  stylesheet.Parse("h1 { font-weight: bold; } .em { font-style: italic; }");
  document::XhtmlParser parser;
  document::Document book;
  document::ParseOptions options;
  options.stylesheet = &stylesheet;
  options.contentBase = "OPS";
  const bool parsed = parser.Parse(
      "<h1 id='top'>Title &amp; тест</h1>"
      "<p class='em'>Hello <em>world</em><br/>中文<img src='img/a.png' alt='cover'/></p>"
      "<script>must not appear</script>",
      &book, options);
  Expect(parsed, "representative XHTML should parse");
  Expect(book.blocks.size() >= 3, "semantic parser should emit blocks");
  Expect(book.blocks[0].kind == document::BlockKind::HEADING,
         "heading should remain a heading block");
  Expect(book.blocks[0].anchor == "top", "block anchor should be retained");
  bool sawImage = false;
  bool sawBadScript = false;
  for (std::size_t i = 0; i < book.blocks.size(); ++i) {
    sawImage = sawImage || book.blocks[i].kind == document::BlockKind::IMAGE;
    for (std::size_t j = 0; j < book.blocks[i].runs.size(); ++j)
      sawBadScript = sawBadScript ||
                     book.blocks[i].runs[j].text.find("must not") != std::string::npos;
  }
  Expect(sawImage, "image element should become a deferred image block");
  Expect(!sawBadScript, "script content must not become visible text");
  Expect(book.visibleTextLength > 0, "visible text offsets should be populated");

  document::Document embeddedCssBook;
  document::ParseOptions embeddedOptions;
  Expect(parser.Parse(
             "<style>.lead { font-style: italic; }</style>"
             "<p class='lead'>styled</p><img src='wide.png' width='640' "
             "height='480' alt='wide'/>",
             &embeddedCssBook, embeddedOptions),
         "embedded stylesheet should parse");
  Expect(!embeddedCssBook.blocks.empty() &&
             embeddedCssBook.blocks[0].runs.size() == 1 &&
             embeddedCssBook.blocks[0].runs[0].style.italic,
         "embedded CSS should apply to semantic runs");
  Expect(embeddedCssBook.blocks.size() >= 2 &&
             embeddedCssBook.blocks[1].image.widthPx == 640 &&
             embeddedCssBook.blocks[1].image.heightPx == 480,
         "image dimensions should be bounded and retained");

  document::Document listAndHiddenBook;
  Expect(parser.Parse(
             "<html><body>"
             "<p hidden='hidden'>invisible text</p>"
             "<ol start='3'><li>First item</li><li>Second item</li></ol>"
             "</body></html>trailing garbage that must be ignored",
             &listAndHiddenBook, options),
         "XHTML with ol and hidden should parse");
  bool sawHiddenText = false;
  bool sawTrailingGarbage = false;
  for (std::size_t i = 0; i < listAndHiddenBook.blocks.size(); ++i) {
    for (std::size_t j = 0; j < listAndHiddenBook.blocks[i].runs.size(); ++j) {
      if (listAndHiddenBook.blocks[i].runs[j].text.find("invisible") != std::string::npos)
        sawHiddenText = true;
      if (listAndHiddenBook.blocks[i].runs[j].text.find("trailing garbage") != std::string::npos)
        sawTrailingGarbage = true;
    }
  }
  Expect(!sawHiddenText, "elements with hidden attribute must not appear");
  Expect(!sawTrailingGarbage, "content after </html> must be ignored");
  std::vector<document::DocumentBlock> listBlocks;
  for (std::size_t i = 0; i < listAndHiddenBook.blocks.size(); ++i) {
    if (listAndHiddenBook.blocks[i].kind == document::BlockKind::LIST_ITEM)
      listBlocks.push_back(listAndHiddenBook.blocks[i]);
  }
  Expect(listBlocks.size() == 2, "ol should produce exactly 2 list item blocks");
  Expect(!listBlocks[0].runs.empty() && listBlocks[0].runs[0].text == "3. ",
         "first ol item should be numbered 3. ");
  Expect(!listBlocks[1].runs.empty() && listBlocks[1].runs[0].text == "4. ",
         "second ol item should be numbered 4. ");
}

void TestIncrementalLayout() {
  document::Document book;
  document::DocumentBlock block;
  block.kind = document::BlockKind::PARAGRAPH;
  document::TextStyle style;
  document::AppendTextRun(&book, &block,
                          "A long paragraph that must wrap across several lines.",
                          style);
  book.blocks.push_back(block);
  document::DocumentBlock image;
  image.kind = document::BlockKind::IMAGE;
  image.hasImage = true;
  image.image.href = "OPS/img.png";
  image.image.widthPx = 800;
  image.image.heightPx = 400;
  image.visibleStart = book.visibleTextLength;
  book.blocks.push_back(image);

  layout::IncrementalLayout layout;
  layout.SetDocument(&book);
  layout::Config config;
  config.viewportWidth = 160;
  config.viewportHeight = 120;
  config.marginPx = 8;
  layout.Reset(config);
  FakeMeasurer measurer;
  for (int i = 0; i < 100 && !layout.IsComplete(); ++i)
    layout.Step(measurer, 2);
  Expect(layout.IsComplete(), "layout should finish through bounded steps");
  Expect(!layout.Pages().empty(), "layout should produce at least one page");
  bool sawImage = false;
  for (std::size_t i = 0; i < layout.Pages().size(); ++i)
    for (std::size_t j = 0; j < layout.Pages()[i].lines.size(); ++j)
      sawImage = sawImage || !layout.Pages()[i].lines[j].images.empty();
  Expect(sawImage, "layout should place oversized images in a bounded box");
}

void TestLayoutRestoreKeepsDocumentOffsets() {
  document::Document book;
  document::DocumentBlock block;
  block.kind = document::BlockKind::PARAGRAPH;
  document::TextStyle style;
  document::AppendTextRun(
      &book, &block,
      "First paragraph has enough words to make several reflow lines. "
      "Second sentence keeps the restore target away from the beginning.",
      style);
  book.blocks.push_back(block);

  layout::IncrementalLayout layout;
  layout.SetDocument(&book);
  layout::Config config;
  config.viewportWidth = 88;
  config.viewportHeight = 48;
  config.marginPx = 4;
  FakeMeasurer measurer;

  layout.Reset(config, 12);
  CompleteLayout(&layout, measurer, 1);
  Expect(!layout.Pages().empty(), "restore test should produce pages");
  Expect(layout.Pages().size() > 1,
         "restore test should exercise multiple page boundaries");
  Expect(layout.Pages().front().visibleStart == 0,
         "restore target must not become the first page offset");
  Expect(layout.CurrentVisibleOffset() == 12,
         "reflow should report the requested restore offset");
  const std::size_t targetPage = layout.PageForVisibleOffset(12);
  Expect(targetPage < layout.Pages().size(),
         "restore offset should resolve to a reflowed page");
  Expect(layout.Pages()[targetPage].visibleStart <= 12,
         "resolved restore page should not start after its target");
  ExpectNoEmptyPages(layout);
}

void TestLayoutHandlesEmptyAndImageOnlyBlocks() {
  document::Document book;
  document::DocumentBlock empty;
  empty.kind = document::BlockKind::PARAGRAPH;
  book.blocks.push_back(empty);
  document::DocumentBlock hidden;
  hidden.kind = document::BlockKind::PARAGRAPH;
  hidden.hidden = true;
  book.blocks.push_back(hidden);
  document::DocumentBlock hiddenImage;
  hiddenImage.kind = document::BlockKind::IMAGE;
  hiddenImage.hidden = true;
  hiddenImage.image.widthPx = 64;
  hiddenImage.image.heightPx = 64;
  book.blocks.push_back(hiddenImage);
  document::DocumentBlock image;
  image.kind = document::BlockKind::IMAGE;
  image.hasImage = true;
  image.visibleStart = 0;
  image.image.href = "OPS/only-image.png";
  image.image.widthPx = 1000000000;
  image.image.heightPx = 1000000000;
  book.blocks.push_back(image);

  layout::IncrementalLayout layout;
  layout.SetDocument(&book);
  layout::Config config;
  config.viewportWidth = 96;
  config.viewportHeight = 64;
  config.marginPx = 4;
  FakeMeasurer measurer;
  layout.Reset(config);
  CompleteLayout(&layout, measurer, 1);

  Expect(layout.Pages().size() == 1,
         "empty blocks around an image should not duplicate pages");
  ExpectNoEmptyPages(layout);
  Expect(layout.Pages()[0].lines.size() == 1,
         "image-only content should emit one image line");
  Expect(layout.Pages()[0].lines[0].images.size() == 1,
         "image-only content should retain its image placement");

  document::Document emptyBook;
  layout.SetDocument(&emptyBook);
  layout.Reset(config);
  CompleteLayout(&layout, measurer, 1);
  Expect(layout.Pages().empty(), "an empty document should have no pages");
}

void TestLayoutMakesProgressOnLongTokens() {
  document::Document book;
  document::DocumentBlock block;
  block.kind = document::BlockKind::PARAGRAPH;
  document::TextStyle style;
  document::AppendTextRun(&book, &block, "abcdefghij", style);
  book.blocks.push_back(block);

  layout::IncrementalLayout layout;
  layout.SetDocument(&book);
  layout::Config config;
  config.viewportWidth = 24;
  config.viewportHeight = 32;
  config.marginPx = 0;
  FakeMeasurer measurer;
  layout.Reset(config);
  CompleteLayout(&layout, measurer, 1);
  ExpectNoEmptyPages(layout);

  std::string emitted;
  uint32_t expectedOffset = 0;
  for (std::size_t i = 0; i < layout.Pages().size(); ++i) {
    for (std::size_t j = 0; j < layout.Pages()[i].lines.size(); ++j) {
      const layout::Line &line = layout.Pages()[i].lines[j];
      for (std::size_t k = 0; k < line.text.size(); ++k) {
        Expect(line.text[k].visibleOffset == expectedOffset,
               "split long-token pieces should retain sequential offsets");
        emitted += line.text[k].text;
        ++expectedOffset;
      }
    }
  }
  Expect(emitted == "abcdefghij",
         "emergency long-token breaking must retain all text");

  document::Document singleGlyphBook;
  document::DocumentBlock singleGlyphBlock;
  singleGlyphBlock.kind = document::BlockKind::PARAGRAPH;
  document::AppendTextRun(&singleGlyphBook, &singleGlyphBlock, "x", style);
  singleGlyphBook.blocks.push_back(singleGlyphBlock);
  WideGlyphMeasurer wideMeasurer;
  layout.SetDocument(&singleGlyphBook);
  layout.Reset(config);
  CompleteLayout(&layout, wideMeasurer, 1);
  ExpectNoEmptyPages(layout);
  Expect(layout.Pages().size() == 1 &&
             layout.Pages()[0].lines[0].text.size() == 1,
         "a single oversized codepoint should be emitted once");
}

void TestLayoutTypographyAndOrphans() {
  document::TextStyle style;
  FakeMeasurer measurer;
  layout::IncrementalLayout layout;

  document::Document hyphenBook;
  document::DocumentBlock hyphenBlock;
  hyphenBlock.kind = document::BlockKind::PARAGRAPH;
  document::AppendTextRun(&hyphenBook, &hyphenBlock, "foo—bar", style);
  hyphenBook.blocks.push_back(hyphenBlock);

  layout.SetDocument(&hyphenBook);
  layout::Config hyphenConfig;
  hyphenConfig.viewportWidth = 55;
  hyphenConfig.viewportHeight = 100;
  hyphenConfig.marginPx = 0;
  hyphenConfig.breakOnHyphens = true;
  layout.Reset(hyphenConfig);
  CompleteLayout(&layout, measurer, 1);
  ExpectNoEmptyPages(layout);
  Expect(layout.Pages().size() == 1, "both lines should fit on one page");
  Expect(layout.Pages()[0].lines.size() == 2, "foo—bar should split across 2 lines");
  Expect(layout.Pages()[0].lines[0].text[0].text == "foo—", "line 1 should end with dash");
  Expect(layout.Pages()[0].lines[1].text[0].text == "bar", "line 2 should start with bar");

  hyphenConfig.viewportWidth = 100;
  layout.Reset(hyphenConfig);
  CompleteLayout(&layout, measurer, 1);
  ExpectNoEmptyPages(layout);
  Expect(layout.Pages()[0].lines.size() == 1, "foo—bar should fit on 1 line when width allows");
  Expect(layout.Pages()[0].lines[0].text.size() == 2, "line should contain 2 attached tokens");
  Expect(layout.Pages()[0].lines[0].text[0].x == 0, "first token starts at 0");
  Expect(layout.Pages()[0].lines[0].text[1].x == 48, "second token attaches directly after first with no extra gap");

  // Paragraph Indent Test
  document::Document indentBook;
  document::DocumentBlock indentBlock;
  indentBlock.kind = document::BlockKind::PARAGRAPH;
  document::AppendTextRun(&indentBook, &indentBlock, "firstline secondline thirdline", style);
  indentBook.blocks.push_back(indentBlock);

  layout.SetDocument(&indentBook);
  layout::Config indentConfig;
  indentConfig.viewportWidth = 120;
  indentConfig.viewportHeight = 100;
  indentConfig.marginPx = 0;
  indentConfig.paragraphIndentPx = 20;
  layout.Reset(indentConfig);
  CompleteLayout(&layout, measurer, 1);
  ExpectNoEmptyPages(layout);
  Expect(layout.Pages()[0].lines.size() >= 2, "paragraph should wrap to multiple lines");
  Expect(layout.Pages()[0].lines[0].text[0].x == 20, "first line should be indented by 20px");
  Expect(layout.Pages()[0].lines[1].text[0].x == 0, "second line should have no indent");

  // Heading Orphan Protection Test
  document::Document orphanBook;
  document::DocumentBlock body1;
  body1.kind = document::BlockKind::PARAGRAPH;
  document::AppendTextRun(&orphanBook, &body1, "Body line before heading", style);
  orphanBook.blocks.push_back(body1);

  document::DocumentBlock heading;
  heading.kind = document::BlockKind::HEADING;
  heading.marginAfterPx = 10;
  document::TextStyle headingStyle = style;
  headingStyle.fontScalePercent = 150;
  document::AppendTextRun(&orphanBook, &heading, "Heading Title", headingStyle);
  orphanBook.blocks.push_back(heading);

  document::DocumentBlock body2;
  body2.kind = document::BlockKind::PARAGRAPH;
  document::AppendTextRun(&orphanBook, &body2, "Body content after heading", style);
  orphanBook.blocks.push_back(body2);

  layout.SetDocument(&orphanBook);
  layout::Config orphanConfig;
  orphanConfig.viewportWidth = 300;
  orphanConfig.viewportHeight = 65; // enough for body1 + heading, but NOT heading + body2
  orphanConfig.marginPx = 0;
  orphanConfig.preventHeadingOrphan = true;
  layout.Reset(orphanConfig);
  CompleteLayout(&layout, measurer, 1);
  ExpectNoEmptyPages(layout);
  Expect(layout.Pages().size() >= 2, "heading should be pushed to page 2 to avoid being orphaned");
  Expect(layout.Pages()[0].lines.size() == 1, "page 1 should only have body1");
  Expect(layout.Pages()[1].lines[0].text[0].text == "Heading", "heading should start at top of page 2");
}

class CountingMeasurer : public layout::TextMeasurer {
public:
  mutable int fastCount = 0;
  mutable int slowCount = 0;

  int FastMeasureAscii(const char *text, std::size_t length,
                       const document::TextStyle &style) const override {
    for (std::size_t i = 0; i < length; ++i) {
      unsigned char c = static_cast<unsigned char>(text[i]);
      if (c < 0x20 || c > 0x7E)
        return -1;
    }
    ++fastCount;
    return std::max(1, static_cast<int>(length * 8 * style.fontScalePercent / 100));
  }

  int Measure(const std::string &text,
              const document::TextStyle &style) const override {
    ++slowCount;
    return std::max(1, static_cast<int>(text.size() * 8 * style.fontScalePercent / 100));
  }

  int LineHeight(const document::TextStyle &style) const override {
    return std::max(8, 16 * style.fontScalePercent / 100);
  }
};

void TestFastMeasurePath() {
  // Test default TextMeasurer returns -1 for FastMeasureAscii
  FakeMeasurer fakeMeasurer;
  Expect(fakeMeasurer.FastMeasureAscii("test", 4, document::TextStyle()) == -1,
         "default FastMeasureAscii should return -1");

  // Test IncrementalLayout uses fast path for ASCII and slow path for non-ASCII
  document::Document doc;
  document::TextStyle style;
  style.fontScalePercent = 100;

  document::DocumentBlock block;
  block.kind = document::BlockKind::PARAGRAPH;
  document::AppendTextRun(&doc, &block, "Hello world Привет мир", style);
  doc.blocks.push_back(block);

  layout::IncrementalLayout layout;
  layout.SetDocument(&doc);
  layout::Config config;
  config.viewportWidth = 480;
  config.viewportHeight = 272;
  config.marginPx = 10;
  layout.Reset(config);

  CountingMeasurer countingMeasurer;
  CompleteLayout(&layout, countingMeasurer, 10);
  Expect(layout.IsComplete(), "layout should complete");
  Expect(countingMeasurer.fastCount > 0, "fast path should be used for ASCII tokens");
  Expect(countingMeasurer.slowCount > 0, "fallback path should be used for non-ASCII Cyrillic tokens");
}

} // namespace

int main() {
  TestBareExecutableUsesFallback();
  TestLaunchPathUsesExecutableParent();
  TestJoiningDoesNotDuplicateSeparators();
  TestViewportRoundTrip();
  TestCssCascade();
  TestXhtmlSemanticParsing();
  TestIncrementalLayout();
  TestLayoutRestoreKeepsDocumentOffsets();
  TestLayoutHandlesEmptyAndImageOnlyBlocks();
  TestLayoutMakesProgressOnLongTokens();
  TestLayoutTypographyAndOrphans();
  TestFastMeasurePath();
  std::cout << "host tests passed\n";
  return 0;
}
