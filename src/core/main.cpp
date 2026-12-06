#include "async_chapter_loader.h"
#include "cover_renderer.h"
#include "css_parser.h"
#include "debug_logger.h"
#include "document_model.h"
#include "epub_reader.h"
#include "html_text_extractor.h"
#include "input_handler.h"
#include "inline_image_cache.h"
#include "layout_engine.h"
#include "library_manager.h"
#include "app_paths.h"
#include "power_utils.h"
#include "settings_manager.h"
#include "text_renderer.h"
#include "viewport.h"
#include <SDL2/SDL.h>

static uint32_t lastInputTicks = 0;
static PowerMode currentPowerMode = POWER_MODE_BALANCED;
#include <SDL2/SDL_image.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <pspdisplay.h>
#include <pspkernel.h>
#include <psppower.h>
#include <psprtc.h>
#include <sys/stat.h>
#include <string>
#include <vector>

// PSP Screen Dimensions
#define SCREEN_WIDTH 480
#define SCREEN_HEIGHT 272

// Reader Constraints
#define MAX_CHAPTER_LINES 5000
#define MAX_WORDS 20000
#define WORD_BUFFER_SIZE 262144
#define MAX_LINE_LEN 256

// Reader Layout Constants
#define LAYOUT_MARGIN 24
#define LAYOUT_START_Y 45

struct LineInfo {
  char text[MAX_LINE_LEN];
  TextStyle style;
  int startWordIdx;  // Used for anchor tracking during reflow
  uint64_t cacheKey; // Pre-calculated render key
};

static int layoutMargin = 24;
static int layoutStartY = 45;

static LineInfo chapterLines[MAX_CHAPTER_LINES];
static int totalLines = 0;
static int currentLine = 0;
static int currentChapter = -1;
static float readerFontScale = 1.0f;
static bool isRotated = false;
static Viewport viewport(ViewportOrientation::Landscape);
static bool showChapterMenu = false;
static int linesPerPage = 10;
static int menuSelection = 0;
static int menuScroll = 0;

// Background Layout State
struct LayoutState {
  int chapterIndex = -1;
  int wordIdx = 0;
  int lineCount = 0;
  bool complete = true;
  bool needsReset = false;
  int targetWordIdx = -1; // Resume at this word after reflow
  int anchorWordIdx = 0;  // First word of current page
} layoutState;

static std::vector<int> pageAnchors; // wordIndex for start of each page
static std::vector<int> pageLineStarts; // line index for each page
static int currentPageIdx = 0;
static int targetVisibleOffset = -1;
static bool showStatusOverlay = false;
static CoverRenderer coverRenderer;
static InlineImageCache inlineImageCache;
static async::AsyncChapterLoader asyncLoader;
static document::Document currentDocument;
static layout::IncrementalLayout incrementalLayout;
static layout::Config incrementalLayoutConfig;
static bool useIncrementalLayout = false;
static css::Parser chapterStylesheet;
static std::string persistedBookPath;
static int persistedChapter = -2;
static int persistedWord = -1;
static uint32_t bookmarkNoticeUntil = 0;

static char *words[MAX_WORDS];
static int wordLens[MAX_WORDS];
static TextStyle wordStyles[MAX_WORDS];
static int wordWidths[MAX_WORDS]; // Cached widths for O(N) layout
static char wordBuffer[WORD_BUFFER_SIZE];
static int cachedSpaceWidths[6]; // Cache space width per style
static bool spaceWidthsDirty = true;

enum AppState { STATE_LIBRARY, STATE_READER, STATE_SETTINGS };
static AppState currentState = STATE_LIBRARY;
static AppState previousState = STATE_LIBRARY; // To return from settings

int running = 0;

const char *findStringInsensitive(const char *haystack, const char *needle) {
  if (!haystack || !needle || !*needle)
    return NULL;
  int nlen = strlen(needle);
  int hlen = strlen(haystack);
  for (int i = 0; i <= hlen - nlen; i++) {
    if (strncasecmp(&haystack[i], needle, nlen) == 0)
      return &haystack[i];
  }
  return NULL;
}

struct MetadataCheck {
  bool isRedundant[15];
  int checkedCount;
} metadataCheck = {{false}, 0};

bool isRedundantMetadata(const char *text, const EpubMetadata &meta) {
  if (!text || text[0] == '\0')
    return false;
  if (findStringInsensitive(text, meta.title))
    return true;
  if (findStringInsensitive(text, meta.author))
    return true;
  return false;
}

void ForgetPersistedPosition() {
  persistedBookPath.clear();
  persistedChapter = -2;
  persistedWord = -1;
}

uint64_t BookContentIdentity(const std::string &path);

void PersistReaderPosition(const std::vector<BookEntry> &books,
                           int selectedBook) {
  if (currentState != STATE_READER || currentChapter < 0 ||
      selectedBook < 0 || selectedBook >= static_cast<int>(books.size()))
    return;
  if (targetVisibleOffset >= 0)
    return;

  int wordIndex = 0;
  std::shared_ptr<async::ChapterCacheEntry> entry =
      asyncLoader.GetChapter(currentChapter);
  if (entry) {
    pspepub::LockGuard lock(entry->mutex);
    if (currentPageIdx >= 0 &&
        currentPageIdx < static_cast<int>(entry->publishedPages.size())) {
      wordIndex =
          static_cast<int>(entry->publishedPages[currentPageIdx].visibleStart);
    }
  } else if (currentPageIdx >= 0 &&
             currentPageIdx < static_cast<int>(pageAnchors.size())) {
    wordIndex = pageAnchors[currentPageIdx];
  }
  if (wordIndex < 0)
    wordIndex = 0;

  const std::string &bookPath = books[selectedBook].filename;
  const uint64_t contentIdentity = BookContentIdentity(bookPath);
  if (persistedBookPath == bookPath && persistedChapter == currentChapter &&
      persistedWord == wordIndex)
    return;

  if (SettingsManager::Get().SetProgressAt(
          bookPath.c_str(), currentChapter, static_cast<uint32_t>(wordIndex),
          nullptr, currentPageIdx, contentIdentity, SDL_GetTicks())) {
    persistedBookPath = bookPath;
    persistedChapter = currentChapter;
    persistedWord = wordIndex;
  }
}

TextStyle RendererStyleForDocumentStyle(const document::TextStyle &style) {
  if (style.fontScalePercent >= 175)
    return TextStyle::TITLE;
  if (style.fontScalePercent >= 145)
    return TextStyle::H1;
  if (style.fontScalePercent >= 122)
    return TextStyle::H2;
  if (style.fontScalePercent >= 108 || style.weight >= 600)
    return TextStyle::H3;
  return TextStyle::NORMAL;
}

class SdlLayoutMeasurer : public layout::TextMeasurer {
public:
  explicit SdlLayoutMeasurer(TextRenderer &renderer) : renderer_(renderer) {}

  int FastMeasureAscii(const char *text, std::size_t length,
                       const document::TextStyle &style) const override {
    const TextStyle renderStyle = RendererStyleForDocumentStyle(style);
    int width = renderer_.FastMeasureToken(text, length, renderStyle);
    if (width < 0)
      return -1;
    const int basePercent = renderStyle == TextStyle::NORMAL
                                ? 100
                                : (renderStyle == TextStyle::H1
                                       ? 145
                                       : (renderStyle == TextStyle::H2 ? 122 :
                                          (renderStyle == TextStyle::H3 ? 108 :
                                                                          175)));
    if (style.fontScalePercent != basePercent)
      width = width * std::max(50, style.fontScalePercent) / basePercent;
    return std::max(1, width);
  }

  int Measure(const std::string &text,
              const document::TextStyle &style) const override {
    int fastWidth = FastMeasureAscii(text.data(), text.size(), style);
    if (fastWidth >= 0)
      return fastWidth;

    const TextStyle renderStyle = RendererStyleForDocumentStyle(style);
    int width = renderer_.MeasureTextWidth(text.c_str(), renderStyle);
    const int basePercent = renderStyle == TextStyle::NORMAL
                                ? 100
                                : (renderStyle == TextStyle::H1
                                       ? 145
                                       : (renderStyle == TextStyle::H2 ? 122 :
                                          (renderStyle == TextStyle::H3 ? 108 :
                                                                          175)));
    if (style.fontScalePercent != basePercent)
      width = width * std::max(50, style.fontScalePercent) / basePercent;
    return std::max(1, width);
  }

  int LineHeight(const document::TextStyle &style) const override {
    const TextStyle renderStyle = RendererStyleForDocumentStyle(style);
    int height = renderer_.GetLineHeight(renderStyle);
    if (height <= 0)
      height = 16;
    const int basePercent = renderStyle == TextStyle::NORMAL
                                ? 100
                                : (renderStyle == TextStyle::H1
                                       ? 145
                                       : (renderStyle == TextStyle::H2 ? 122 :
                                          (renderStyle == TextStyle::H3 ? 108 :
                                                                          175)));
    height = height * std::max(50, style.fontScalePercent) / basePercent;
    height = static_cast<int>(height *
                              std::max(0.8f, std::min(3.0f,
                                                       style.lineHeight)));
    return std::max(1, height);
  }

private:
  TextRenderer &renderer_;
};

int ReaderContentTop() { return isRotated ? 18 : layoutStartY; }

int ReaderContentBottom() { return isRotated ? 18 : 25; }

std::string ArchiveParentPath(const std::string &path) {
  const std::size_t slash = path.find_last_of('/');
  return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

std::string LowerAscii(std::string value) {
  for (std::size_t i = 0; i < value.size(); ++i)
    value[i] = static_cast<char>(std::tolower(
        static_cast<unsigned char>(value[i])));
  return value;
}

std::string HtmlTagAttribute(const std::string &tag, const char *name) {
  if (!name || !*name)
    return std::string();
  const std::string lowered = LowerAscii(tag);
  const std::string wanted = LowerAscii(name);
  std::size_t position = 0;
  while ((position = lowered.find(wanted, position)) != std::string::npos) {
    const bool validStart = position == 0 ||
                            !(std::isalnum(static_cast<unsigned char>(
                                lowered[position - 1])) ||
                              lowered[position - 1] == '-' ||
                              lowered[position - 1] == '_');
    const std::size_t afterName = position + wanted.size();
    const bool validEnd = afterName >= lowered.size() ||
                          !(std::isalnum(static_cast<unsigned char>(
                              lowered[afterName])) ||
                            lowered[afterName] == '-' ||
                            lowered[afterName] == '_');
    if (!validStart || !validEnd) {
      position = afterName;
      continue;
    }
    std::size_t cursor = afterName;
    while (cursor < tag.size() &&
           std::isspace(static_cast<unsigned char>(tag[cursor])))
      ++cursor;
    if (cursor >= tag.size() || tag[cursor] != '=') {
      position = afterName;
      continue;
    }
    ++cursor;
    while (cursor < tag.size() &&
           std::isspace(static_cast<unsigned char>(tag[cursor])))
      ++cursor;
    if (cursor >= tag.size())
      return std::string();
    const char quote = (tag[cursor] == '\'' || tag[cursor] == '"')
                           ? tag[cursor++]
                           : '\0';
    const std::size_t begin = cursor;
    while (cursor < tag.size() &&
           ((quote != '\0' && tag[cursor] != quote) ||
            (quote == '\0' && !std::isspace(static_cast<unsigned char>(
                                 tag[cursor])) &&
                              tag[cursor] != '>')))
      ++cursor;
    return tag.substr(begin, std::min<std::size_t>(cursor - begin, 4096));
  }
  return std::string();
}

void LoadChapterStylesheet(EpubReader &reader, const std::string &chapterPath,
                           const char *rawHtml, css::Parser *stylesheet) {
  if (!stylesheet)
    return;
  *stylesheet = css::Parser();
  if (!rawHtml || chapterPath.empty())
    return;

  const std::string html(rawHtml);
  const std::string lowered = LowerAscii(html);
  std::string combined;
  std::size_t position = 0;
  while (position < lowered.size()) {
    const std::size_t open = lowered.find("<link", position);
    if (open == std::string::npos)
      break;
    const std::size_t close = lowered.find('>', open + 5);
    if (close == std::string::npos)
      break;
    const std::string tag = html.substr(open, close - open + 1);
    const std::string rel = LowerAscii(HtmlTagAttribute(tag, "rel"));
    const std::string href = HtmlTagAttribute(tag, "href");
    if ((rel.find("stylesheet") != std::string::npos ||
         (rel.empty() && href.size() >= 4 &&
          LowerAscii(href.substr(href.size() - 4)) == ".css")) &&
        !href.empty()) {
      epub::ResolvedHref resolved;
      if (epub::ResolveHref(chapterPath, href, &resolved)) {
        size_t size = 0;
        reader.ReadEntry(resolved.path.c_str(), nullptr, 0, &size);
        if (size > 0 && size <= 64 * 1024 &&
            combined.size() <= 128 * 1024 - size) {
          std::vector<char> buffer(size + 1, '\0');
          size_t reported = 0;
          if (reader.ReadEntry(resolved.path.c_str(), buffer.data(), size,
                               &reported) &&
              reported == size) {
            combined.append(buffer.data(), size);
            combined.push_back('\n');
          }
        }
      }
    }
    position = close + 1;
  }
  if (!combined.empty())
    stylesheet->Parse(combined, 2048, 32);
}

bool SameBookPathForResume(const std::string &currentPath,
                           const char *storedPath) {
  if (!storedPath || storedPath[0] == '\0')
    return false;
  if (currentPath == storedPath)
    return true;
  const std::string stored(storedPath);
  if (stored.size() >= 6 && stored.compare(0, 6, "books/") == 0 &&
      currentPath.size() > stored.size() &&
      currentPath.compare(currentPath.size() - stored.size(), stored.size(),
                          stored) == 0 &&
      currentPath[currentPath.size() - stored.size() - 1] == '/')
    return true;
  if (currentPath.size() >= 6 && currentPath.compare(0, 6, "books/") == 0 &&
      stored.size() > currentPath.size() &&
      stored.compare(stored.size() - currentPath.size(), currentPath.size(),
                     currentPath) == 0 &&
      stored[stored.size() - currentPath.size() - 1] == '/')
    return true;
  return false;
}

uint64_t BookContentIdentity(const std::string &path) {
  struct stat information;
  if (stat(path.c_str(), &information) != 0)
    return 0;
  uint64_t identity = 14695981039346656037ULL;
  identity ^= static_cast<uint64_t>(information.st_size);
  identity *= 1099511628211ULL;
  identity ^= static_cast<uint64_t>(information.st_mtime);
  identity *= 1099511628211ULL;
  return identity == 0 ? 1 : identity;
}

layout::Config MakeIncrementalLayoutConfig() {
  layout::Config config;
  config.viewportWidth = viewport.Width();
  // Leave room for the reader header/footer used by the existing SDL shell;
  // the incremental builder still owns the actual line/page boundaries.
  config.viewportHeight = std::max(
      1, viewport.Height() - ReaderContentTop() - ReaderContentBottom() +
             2 * layoutMargin);
  config.tate = viewport.IsTate();
  config.marginPx = layoutMargin;
  config.fontScale = readerFontScale;
  switch (SettingsManager::Get().GetSettings().spacing) {
  case SpacingPreset::TIGHT:
    config.lineSpacing = 1.15f;
    config.paragraphSpacing = 0.2f;
    break;
  case SpacingPreset::LOOSE:
    config.lineSpacing = 1.6f;
    config.paragraphSpacing = 0.5f;
    break;
  case SpacingPreset::NORMAL:
  default:
    config.lineSpacing = 1.35f;
    config.paragraphSpacing = 0.35f;
    break;
  }
  return config;
}

void RebuildLegacyLinesFromIncrementalLayout() {
  totalLines = 0;
  pageAnchors.clear();
  pageLineStarts.clear();

  const std::vector<layout::Page> &pages = incrementalLayout.Pages();
  for (std::size_t pageIndex = 0;
       pageIndex < pages.size() && totalLines < MAX_CHAPTER_LINES;
       ++pageIndex) {
    const layout::Page &page = pages[pageIndex];
    if (page.lines.empty())
      continue;
    pageAnchors.push_back(static_cast<int>(page.visibleStart));
    pageLineStarts.push_back(totalLines);
    for (std::size_t lineIndex = 0;
         lineIndex < page.lines.size() && totalLines < MAX_CHAPTER_LINES;
         ++lineIndex) {
      const layout::Line &line = page.lines[lineIndex];
      std::string text;
      TextStyle style = TextStyle::NORMAL;
      for (std::size_t textIndex = 0; textIndex < line.text.size();
           ++textIndex) {
        if (text.empty())
          style = RendererStyleForDocumentStyle(line.text[textIndex].style);
        text += line.text[textIndex].text;
      }
      for (std::size_t imageIndex = 0; imageIndex < line.images.size();
           ++imageIndex) {
        if (!text.empty())
          text += " ";
        text += "[Image";
        if (!line.images[imageIndex].image.alt.empty()) {
          text += ": ";
          text += line.images[imageIndex].image.alt;
        }
        text += "]";
        style = TextStyle::SMALL;
      }
      if (text.empty())
        continue;
      if (text.size() >= MAX_LINE_LEN)
        text.resize(MAX_LINE_LEN - 1);
      std::memset(&chapterLines[totalLines], 0, sizeof(LineInfo));
      std::memcpy(chapterLines[totalLines].text, text.data(), text.size());
      chapterLines[totalLines].text[text.size()] = '\0';
      chapterLines[totalLines].style = style;
      chapterLines[totalLines].startWordIdx =
          static_cast<int>(line.visibleStart);
      chapterLines[totalLines].cacheKey = 0;
      ++totalLines;
    }
  }

  if (pageLineStarts.empty() && totalLines > 0) {
    pageLineStarts.push_back(0);
    pageAnchors.push_back(0);
  }
  linesPerPage = pageLineStarts.size() > 1
                     ? std::max(1, pageLineStarts[1] - pageLineStarts[0])
                     : std::max(1, totalLines);
  if (pageLineStarts.empty()) {
    currentPageIdx = 0;
    currentLine = 0;
  } else {
    currentPageIdx = std::min(
        currentPageIdx, static_cast<int>(pageLineStarts.size()) - 1);
    currentLine = pageLineStarts[currentPageIdx];
  }
}

void resetLayout(int chapterIndex, EpubReader &reader,
                 HtmlTextExtractor &extractor) {
  if (chapterIndex < 0)
    return;

  uint8_t *raw_data = reader.LoadChapter(chapterIndex);
  if (!raw_data)
    return;

  useIncrementalLayout = false;
  currentDocument.Clear();
  document::ParseOptions documentOptions;
  const EpubMetadata &chapterMetadata = reader.GetMetadata();
  std::string chapterPath;
  if (chapterIndex >= 0 &&
      chapterIndex < static_cast<int>(chapterMetadata.spine.size())) {
    const ChapterInfo &chapter = chapterMetadata.spine[chapterIndex];
    chapterPath =
        chapter.hrefPath.empty() ? std::string(chapter.href) : chapter.hrefPath;
    documentOptions.contentBase = ArchiveParentPath(chapterPath);
  }
  LoadChapterStylesheet(reader, chapterPath,
                        reinterpret_cast<const char *>(raw_data),
                        &chapterStylesheet);
  if (!chapterStylesheet.Rules().empty())
    documentOptions.stylesheet = &chapterStylesheet;
  if (extractor.ExtractDocument(reinterpret_cast<const char *>(raw_data),
                                &currentDocument, documentOptions) &&
      !currentDocument.blocks.empty()) {
    incrementalLayoutConfig = MakeIncrementalLayoutConfig();
    incrementalLayout.SetDocument(&currentDocument);
    incrementalLayout.Reset(incrementalLayoutConfig, 0);
    useIncrementalLayout = true;
  }

  memset(wordBuffer, 0, WORD_BUFFER_SIZE);
  memset(words, 0, sizeof(words));
  memset(wordStyles, 0, sizeof(wordStyles));
  memset(wordLens, 0, sizeof(wordLens));

  extractor.ExtractWords((char *)raw_data, words, wordStyles, wordLens,
                         MAX_WORDS, wordBuffer, WORD_BUFFER_SIZE);
  free(raw_data);

  for (int i = 0; i < MAX_WORDS; i++) {
    wordWidths[i] = -1; // -1 means unmeasured
  }
  memset(wordWidths, -1, sizeof(wordWidths)); // Double ensure

  layoutState.chapterIndex = chapterIndex;
  layoutState.wordIdx = 0;
  layoutState.lineCount = 0;
  layoutState.complete = false;
  layoutState.needsReset = false;
  layoutState.targetWordIdx = -1;
  layoutState.anchorWordIdx = 0;

  totalLines = 0;
  currentLine = 0;
  currentPageIdx = 0;
  pageAnchors.clear();
  pageAnchors.reserve(512); // Pre-allocate to prevent heap churn
  pageAnchors.push_back(0); // Page 1 starts at word 0
  pageLineStarts.clear();
  pageLineStarts.reserve(512);
  pageLineStarts.push_back(0);

  metadataCheck.checkedCount = 0;
  memset(metadataCheck.isRedundant, 0, sizeof(metadataCheck.isRedundant));

  DebugLogger::Log("Layout Reset for Ch %d", chapterIndex);
}

void reflowLayout() {
  if (currentChapter < 0)
    return;

  uint32_t currentOffset = 0;
  std::shared_ptr<async::ChapterCacheEntry> entry =
      asyncLoader.GetChapter(currentChapter);
  if (entry) {
    pspepub::LockGuard lock(entry->mutex);
    if (currentPageIdx >= 0 &&
        currentPageIdx < static_cast<int>(entry->publishedPages.size())) {
      currentOffset = entry->publishedPages[currentPageIdx].visibleStart;
    }
  } else if (currentPageIdx >= 0 &&
             currentPageIdx < static_cast<int>(pageAnchors.size())) {
    currentOffset =
        static_cast<uint32_t>(std::max(0, pageAnchors[currentPageIdx]));
  }
  targetVisibleOffset = static_cast<int>(currentOffset);
  layout::Config config = MakeIncrementalLayoutConfig();
  asyncLoader.InvalidateLayout(config, currentOffset);
  DebugLogger::Log("Reflow started: chapter=%d offset=%u", currentChapter,
                   currentOffset);
}

bool processLayout(EpubReader &reader, TextRenderer &renderer,
                   int maxWords = 200) {
  if (layoutState.complete || layoutState.chapterIndex < 0)
    return true;

  if (useIncrementalLayout) {
    SdlLayoutMeasurer measurer(renderer);
    incrementalLayout.Step(measurer, static_cast<std::size_t>(maxWords));
    RebuildLegacyLinesFromIncrementalLayout();
    layoutState.lineCount = totalLines;
    layoutState.complete = incrementalLayout.IsComplete();

    if (layoutState.targetWordIdx >= 0 &&
        !incrementalLayout.Pages().empty() && layoutState.complete) {
      const std::size_t page = incrementalLayout.PageForVisibleOffset(
          static_cast<uint32_t>(layoutState.targetWordIdx), true);
      if (page < pageLineStarts.size()) {
        currentPageIdx = static_cast<int>(page);
        currentLine = pageLineStarts[page];
        layoutState.targetWordIdx = -1;
      }
    }
    return layoutState.complete;
  }

  const int maxWidth = viewport.Width() - 2 * layoutMargin;
  const int availableHeight = viewport.Height() - layoutStartY - 25;
  int baseHeight = renderer.GetLineHeight(TextStyle::NORMAL);

  float spacingMult = 1.35f;
  switch (SettingsManager::Get().GetSettings().spacing) {
  case SpacingPreset::TIGHT:
    spacingMult = 1.15f;
    break;
  case SpacingPreset::NORMAL:
    spacingMult = 1.35f;
    break;
  case SpacingPreset::LOOSE:
    spacingMult = 1.6f;
    break;
  }

  int stepY = (int)(baseHeight * spacingMult);
  linesPerPage = availableHeight / stepY;
  if (linesPerPage < 1)
    linesPerPage = 1;

  const EpubMetadata &meta = reader.GetMetadata();
  int wordsProcessed = 0;

  // Pre-cache space widths for common styles if needed
  if (spaceWidthsDirty) {
    for (int i = 0; i < 6; i++) {
      cachedSpaceWidths[i] = renderer.MeasureTextWidth(" ", (TextStyle)i);
    }
    spaceWidthsDirty = false;
  }

  while (layoutState.wordIdx < MAX_WORDS &&
         words[layoutState.wordIdx] != nullptr && wordsProcessed < maxWords) {
    if (words[layoutState.wordIdx][0] == '\n') {
      layoutState.wordIdx++;
      wordsProcessed++;
      continue;
    }

    int currentLineWidth = 0;
    int lineStartWordIdx = layoutState.wordIdx;
    TextStyle currentLineStyle = wordStyles[layoutState.wordIdx];

    while (layoutState.wordIdx < MAX_WORDS &&
           words[layoutState.wordIdx] != nullptr) {
      if (words[layoutState.wordIdx][0] == '\n')
        break;

      // O(N) Layout: Use cached word widths
      if (wordWidths[layoutState.wordIdx] == -1) {
        wordWidths[layoutState.wordIdx] = renderer.MeasureTextWidth(
            words[layoutState.wordIdx], wordStyles[layoutState.wordIdx]);
      }

      int wordW = wordWidths[layoutState.wordIdx];
      int spaceW =
          (currentLineWidth == 0)
              ? 0
              : cachedSpaceWidths[(int)wordStyles[layoutState.wordIdx]];

      if (currentLineWidth + spaceW + wordW > maxWidth && currentLineWidth > 0)
        break;

      currentLineWidth += spaceW + wordW;
      layoutState.wordIdx++;
      wordsProcessed++;
      if (wordsProcessed >= maxWords)
        break;
    }

    if (layoutState.wordIdx > lineStartWordIdx &&
        totalLines < MAX_CHAPTER_LINES) {
      // Reconstruct line string only once per line
      char *linePtr = chapterLines[totalLines].text;
      int lineLen = 0;
      for (int i = lineStartWordIdx; i < layoutState.wordIdx; i++) {
        int wlen = wordLens[i];
        if (lineLen + wlen + 2 < MAX_LINE_LEN) {
          if (i > lineStartWordIdx) {
            linePtr[lineLen++] = ' ';
          }
          if (words[i]) {
            memcpy(linePtr + lineLen, words[i], wlen);
            lineLen += wlen;
          }
        }
      }
      linePtr[lineLen] = '\0';

      bool redundant = false;
      if (totalLines < 15) {
        redundant = isRedundantMetadata(chapterLines[totalLines].text, meta);
        metadataCheck.isRedundant[totalLines] = redundant;
        metadataCheck.checkedCount = totalLines + 1;
      }

      if (redundant) {
        // Skip metadata noise
      } else {
        chapterLines[totalLines].style = currentLineStyle;
        chapterLines[totalLines].startWordIdx = lineStartWordIdx;
        chapterLines[totalLines].cacheKey =
            renderer.GetCacheKey(linePtr, currentLineStyle);

        // Position Recovery Logic
        if (layoutState.targetWordIdx >= 0 &&
            lineStartWordIdx <= layoutState.targetWordIdx &&
            layoutState.wordIdx > layoutState.targetWordIdx) {
          currentLine = totalLines;
          currentPageIdx = pageAnchors.size() - 1;
          layoutState.targetWordIdx = -1; // Position focused
        }

        totalLines++;
        layoutState.lineCount++;

        // Pagination Tracking
        if (totalLines > 0 && totalLines % linesPerPage == 0) {
          pageAnchors.push_back(layoutState.wordIdx);
          pageLineStarts.push_back(totalLines);
        }
      }
    }

    if (wordsProcessed >= maxWords)
      break;
  }

  if (layoutState.wordIdx >= MAX_WORDS ||
      words[layoutState.wordIdx] == nullptr) {
    layoutState.complete = true;
    DebugLogger::Log("Layout Complete: %d lines", totalLines);
  }

  return layoutState.complete;
}

int main(int argc, char *argv[]) {
  printf("PSP-BookReader: main() starting...\n");
  const AppPaths appPaths =
      ResolveAppPaths(argc > 0 ? argv[0] : nullptr, ".");
  // The package is read-only on some PSP setups, while the data directory is
  // created on first launch. Ignore EEXIST; persistence will report a clear
  // error later if the media is not writable.
  mkdir(appPaths.data.c_str(), 0777);
  const std::string logPath = JoinAppPath(appPaths.data, "debug.log");
  DebugLogger::Init(logPath.c_str());
  DebugLogger::Log("App starting...");
  SettingsManager::Get().ConfigurePaths(
      appPaths.settings.c_str(), appPaths.progress.c_str(),
      appPaths.bookmarks.c_str());
  SettingsManager::Get().Load();
  DebugLogger::Log("Settings Loaded");

  AppSettings &settings = SettingsManager::Get().GetSettings();
  readerFontScale = settings.fontScale;
  showStatusOverlay = settings.showStatus;
  switch (settings.margin) {
  case MarginPreset::NARROW:
    layoutMargin = 10;
    break;
  case MarginPreset::WIDE:
    layoutMargin = 40;
    break;
  case MarginPreset::NORMAL:
  default:
    layoutMargin = 24;
    break;
  }
  DebugLogger::Log("Font scale: %.1f, Themes: %d", readerFontScale,
                   (int)settings.theme);

  scePowerSetClockFrequency(333, 333, 166);
  printf("Initializing SDL...\n");
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER) <
      0) {
    printf("SDL_Init FAILED: %s\n", SDL_GetError());
    return 1;
  }

  SDL_Joystick *joy = nullptr;
  if (SDL_NumJoysticks() > 0) {
    printf("Opening Joystick 0...\n");
    joy = SDL_JoystickOpen(0);
  }

  SDL_Window *window =
      SDL_CreateWindow("PSP-BookReader", SDL_WINDOWPOS_UNDEFINED,
                       SDL_WINDOWPOS_UNDEFINED, 480, 272, 0);
  printf("Creating Renderer...\n");
  SDL_Renderer *sdlRenderer = SDL_CreateRenderer(
      window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);

  SDL_Event event;

  printf("Initializing TextRenderer...\n");
  TextRenderer renderer;
  renderer.Initialize(sdlRenderer);
  renderer.SetViewportOrientation(viewport.Orientation());
  renderer.SetFontAssetDirectory(appPaths.fonts);
  renderer.SetTheme(settings.theme);
  printf("Loading fonts...\n");
  if (!renderer.LoadFont(1.0f)) {
    printf("CRITICAL: Failed to load fonts!\n");
  }

  SdlLayoutMeasurer measurer(renderer);

  LibraryManager library;
  printf("Library Object Initialized (Deferred Scan)\n");

  EpubReader reader;
  HtmlTextExtractor htmlExtractor;

  InputHandler input;
  running = 1;

  int libSelection = 0;
  uint32_t frameCount = 0;
  bool isScanning = true;
  DebugLogger::Log("Entering main loop");

  int settingsSelection = 0;

  while (running) {
    frameCount++;
    input.Update();

    // --- Power Management Logic ---
    PowerMode targetMode = POWER_MODE_BALANCED;
    bool isIdle = (SDL_GetTicks() - lastInputTicks > 2000);

    if (isScanning) {
      targetMode = POWER_MODE_PERFORMANCE;
    } else if (isIdle) {
      targetMode = POWER_MODE_SAVING;
    }

    if (targetMode != currentPowerMode) {
      SetPowerMode(targetMode);
      currentPowerMode = targetMode;
      DebugLogger::Log("PowerMode changed: %d", (int)targetMode);
    }

    // --- Frame Throttling ---
    if (currentPowerMode == POWER_MODE_SAVING) {
      SDL_Delay(32); // ~30 FPS or less wakeups
    } else {
      SDL_Delay(1); // Standard yielding
    }
    const auto &books = library.GetBooks();
    while (SDL_PollEvent(&event)) {
      if (event.type == SDL_QUIT)
        running = 0;
      input.ProcessEvent(event);
      lastInputTicks = SDL_GetTicks(); // Activity detected
    }

    if (input.HasActiveInput()) {
      lastInputTicks = SDL_GetTicks(); // Continuous activity
    }
    if (input.StartPressed()) {
      if (currentState == STATE_READER) {
        // Return to Library
        if (currentChapter >= 0 && !books.empty() && libSelection >= 0 &&
            libSelection < (int)books.size()) {
          PersistReaderPosition(books, libSelection);
        }
        asyncLoader.Stop();
        asyncLoader.Clear();
        currentState = STATE_LIBRARY;
        renderer.SetFontMode(FontMode::SMART);
        renderer.LoadFont(1.0f);
        renderer.ClearCache();
      } else if (currentState == STATE_SETTINGS) {
        currentState = previousState;
        SettingsManager::Get().Save();
      } else if (currentState == STATE_LIBRARY) {
        running = 0;
      }
    }

    if (input.SelectPressed()) {
      if (currentState == STATE_READER) {
        DebugLogger::Log("Input: SELECT pressed in READER -> SETTINGS");
        previousState = STATE_READER;
        currentState = STATE_SETTINGS;
        settingsSelection = 0;
      } else if (currentState == STATE_SETTINGS) {
        DebugLogger::Log("Input: SELECT pressed in SETTINGS -> Return");
        currentState = previousState;
        SettingsManager::Get().Save();
      }
    }

    if (input.CirclePressed() && currentState == STATE_SETTINGS) {
      currentState = previousState;
      SettingsManager::Get().Save();
      continue;
    }

    if (input.Exit()) {
      // Handled
    }

    const ThemeColors &themeColors = renderer.GetThemeColors();

    if (currentState == STATE_LIBRARY) {
      if (isScanning) {
        SDL_SetRenderDrawColor(sdlRenderer, 15, 15, 20, 255);
        SDL_RenderClear(sdlRenderer);
        renderer.RenderTextCentered("SCANNING LIBRARY...", 120, 0xFFFFFFFF,
                                    TextStyle::H2);
        SDL_RenderPresent(sdlRenderer);
        library.ScanDirectory(appPaths.books, appPaths.libraryCache);
        isScanning = false;
        DebugLogger::Log("Library scanned. Count: %d",
                         (int)library.GetBooks().size());
        continue;
      }

      // --- LIBRARY LOGIC ---
      const auto &books = library.GetBooks();
      if (!books.empty()) {
        if (input.LeftPressed())
          libSelection = std::max(0, libSelection - 1);
        if (input.RightPressed())
          libSelection = std::min((int)books.size() - 1, libSelection + 1);
        if (input.LTriggerPressed())
          libSelection = std::max(0, libSelection - 4);
        if (input.RTriggerPressed())
          libSelection = std::min((int)books.size() - 1, libSelection + 4);

        if (input.CrossPressed()) {
          // DebugLogger::Log("Opening book: %s",
          //                  books[libSelection].filename.c_str());
          if (reader.Open(books[libSelection].filename.c_str())) {
            // Inline image paths are only unique within the active EPUB.
            // Drop the previous book's textures before the new archive is
            // used, while retaining them across ordinary page turns/reflow.
            inlineImageCache.Clear();
            // DebugLogger::Log("Book opened successfully");
            currentState = STATE_READER;
            currentChapter = -1;
            currentPageIdx = 0;
            targetVisibleOffset = -1;
            ForgetPersistedPosition();
            layoutState.complete = true;
            layoutState.chapterIndex = -1;
            renderer.LoadFont(readerFontScale);
            renderer.SetTheme(SettingsManager::Get().GetSettings().theme);

            // Initialize and start asyncLoader
            asyncLoader.Stop();
            asyncLoader.Init(&reader, &measurer);
            asyncLoader.SetConfig(MakeIncrementalLayoutConfig());
            asyncLoader.SetTotalChapters(
                static_cast<int>(reader.GetMetadata().spine.size()));
            asyncLoader.Start();

            // Resume Logic
            const storage::BookProgressRecord *storedProgress = nullptr;
            const storage::ReaderStateStore &readerState =
                SettingsManager::Get().GetReaderState();
            const uint64_t contentIdentity =
                BookContentIdentity(books[libSelection].filename);
            for (std::size_t progressIndex = 0;
                 progressIndex < readerState.ProgressCount();
                 ++progressIndex) {
              const storage::BookProgressRecord *candidate =
                  readerState.ProgressAt(progressIndex);
              if (candidate && SameBookPathForResume(
                                   books[libSelection].filename,
                                   candidate->bookPath) &&
                  (contentIdentity == 0 || candidate->contentIdentity == 0 ||
                   candidate->contentIdentity == contentIdentity)) {
                storedProgress = candidate;
                break;
              }
            }
            const BookProgress &legacyProgress =
                SettingsManager::Get().GetProgress();
            if (storedProgress) {
              currentChapter = storedProgress->position.chapterIndex;
              if (currentChapter >= 0 &&
                  currentChapter <
                      static_cast<int>(reader.GetMetadata().spine.size())) {
                targetVisibleOffset =
                    static_cast<int>(storedProgress->position.visibleOffset);
                asyncLoader.RequestChapter(
                    currentChapter,
                    static_cast<uint32_t>(targetVisibleOffset));
              } else {
                currentChapter = -1;
              }
            } else if (SameBookPathForResume(books[libSelection].filename,
                                              legacyProgress.path)) {
              currentChapter = legacyProgress.chapterIndex;
              if (currentChapter >= 0 &&
                  currentChapter <
                      static_cast<int>(reader.GetMetadata().spine.size())) {
                targetVisibleOffset =
                    std::max<int32_t>(0, legacyProgress.wordIndex);
                asyncLoader.RequestChapter(
                    currentChapter,
                    static_cast<uint32_t>(targetVisibleOffset));
              } else {
                currentChapter = -1;
              }
            } else {
              // First time opening book: jump directly into chapter 0 like CrossPoint!
              currentChapter = 0;
              currentPageIdx = 0;
              targetVisibleOffset = 0;
              asyncLoader.RequestChapter(0, 0);
            }

            const char *lang = reader.GetMetadata().language;
            if (lang &&
                (strncmp(lang, "zh", 2) == 0 || strncmp(lang, "ja", 2) == 0 ||
                 strncmp(lang, "ko", 2) == 0)) {
              renderer.SetFontMode(FontMode::FALLBACK_ONLY);
              DebugLogger::Log("Language: %s -> Mode: FALLBACK_ONLY", lang);
            } else {
              renderer.SetFontMode(FontMode::INTER_ONLY);
              DebugLogger::Log("Language: %s -> Mode: INTER_ONLY",
                               lang ? lang : "none");
            }

            if (!renderer.IsValid()) {
              DebugLogger::Log("ERROR: Fonts failed to load!");
            }
            renderer.ClearCache();
          } else {
            DebugLogger::Log("Failed to open book");
          }
        }
      }

      // --- LIBRARY RENDER ---
      SDL_SetRenderDrawColor(sdlRenderer, 24, 26, 31, 255);
      SDL_RenderClear(sdlRenderer);

      // Status Header
      ScePspDateTime pspTime;
      sceRtcGetCurrentClockLocalTime(&pspTime);
      int battery = scePowerGetBatteryLifePercent();
      char statusBuf[64];
      snprintf(statusBuf, sizeof(statusBuf), "%02d:%02d  |  %d%%", pspTime.hour,
               pspTime.minute, battery);
      renderer.RenderText(statusBuf, 32, 14, 0xFF888888, TextStyle::SMALL);

      char countBuf[32];
      snprintf(countBuf, 32, "%d books", (int)books.size());
      renderer.RenderText(countBuf, 400, 14, 0xFF888888, TextStyle::SMALL);

      if (books.empty()) {
        renderer.RenderTextCentered("No books found in /books/", 120,
                                    0xFF888888);
      } else {
        int startX = 36;
        int spacing = 104;
        int scrollOffset = (libSelection > 3) ? (libSelection - 3) : 0;
        for (int i = 0; i < (int)books.size(); i++) {
          if (i >= scrollOffset && i < scrollOffset + 4) {
            library.LoadThumbnail(sdlRenderer, i);
          } else {
            if (abs(i - libSelection) > 6) {
              library.UnloadThumbnail(i);
            }
          }
        }

        for (int i = 0; i < 4 && (scrollOffset + i) < (int)books.size(); i++) {
          int idx = scrollOffset + i;
          const auto &book = books[idx];
          int bx = startX + i * spacing;
          int by = 38;

          int w = book.thumbW;
          int h = book.thumbH;
          if (w <= 0 || h <= 0) {
            w = 96;
            h = 144;
          }

          // Subtle shadow
          SDL_SetRenderDrawBlendMode(sdlRenderer, SDL_BLENDMODE_BLEND);
          SDL_SetRenderDrawColor(sdlRenderer, 0, 0, 0, 120);
          SDL_Rect shadow = {bx + 2, by + 3, w, h};
          SDL_RenderFillRect(sdlRenderer, &shadow);

          // Content
          SDL_Rect dst = {bx, by, w, h};
          if (book.thumbnail) {
            SDL_RenderCopy(sdlRenderer, book.thumbnail, nullptr, &dst);
          } else {
            SDL_SetRenderDrawColor(sdlRenderer, 40, 44, 52, 255);
            SDL_RenderFillRect(sdlRenderer, &dst);

            SDL_SetRenderDrawColor(sdlRenderer, 55, 60, 72, 255);
            SDL_RenderDrawRect(sdlRenderer, &dst);
          }

          // Crisp selection border
          if (idx == libSelection) {
            SDL_SetRenderDrawColor(sdlRenderer, 220, 225, 235, 255);
            SDL_Rect border = {bx - 2, by - 2, w + 4, h + 4};
            SDL_RenderDrawRect(sdlRenderer, &border);
            SDL_Rect border2 = {bx - 1, by - 1, w + 2, h + 2};
            SDL_RenderDrawRect(sdlRenderer, &border2);
          }
        }

        // Selected book metadata bar
        SDL_SetRenderDrawBlendMode(sdlRenderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(sdlRenderer, 32, 35, 42, 255);
        SDL_Rect metaBar = {0, 198, 480, 74};
        SDL_RenderFillRect(sdlRenderer, &metaBar);
        SDL_SetRenderDrawColor(sdlRenderer, 45, 49, 58, 255);
        SDL_RenderDrawLine(sdlRenderer, 0, 198, 480, 198);

        const auto &sel = books[libSelection];
        renderer.RenderText(sel.title.c_str(), 32, 206, 0xFFFFFFFF,
                            TextStyle::NORMAL);
        renderer.RenderText(sel.author.c_str(), 32, 232, 0xFF999999,
                            TextStyle::SMALL);

        // Pagination indicator dots
        for (int i = 0; i < (int)books.size() && i < 20; i++) {
          int totalW = (int)books.size() * 8;
          int dotX = 240 - (totalW / 2) + i * 8;
          if (i == libSelection)
            SDL_SetRenderDrawColor(sdlRenderer, 220, 225, 235, 255);
          else
            SDL_SetRenderDrawColor(sdlRenderer, 80, 85, 95, 200);
          SDL_Rect dot = {dotX, 258, 4, 4};
          SDL_RenderFillRect(sdlRenderer, &dot);
        }
      }
    } else if (currentState == STATE_READER) {
      // --- READER LOGIC ---
      const EpubMetadata &meta = reader.GetMetadata();
      if (currentChapter >= static_cast<int>(meta.spine.size())) {
        currentChapter = -1;
      }
      if (meta.spine.empty())
        showChapterMenu = false;

      if (showChapterMenu) {
        int visibleMax = isRotated ? 22 : 10;
        if (input.UpPressed()) {
          menuSelection = std::max(0, menuSelection - 1);
          if (menuSelection < menuScroll)
            menuScroll = menuSelection;
        }
        if (input.DownPressed()) {
          menuSelection =
              std::min((int)meta.spine.size() - 1, menuSelection + 1);
          if (menuSelection >= menuScroll + visibleMax)
            menuScroll = menuSelection - visibleMax + 1;
        }
        if (input.CrossPressed()) {
          currentChapter = menuSelection;
          currentPageIdx = 0;
          targetVisibleOffset = 0;
          asyncLoader.RequestChapter(currentChapter, 0);
          showChapterMenu = false;
          renderer.ClearCache();
        }
        if (input.TrianglePressed())
          showChapterMenu = false;
        if (input.CirclePressed())
          showChapterMenu = false;
      } else {
        if (input.NextPage()) {
          if (currentChapter == -1) {
            currentChapter = 0;
            currentPageIdx = 0;
            targetVisibleOffset = 0;
            asyncLoader.RequestChapter(currentChapter, 0);
            renderer.ClearCache();
          } else {
            std::shared_ptr<async::ChapterCacheEntry> entry =
                asyncLoader.GetChapter(currentChapter);
            bool isComplete =
                entry && entry->complete.load(std::memory_order_acquire);
            int pageCount = 0;
            if (entry) {
              pspepub::LockGuard chLock(entry->mutex);
              pageCount = static_cast<int>(entry->publishedPages.size());
            }

            if (currentPageIdx + 1 < pageCount) {
              ++currentPageIdx;
            } else if (!isComplete) {
              // Background worker is still computing more pages
            } else if (currentChapter < static_cast<int>(meta.spine.size()) - 1) {
              currentChapter++;
              currentPageIdx = 0;
              targetVisibleOffset = 0;
              asyncLoader.RequestChapter(currentChapter, 0);
              renderer.ClearCache();
            }
          }
        }
        if (input.PrevPage()) {
          if (currentPageIdx > 0) {
            --currentPageIdx;
          } else if (currentChapter > 0) {
            currentChapter--;
            targetVisibleOffset = 0x7FFFFFFF;
            currentPageIdx = 0;
            asyncLoader.RequestChapter(
                currentChapter, static_cast<uint32_t>(targetVisibleOffset));
            std::shared_ptr<async::ChapterCacheEntry> prevEntry =
                asyncLoader.GetChapter(currentChapter);
            if (prevEntry &&
                prevEntry->complete.load(std::memory_order_acquire)) {
              pspepub::LockGuard chLock(prevEntry->mutex);
              if (!prevEntry->publishedPages.empty()) {
                currentPageIdx =
                    static_cast<int>(prevEntry->publishedPages.size()) - 1;
                targetVisibleOffset = -1;
              }
            }
            renderer.ClearCache();
          } else if (currentChapter == 0) {
            currentChapter = -1;
            targetVisibleOffset = -1;
            currentPageIdx = 0;
          }
        }
        if (input.CirclePressed()) {
          isRotated = !isRotated;
          viewport.SetOrientation(isRotated ? ViewportOrientation::Tate
                                             : ViewportOrientation::Landscape);
          renderer.SetViewportOrientation(viewport.Orientation());
          reflowLayout();
          renderer.ClearCache();
        }
        if (input.SquarePressed() && currentChapter >= 0 &&
            libSelection >= 0 && libSelection < static_cast<int>(books.size())) {
          int wordIndex = 0;
          std::shared_ptr<async::ChapterCacheEntry> entry =
              asyncLoader.GetChapter(currentChapter);
          if (entry) {
            pspepub::LockGuard lock(entry->mutex);
            if (currentPageIdx >= 0 &&
                currentPageIdx < static_cast<int>(entry->publishedPages.size())) {
              wordIndex = static_cast<int>(
                  entry->publishedPages[currentPageIdx].visibleStart);
            }
          }
          const char *label =
              currentChapter < static_cast<int>(meta.spine.size())
                  ? meta.spine[currentChapter].title
                  : "Bookmark";
          if (SettingsManager::Get().AddBookmarkAt(
                  books[libSelection].filename.c_str(), currentChapter,
                  wordIndex < 0 ? 0u : static_cast<uint32_t>(wordIndex),
                  nullptr, label, nullptr, currentPageIdx,
                  BookContentIdentity(books[libSelection].filename),
                  SDL_GetTicks())) {
            bookmarkNoticeUntil = SDL_GetTicks() + 1200;
            DebugLogger::Log("Bookmark added: chapter=%d offset=%d",
                             currentChapter, wordIndex);
          }
        }
        if (input.TrianglePressed()) {
          showChapterMenu = true;
          menuSelection = (currentChapter < 0) ? 0 : currentChapter;
          menuScroll = std::max(0, menuSelection - 3);
        }

        if (input.UpPressed()) {
          readerFontScale = std::min(3.0f, readerFontScale + 0.1f);
          renderer.LoadFont(readerFontScale);
          reflowLayout();
          renderer.ClearCache();
        }
        if (input.DownPressed()) {
          readerFontScale = std::max(0.4f, readerFontScale - 0.1f);
          renderer.LoadFont(readerFontScale);
          reflowLayout();
          renderer.ClearCache();
        }
      } // End if(!showChapterMenu)

      // --- READER RENDER ---
      SDL_SetRenderDrawColor(sdlRenderer, (themeColors.background >> 0) & 0xFF,
                             (themeColors.background >> 8) & 0xFF,
                             (themeColors.background >> 16) & 0xFF, 255);
      SDL_RenderClear(sdlRenderer);

      if (currentChapter == -1) {
        if (isRotated) {
          renderer.RenderTextCentered(meta.author, 160, 0xFFFFFFFF,
                                      TextStyle::H2, 90.0f);

          int titleW = renderer.MeasureTextWidth(meta.title, TextStyle::TITLE);
          if (titleW > 260) {
            std::string t1 = meta.title;
            std::string t2 = "";
            size_t mid = t1.length() / 2;
            size_t split = t1.find(' ', mid); // Try forward first
            if (split == std::string::npos)
              split = t1.find_last_of(' ', mid); // Then backward

            if (split != std::string::npos) {
              t2 = t1.substr(split + 1);
              t1 = t1.substr(0, split);
              renderer.RenderTextCentered(t1.c_str(), 200, 0xFFFFFFFF,
                                          TextStyle::TITLE, 90.0f);
              renderer.RenderTextCentered(t2.c_str(), 240, 0xFFFFFFFF,
                                          TextStyle::TITLE, 90.0f);
            } else {
              renderer.RenderTextCentered(meta.title, 200, 0xFFFFFFFF,
                                          TextStyle::TITLE, 90.0f);
            }
          } else {
            renderer.RenderTextCentered(meta.title, 200, 0xFFFFFFFF,
                                        TextStyle::TITLE, 90.0f);
          }
        } else {
          int authorY = isRotated ? 60 : 80;
          int titleY = authorY + (int)(40 * readerFontScale);
          renderer.RenderTextCentered(meta.author, authorY, 0xFFFFFFFF,
                                      TextStyle::H2, 0.0f);
          renderer.RenderTextCentered(meta.title, titleY, 0xFFFFFFFF,
                                      TextStyle::TITLE, 0.0f);
        }
      } else {
        const char *headerTitle = meta.spine[currentChapter].title;
        if (isRotated)
          renderer.RenderTextCentered(headerTitle, 10, 0xFF888888,
                                      TextStyle::SMALL, 90.0f);
        else
          renderer.RenderTextCentered(headerTitle, 10, 0xFF888888,
                                      TextStyle::SMALL, 0.0f);

        std::shared_ptr<async::ChapterCacheEntry> entry =
            asyncLoader.GetChapter(currentChapter);

        layout::Page currentPage;
        bool hasPage = false;
        bool chapterHasError = false;
        std::string chapterError;

        if (entry) {
          chapterHasError = entry->hasError.load(std::memory_order_acquire);
          if (chapterHasError) {
            chapterError = entry->errorMessage;
          } else if (entry->page0Ready.load(std::memory_order_acquire)) {
            pspepub::LockGuard chLock(entry->mutex);
            int totalChapterPages =
                static_cast<int>(entry->publishedPages.size());
            if (totalChapterPages > 0) {
              if (targetVisibleOffset >= 0) {
                if (targetVisibleOffset == 0x7FFFFFFF) {
                  if (entry->complete.load(std::memory_order_acquire)) {
                    currentPageIdx = totalChapterPages - 1;
                    targetVisibleOffset = -1;
                  }
                } else {
                  if (entry->complete.load(std::memory_order_acquire) ||
                      entry->publishedPages.back().visibleStart >=
                          static_cast<uint32_t>(targetVisibleOffset)) {
                    std::size_t found = 0;
                    for (std::size_t i = 0; i < entry->publishedPages.size();
                         ++i) {
                      if (entry->publishedPages[i].visibleStart <=
                          static_cast<uint32_t>(targetVisibleOffset)) {
                        found = i;
                      } else {
                        break;
                      }
                    }
                    currentPageIdx = static_cast<int>(found);
                    targetVisibleOffset = -1;
                  }
                }
              }

              if (targetVisibleOffset < 0) {
                if (currentPageIdx >= totalChapterPages)
                  currentPageIdx = totalChapterPages - 1;
                if (currentPageIdx < 0)
                  currentPageIdx = 0;
                currentPage = entry->publishedPages[currentPageIdx];
                hasPage = true;
              }
            }
          }
        }

        if (chapterHasError) {
          const char *msg = chapterError.empty() ? "Error loading chapter"
                                                 : chapterError.c_str();
          if (isRotated) {
            renderer.RenderTextCentered(msg, 120, themeColors.dimmed,
                                        TextStyle::NORMAL, 90.0f);
          } else {
            renderer.RenderTextCentered(msg, 120, themeColors.dimmed,
                                        TextStyle::NORMAL, 0.0f);
          }
        } else if (!hasPage) {
          if (isRotated) {
            renderer.RenderTextCentered("Loading chapter...", 120,
                                        themeColors.dimmed, TextStyle::NORMAL,
                                        90.0f);
          } else {
            renderer.RenderTextCentered("Loading chapter...", 120,
                                        themeColors.dimmed, TextStyle::NORMAL,
                                        0.0f);
          }
        } else {
          // Render lines directly from the layout engine in both orientations.
          const int layoutYOffset = ReaderContentTop() - layoutMargin;
          for (std::size_t lineIndex = 0;
               lineIndex < currentPage.lines.size(); ++lineIndex) {
            const layout::Line &line = currentPage.lines[lineIndex];
            for (std::size_t imageIndex = 0; imageIndex < line.images.size();
                 ++imageIndex) {
              const layout::PositionedImage &positioned =
                  line.images[imageIndex];
              const SDL_Rect imageRect = {
                  positioned.x, positioned.y + layoutYOffset, positioned.width,
                  positioned.height};
              if (!inlineImageCache.Draw(sdlRenderer, reader, positioned.image,
                                         viewport, imageRect)) {
                std::string fallback = "[Image";
                if (!positioned.image.alt.empty()) {
                  fallback += ": ";
                  fallback += positioned.image.alt;
                }
                fallback += "]";
                const uint64_t key = renderer.GetCacheKey(
                    fallback.c_str(), TextStyle::SMALL);
                renderer.RenderTextInLogicalViewport(
                    fallback.c_str(), key, positioned.x,
                    positioned.y + layoutYOffset, themeColors.dimmed,
                    TextStyle::SMALL);
              }
            }
            // Render text tokens batched by style to dramatically reduce draw calls & cache thrashing
            std::size_t textIdx = 0;
            while (textIdx < line.text.size()) {
              if (line.text[textIdx].text.empty()) {
                ++textIdx;
                continue;
              }
              const TextStyle style =
                  RendererStyleForDocumentStyle(line.text[textIdx].style);
              const int startX = line.text[textIdx].x;
              std::string batchedText = line.text[textIdx].text;
              std::size_t nextIdx = textIdx + 1;
              while (nextIdx < line.text.size()) {
                const TextStyle nextStyle =
                    RendererStyleForDocumentStyle(line.text[nextIdx].style);
                if (nextStyle != style)
                  break;
                // If previous token doesn't end with space and next doesn't start with space, add a space
                if (!batchedText.empty() && batchedText.back() != ' ' &&
                    !line.text[nextIdx].text.empty() && line.text[nextIdx].text.front() != ' ') {
                  batchedText.push_back(' ');
                }
                batchedText += line.text[nextIdx].text;
                ++nextIdx;
              }

              int renderX = startX;
              if (line.text.size() == 1 && style != TextStyle::NORMAL &&
                  style != TextStyle::SMALL) {
                renderX = std::max(0, (viewport.Width() - line.width) / 2);
              }

              const uint64_t key =
                  renderer.GetCacheKey(batchedText.c_str(), style);
              const uint32_t color = style == TextStyle::NORMAL
                                         ? themeColors.text
                                         : themeColors.heading;
              renderer.RenderTextInLogicalViewport(
                  batchedText.c_str(), key, renderX,
                  line.y + layoutYOffset, color, style);

              textIdx = nextIdx;
            }
          }
        }
      }

      // Render Common Reader UI (Overlay & Counter)
      if (showStatusOverlay) {
        ScePspDateTime pspTime;
        sceRtcGetCurrentClockLocalTime(&pspTime);
        int battery = scePowerGetBatteryLifePercent();

        char statusBuf[64];
        snprintf(statusBuf, sizeof(statusBuf), "%02d:%02d  |  %d%%",
                 pspTime.hour, pspTime.minute, battery);

        SDL_SetRenderDrawBlendMode(sdlRenderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(sdlRenderer, 0, 0, 0, 180);

        if (isRotated) {
          // SDL_Rect bg = {445, 0, 35, 272};
          // SDL_RenderFillRect(sdlRenderer, &bg);
          renderer.RenderText(statusBuf, 448, 10, themeColors.text,
                              TextStyle::SMALL, 90.0f);
        } else {
          // SDL_Rect bg = {0, 0, 480, 25};
          // SDL_RenderFillRect(sdlRenderer, &bg);
          renderer.RenderText(statusBuf, 10, 5, themeColors.text,
                              TextStyle::SMALL, 0.0f);
        }
      }

      if (currentChapter >= 0 && !showChapterMenu &&
          asyncLoader.IsPage0Ready(currentChapter)) {
        char pageBuf[16];
        snprintf(pageBuf, sizeof(pageBuf), "%d", currentPageIdx + 1);
        if (isRotated) {
          renderer.RenderTextCentered(pageBuf, 455, 0xFF888888,
                                      TextStyle::SMALL, 90.0f);
        } else {
          renderer.RenderTextCentered(pageBuf, 247, 0xFF888888,
                                      TextStyle::SMALL, 0.0f);
        }
      }

      if (static_cast<int32_t>(SDL_GetTicks() - bookmarkNoticeUntil) < 0) {
        if (isRotated)
          renderer.RenderTextCentered("BOOKMARK SAVED", 215, 0xFFFFFFFF,
                                      TextStyle::SMALL, 90.0f);
        else
          renderer.RenderTextCentered("BOOKMARK SAVED", 225, 0xFFFFFFFF,
                                      TextStyle::SMALL, 0.0f);
      }

      if (showChapterMenu) {
        const EpubMetadata &meta = reader.GetMetadata();
        SDL_SetRenderDrawBlendMode(sdlRenderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(sdlRenderer, 0, 0, 0, 230);
        SDL_Rect overlay = {0, 0, 480, 272};
        SDL_RenderFillRect(sdlRenderer, &overlay);

        int menuX = isRotated ? 10 : 40;
        int menuY = 40;
        int menuWidth = isRotated ? 250 : 400;
        int visibleItems = isRotated ? 22 : 12;

        for (int i = 0;
             i < visibleItems && (menuScroll + i) < (int)meta.spine.size();
             i++) {
          int idx = menuScroll + i;
          const char *title = meta.spine[idx].title;
          uint32_t color = (idx == menuSelection) ? 0xFFFFFFFF : 0xFF888888;

          if (idx == menuSelection) {
            SDL_SetRenderDrawColor(sdlRenderer, 255, 255, 255, 40);
            if (isRotated) {
              SDL_Rect selRect = {480 - (menuY + i * 18) - 22, menuX - 5, 24,
                                  menuWidth + 10};
              SDL_RenderFillRect(sdlRenderer, &selRect);
            } else {
              SDL_Rect selRect = {menuX - 5, menuY + i * 18, menuWidth + 10,
                                  18};
              SDL_RenderFillRect(sdlRenderer, &selRect);
            }
          }

          int textW = renderer.MeasureTextWidth(title, TextStyle::NORMAL);
          int offset = 0;
          bool clipped = false;

          if (idx == menuSelection && textW > menuWidth) {
            uint32_t ticks = SDL_GetTicks();
            offset = (ticks / 20) % (textW + 60);
            if (offset > textW + 20)
              offset = -20;
            if (offset < 0)
              offset = 0;
            clipped = true;
          }

          if (isRotated) {
            int visualY = menuY + i * 18;
            if (clipped) {
              SDL_Rect clip = {480 - visualY - 22, menuX, 24, menuWidth};
              SDL_RenderSetClipRect(sdlRenderer, &clip);
            }
            renderer.RenderText(title, 480 - visualY, menuX - offset, color,
                                TextStyle::NORMAL, 90.0f);
            if (clipped)
              SDL_RenderSetClipRect(sdlRenderer, NULL);
          } else {
            if (clipped) {
              SDL_Rect clip = {menuX, menuY + i * 18, menuWidth, 20};
              SDL_RenderSetClipRect(sdlRenderer, &clip);
            }
            renderer.RenderText(title, menuX - offset, menuY + i * 18, color,
                                TextStyle::NORMAL, 0.0f);
            if (clipped)
              SDL_RenderSetClipRect(sdlRenderer, NULL);
          }
        }
      }
    } else if (currentState == STATE_SETTINGS) {
      // --- SETTINGS LOGIC ---
      if (input.UpPressed())
        settingsSelection = std::max(0, settingsSelection - 1);
      if (input.DownPressed())
        settingsSelection = std::min(5, settingsSelection + 1);

      if (input.LeftPressed() || input.RightPressed() || input.CrossPressed()) {
        int dir = input.LeftPressed() ? -1 : 1;
        // Cross always advances like Right
        if (input.CrossPressed())
          dir = 1;

        AppSettings &s = SettingsManager::Get().GetSettings();
        switch (settingsSelection) {
        case 0: // Theme
          s.theme = (Theme)(((int)s.theme + dir + 3) % 3);
          renderer.SetTheme(s.theme);
          break;
        case 1: // Font Size
        {
          float f = s.fontScale + (0.2f * dir);
          if (f > 3.0f)
            f = 3.0f;
          if (f < 0.6f)
            f = 0.6f;
          s.fontScale = f;
          readerFontScale = f;
          renderer.LoadFont(readerFontScale);
          reflowLayout();
          renderer.ClearCache();
        } break;
        case 2: // Margins
          s.margin = (MarginPreset)(((int)s.margin + dir + 3) % 3);
          switch (s.margin) {
          case MarginPreset::NARROW:
            layoutMargin = 10;
            break;
          case MarginPreset::NORMAL:
            layoutMargin = 24;
            break;
          case MarginPreset::WIDE:
            layoutMargin = 40;
            break;
          }
          reflowLayout();
          renderer.ClearCache();
          break;
        case 3: // Spacing
          s.spacing = (SpacingPreset)(((int)s.spacing + dir + 3) % 3);
          reflowLayout();
          renderer.ClearCache();
          break;
        case 4: // Status Overlay
          s.showStatus = !s.showStatus;
          showStatusOverlay = s.showStatus;
          break;
        case 5: // Back to Library
          if (input.CrossPressed() || input.CirclePressed() ||
              input.RightPressed()) {
            asyncLoader.Stop();
            asyncLoader.Clear();
            currentState = STATE_LIBRARY;
            renderer.SetFontMode(FontMode::SMART);
            renderer.LoadFont(1.0f);
            renderer.ClearCache();
          }
          break;
        }
      }

      // --- SETTINGS RENDER ---
      const ThemeColors &tc = renderer.GetThemeColors();
      SDL_SetRenderDrawColor(sdlRenderer, (tc.background >> 0) & 0xFF,
                             (tc.background >> 8) & 0xFF,
                             (tc.background >> 16) & 0xFF, 255);
      SDL_RenderClear(sdlRenderer);

      // renderer.RenderTextCentered("SETTINGS", 20, tc.heading, TextStyle::H1);

      const char *options[] = {"Theme",       "Font Size",
                               "Margins",     "Line Spacing",
                               "Show Status", "Back to Library"};
      char valBuf[64];
      AppSettings &s = SettingsManager::Get().GetSettings();

      for (int i = 0; i < 6; i++) {
        uint32_t color = (i == settingsSelection) ? tc.selection : tc.text;
        renderer.RenderText(options[i], 60, 60 + i * 25, color,
                            TextStyle::NORMAL);

        valBuf[0] = '\0';
        if (i == 0)
          snprintf(valBuf, 64, ": \u25C0 %s \u25BA",
                   s.theme == Theme::NIGHT
                       ? "Night"
                       : (s.theme == Theme::SEPIA ? "Sepia" : "Light"));
        if (i == 1)
          snprintf(valBuf, 64, ": \u25C0 %.1fx \u25BA", s.fontScale);
        if (i == 2)
          snprintf(
              valBuf, 64, ": \u25C0 %s \u25BA",
              s.margin == MarginPreset::NARROW
                  ? "Narrow"
                  : (s.margin == MarginPreset::NORMAL ? "Normal" : "Wide"));
        if (i == 3)
          snprintf(
              valBuf, 64, ": \u25C0 %s \u25BA",
              s.spacing == SpacingPreset::TIGHT
                  ? "Tight"
                  : (s.spacing == SpacingPreset::NORMAL ? "Normal" : "Loose"));
        if (i == 4)
          snprintf(valBuf, 64, ": \u25C0 %s \u25BA",
                   s.showStatus ? "ON" : "OFF");

        if (valBuf[0] != '\0') {
          renderer.RenderText(valBuf, 220, 60 + i * 25, color,
                              TextStyle::NORMAL);
        }
      } // End for loop

      renderer.RenderTextCentered("Press SELECT to return to book", 240,
                                  tc.dimmed, TextStyle::SMALL);
      // End STATE_SETTINGS

    } // End if/else if chain

    // Progress is keyed by the book path and debounced. This keeps the PSP Go
    // responsive during page turns while still protecting the last position
    // if the process exits unexpectedly.
    PersistReaderPosition(library.GetBooks(), libSelection);
    SettingsManager::Get().Tick(SDL_GetTicks());

    // --- COMMON PER-FRAME OUTPUT ---
    // Make sure we always present, regardless of state
    SDL_RenderPresent(sdlRenderer);
    sceDisplayWaitVblankStart();
    SDL_Delay(1);

  } // End while(running)

  DebugLogger::Log("App exiting, shutting down systems...");
  asyncLoader.Stop();
  inlineImageCache.Clear();
  renderer.Shutdown();
  reader.Close();
  SettingsManager::Get().Save();
  DebugLogger::Close();
  if (joy)
    SDL_JoystickClose(joy);
  SDL_Quit();
  sceKernelExitGame();
  return 0;
}
