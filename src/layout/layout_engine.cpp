#include "layout_engine.h"

#include <algorithm>
#include <cctype>
#include <limits>

namespace layout {
namespace {

bool IsContinuation(unsigned char c) { return (c & 0xC0u) == 0x80u; }

bool Decode(const std::string &text, std::size_t index, uint32_t *codepoint,
            std::size_t *length) {
  if (!codepoint || !length || index >= text.size())
    return false;
  const unsigned char first = static_cast<unsigned char>(text[index]);
  std::size_t count = 1;
  uint32_t value = first;
  if (first >= 0xC2u && first <= 0xDFu) {
    count = 2;
    value = first & 0x1Fu;
  } else if (first >= 0xE0u && first <= 0xEFu) {
    count = 3;
    value = first & 0x0Fu;
  } else if (first >= 0xF0u && first <= 0xF4u) {
    count = 4;
    value = first & 0x07u;
  } else if (first > 0x7Fu) {
    return false;
  }
  if (index + count > text.size())
    return false;
  for (std::size_t i = 1; i < count; ++i) {
    const unsigned char part = static_cast<unsigned char>(text[index + i]);
    if (!IsContinuation(part))
      return false;
    value = (value << 6) | (part & 0x3Fu);
  }
  *codepoint = value;
  *length = count;
  return true;
}

bool IsWhitespace(uint32_t codepoint) {
  return codepoint == ' ' || codepoint == '\t' || codepoint == '\r' ||
         codepoint == '\n' || codepoint == '\f' || codepoint == 0xA0u;
}

bool BreakAnywhere(uint32_t codepoint) {
  return (codepoint >= 0x2E80u && codepoint <= 0x9FFFu) ||
         (codepoint >= 0x3040u && codepoint <= 0x30FFu) ||
         (codepoint >= 0xAC00u && codepoint <= 0xD7AFu) ||
         (codepoint >= 0x0E00u && codepoint <= 0x0E7Fu) ||
         codepoint == 0x200Bu;
}

bool IsCombiningMark(uint32_t codepoint) {
  return (codepoint >= 0x300u && codepoint <= 0x36Fu) ||
         (codepoint >= 0x1AB0u && codepoint <= 0x1AFFu) ||
         (codepoint >= 0x1DC0u && codepoint <= 0x1DFFu) ||
         (codepoint >= 0x20D0u && codepoint <= 0x20FFu) ||
         (codepoint >= 0xFE20u && codepoint <= 0xFE2Fu);
}

bool IsHyphenOrDash(uint32_t codepoint) {
  return codepoint == '-' ||       // ASCII 0x2D
         codepoint == 0x2010u ||   // Hyphen U+2010
         codepoint == 0x2013u ||   // En-dash U+2013
         codepoint == 0x2014u;     // Em-dash U+2014
}

bool HasWordChar(const std::string &token) {
  for (std::size_t i = 0; i < token.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(token[i]);
    if (c != '-' && c != ' ' && c != '\t')
      return true;
  }
  return false;
}

uint32_t IncrementVisibleOffset(uint32_t offset) {
  if (offset == std::numeric_limits<uint32_t>::max())
    return offset;
  return offset + 1;
}

int ClampPositive(long long value) {
  if (value <= 0)
    return 1;
  const long long maximum = std::numeric_limits<int>::max();
  if (value > maximum)
    return std::numeric_limits<int>::max();
  return static_cast<int>(value);
}

int AddClamped(int value, int delta) {
  const long long result = static_cast<long long>(value) + delta;
  if (result <= 0)
    return 0;
  if (result > std::numeric_limits<int>::max())
    return std::numeric_limits<int>::max();
  return static_cast<int>(result);
}

int MultiplyClamped(int value, int multiplier) {
  return ClampPositive(static_cast<long long>(value) * multiplier);
}

int ScaleDimension(int value, int numerator, int denominator) {
  if (denominator <= 0)
    return 1;
  return ClampPositive(static_cast<long long>(value) * numerator /
                       denominator);
}

int LineAdvance(int height, float spacing) {
  const double advance = static_cast<double>(std::max(1, height)) * spacing;
  if (!(advance >= 1.0))
    return 1;
  if (advance > std::numeric_limits<int>::max())
    return std::numeric_limits<int>::max();
  return std::max(1, static_cast<int>(advance));
}

bool DoesNotFit(int y, int height, int bottom) {
  return static_cast<long long>(y) + std::max(1, height) > bottom;
}

} // namespace

IncrementalLayout::IncrementalLayout()
    : document_(nullptr), blockIndex_(0), tokenIndex_(0), preparedBlock_(0),
      blockPrepared_(false), complete_(true), targetVisibleOffset_(0),
      currentY_(0), currentLineWidth_(0), currentLineHeight_(0),
      currentLineVisibleStart_(0), firstLineOfBlock_(true) {}

void IncrementalLayout::SetDocument(const document::Document *document) {
  document_ = document;
  Reset(config_);
}

void IncrementalLayout::Reset(const Config &config,
                              uint32_t targetVisibleOffset) {
  config_ = config;
  config_.viewportWidth = std::max(1, config_.viewportWidth);
  config_.viewportHeight = std::max(1, config_.viewportHeight);
  const int smallestViewport =
      std::min(config_.viewportWidth, config_.viewportHeight);
  const int maximumMargin =
      std::max(0, std::min(200, (smallestViewport - 1) / 2));
  config_.marginPx =
      std::max(0, std::min(maximumMargin, config_.marginPx));
  config_.paragraphIndentPx = std::max(0, config_.paragraphIndentPx);
  config_.fontScale = std::max(0.5f, std::min(4.0f, config_.fontScale));
  config_.lineSpacing = std::max(0.8f, std::min(3.0f, config_.lineSpacing));
  config_.paragraphSpacing = std::max(0.0f, std::min(3.0f, config_.paragraphSpacing));
  pages_.clear();
  tokens_.clear();
  blockIndex_ = 0;
  tokenIndex_ = 0;
  preparedBlock_ = 0;
  blockPrepared_ = false;
  firstLineOfBlock_ = true;
  complete_ = document_ == nullptr || document_->blocks.empty();
  targetVisibleOffset_ = targetVisibleOffset;
  currentY_ = config_.marginPx;
  currentLineWidth_ = 0;
  currentLineHeight_ = 0;
  currentLineVisibleStart_ = 0;
  currentLineText_.clear();
  currentLineImages_.clear();
}

int IncrementalLayout::ContentWidth() const {
  return std::max(1, config_.viewportWidth - 2 * config_.marginPx);
}

int IncrementalLayout::ContentHeight() const {
  return std::max(1, config_.viewportHeight - 2 * config_.marginPx);
}

void IncrementalLayout::SplitRun(const document::TextRun &run) {
  std::string token;
  uint32_t tokenOffset = run.visibleOffset;
  uint32_t codepointOffset = run.visibleOffset;
  bool tokenWhitespace = false;
  auto flush = [&]() {
    if (!token.empty()) {
      Token item;
      item.text = token;
      item.style = run.style;
      item.visibleOffset = tokenOffset;
      item.whitespace = tokenWhitespace;
      tokens_.push_back(item);
      token.clear();
    }
  };

  for (std::size_t i = 0; i < run.text.size();) {
    uint32_t codepoint = 0;
    std::size_t length = 0;
    if (!Decode(run.text, i, &codepoint, &length)) {
      codepoint = 0xFFFDu;
      length = 1;
    }
    const bool whitespace = IsWhitespace(codepoint);
    const bool breakPoint = BreakAnywhere(codepoint);
    if (whitespace) {
      flush();
      Token space;
      space.text = " ";
      space.style = run.style;
      space.visibleOffset = codepointOffset;
      space.whitespace = true;
      tokens_.push_back(space);
      tokenOffset = IncrementVisibleOffset(codepointOffset);
      tokenWhitespace = false;
    } else if (breakPoint || (!token.empty() && IsCombiningMark(codepoint))) {
      if (breakPoint)
        flush();
      if (token.empty())
        tokenOffset = codepointOffset;
      token.append(run.text, i, length);
      tokenWhitespace = false;
      if (breakPoint)
        flush();
    } else if (config_.breakOnHyphens && IsHyphenOrDash(codepoint) &&
               HasWordChar(token)) {
      token.append(run.text, i, length);
      while (i + length < run.text.size()) {
        uint32_t nextCp = 0;
        std::size_t nextLen = 0;
        if (Decode(run.text, i + length, &nextCp, &nextLen) &&
            IsHyphenOrDash(nextCp)) {
          token.append(run.text, i + length, nextLen);
          codepointOffset = IncrementVisibleOffset(codepointOffset);
          i += nextLen;
        } else {
          break;
        }
      }
      flush();
      tokenOffset = IncrementVisibleOffset(codepointOffset);
      tokenWhitespace = false;
    } else {
      if (token.empty()) {
        tokenOffset = codepointOffset;
        tokenWhitespace = false;
      }
      token.append(run.text, i, length);
    }
    codepointOffset = IncrementVisibleOffset(codepointOffset);
    i += length;
  }
  flush();
}

void IncrementalLayout::PrepareBlock() {
  tokens_.clear();
  tokenIndex_ = 0;
  firstLineOfBlock_ = true;
  if (!document_ || blockIndex_ >= document_->blocks.size()) {
    complete_ = true;
    return;
  }
  preparedBlock_ = blockIndex_;
  blockPrepared_ = true;
  const document::DocumentBlock &block = document_->blocks[blockIndex_];

  if (config_.preventHeadingOrphan &&
      block.kind == document::BlockKind::HEADING &&
      !pages_.empty() && !pages_.back().lines.empty()) {
    int headingScale = 120;
    if (!block.runs.empty() && block.runs[0].style.fontScalePercent > 0)
      headingScale = block.runs[0].style.fontScalePercent;
    const int estHeadingHeight = (18 * headingScale) / 100;
    const int estBodyHeight = 18;
    const int requiredHeight = estHeadingHeight +
                               LineAdvance(estHeadingHeight, config_.lineSpacing) +
                               block.marginAfterPx + estBodyHeight;
    const int pageBottom = config_.viewportHeight - config_.marginPx;
    if (currentY_ + requiredHeight > pageBottom) {
      FinishPage();
    }
  }

  if (block.hidden || block.kind == document::BlockKind::BREAK ||
      block.kind == document::BlockKind::IMAGE ||
      block.kind == document::BlockKind::HORIZONTAL_RULE) {
    return;
  }
  for (std::size_t i = 0; i < block.runs.size(); ++i)
    SplitRun(block.runs[i]);
}

void IncrementalLayout::FinishPage() {
  // FinishLine has already committed the current line. Start a new page only
  // when the previous page contains content; this avoids both page merging
  // after a boundary and phantom empty pages at the end of a document.
  if (!currentLineText_.empty() || !currentLineImages_.empty())
    return;
  if (!pages_.empty() && !pages_.back().lines.empty())
    pages_.push_back(Page());
  currentLineWidth_ = 0;
  currentLineHeight_ = 0;
  currentLineVisibleStart_ = 0;
  currentY_ = config_.marginPx;
}

void IncrementalLayout::FinishLine(const TextMeasurer &measurer) {
  if (currentLineText_.empty() && currentLineImages_.empty())
    return;
  firstLineOfBlock_ = false;
  if (pages_.empty())
    pages_.push_back(Page());

  const int contentWidth = ContentWidth();
  int shift = 0;
  if (config_.alignment == document::TextAlignment::CENTER)
    shift = std::max(0, (contentWidth - currentLineWidth_) / 2);
  else if (config_.alignment == document::TextAlignment::RIGHT)
    shift = std::max(0, contentWidth - currentLineWidth_);

  const int horizontalOffset = AddClamped(config_.marginPx, shift);
  for (std::size_t i = 0; i < currentLineText_.size(); ++i)
    currentLineText_[i].x = AddClamped(currentLineText_[i].x,
                                       horizontalOffset);
  for (std::size_t i = 0; i < currentLineImages_.size(); ++i)
    currentLineImages_[i].x = AddClamped(currentLineImages_[i].x,
                                         horizontalOffset);

  Line line;
  line.y = currentY_;
  line.height = std::max(1, currentLineHeight_);
  line.width = currentLineWidth_;
  line.visibleStart = currentLineVisibleStart_;
  line.text.swap(currentLineText_);
  line.images.swap(currentLineImages_);
  if (pages_.back().lines.empty())
    pages_.back().visibleStart = line.visibleStart;
  pages_.back().lines.push_back(line);

  currentY_ = AddClamped(currentY_,
                         LineAdvance(currentLineHeight_, config_.lineSpacing));
  currentLineWidth_ = 0;
  currentLineHeight_ = 0;
  currentLineVisibleStart_ = 0;

  if (DoesNotFit(currentY_, measurer.LineHeight(document::TextStyle()),
                 config_.viewportHeight - config_.marginPx)) {
    FinishPage();
  }
}

void IncrementalLayout::FinishBlock(const TextMeasurer &measurer) {
  if (!currentLineText_.empty() || !currentLineImages_.empty())
    FinishLine(measurer);
  if (document_ && blockIndex_ < document_->blocks.size()) {
    const document::DocumentBlock &block = document_->blocks[blockIndex_];
    if (!pages_.empty())
      currentY_ = std::max(config_.marginPx,
                           AddClamped(currentY_, block.marginAfterPx));
  }
  ++blockIndex_;
  blockPrepared_ = false;
  firstLineOfBlock_ = true;
  tokens_.clear();
  tokenIndex_ = 0;
}

void IncrementalLayout::AddImage(const document::DocumentBlock &block,
                                 const TextMeasurer &measurer) {
  if (!currentLineText_.empty() || !currentLineImages_.empty())
    FinishLine(measurer);
  int width = block.image.widthPx > 0 ? block.image.widthPx : ContentWidth();
  const int defaultLineHeight =
      std::max(1, measurer.LineHeight(document::TextStyle()));
  int height = block.image.heightPx > 0
                   ? block.image.heightPx
                   : MultiplyClamped(defaultLineHeight, 4);
  if (width > ContentWidth()) {
    height = ScaleDimension(height, ContentWidth(), width);
    width = ContentWidth();
  }
  if (height > ContentHeight()) {
    width = ScaleDimension(width, ContentHeight(), height);
    height = ContentHeight();
  }
  if (pages_.empty())
    currentY_ = config_.marginPx;
  else if (DoesNotFit(currentY_, height,
                     config_.viewportHeight - config_.marginPx) &&
           !pages_.back().lines.empty())
    FinishPage();
  PositionedImage image;
  image.image = block.image;
  image.x = config_.marginPx;
  image.y = currentY_;
  image.width = width;
  image.height = height;
  image.visibleOffset = block.visibleStart;
  currentLineImages_.push_back(image);
  currentLineWidth_ = width;
  currentLineHeight_ = height;
  currentLineVisibleStart_ = block.visibleStart;
  FinishLine(measurer);
}

bool IncrementalLayout::AddToken(const Token &token,
                                 const TextMeasurer &measurer) {
  const int contentWidth = ContentWidth();
  if (token.text.empty())
    return true;
  int width = measurer.FastMeasureAscii(token.text.data(), token.text.size(),
                                        token.style);
  if (width < 0)
    width = std::max(1, measurer.Measure(token.text, token.style));
  else
    width = std::max(1, width);
  const int height = std::max(1, measurer.LineHeight(token.style));
  const bool lineEmpty = currentLineText_.empty() && currentLineImages_.empty();
  if (token.whitespace && lineEmpty)
    return true;

  if (lineEmpty) {
    if (pages_.empty())
      currentY_ = config_.marginPx;
    else if (!pages_.back().lines.empty() &&
             DoesNotFit(currentY_, height,
                        config_.viewportHeight - config_.marginPx))
      FinishPage();

    if (firstLineOfBlock_ && document_ &&
        blockIndex_ < document_->blocks.size()) {
      const document::DocumentBlock &block = document_->blocks[blockIndex_];
      if (block.kind == document::BlockKind::PARAGRAPH &&
          config_.paragraphIndentPx > 0 &&
          (config_.alignment == document::TextAlignment::LEFT ||
           config_.alignment == document::TextAlignment::JUSTIFY)) {
        const int maxIndent = ContentWidth() / 2;
        currentLineWidth_ = std::min(config_.paragraphIndentPx, maxIndent);
      }
    }
  }

  if (lineEmpty && width > contentWidth) {
    // Emergency progress guarantee for a long unbreakable token. Split at
    // one UTF-8 codepoint and advance the remainder's visible offset. If a
    // single codepoint is wider than the viewport, emit that codepoint as an
    // oversized item rather than retrying it forever.
    std::size_t firstLength = 0;
    uint32_t ignored = 0;
    Decode(token.text, 0, &ignored, &firstLength);
    if (firstLength == 0)
      firstLength = 1;
    if (firstLength < token.text.size()) {
      Token first = token;
      first.text = token.text.substr(0, firstLength);
      Token remainder = token;
      remainder.text = token.text.substr(firstLength);
      remainder.visibleOffset = IncrementVisibleOffset(token.visibleOffset);
      tokens_.insert(
          tokens_.begin() + static_cast<std::ptrdiff_t>(tokenIndex_ + 1),
          remainder);
      return AddToken(first, measurer);
    }
  }
  if (!lineEmpty &&
      static_cast<long long>(currentLineWidth_) + width > contentWidth)
    return false;

  PositionedText positioned;
  positioned.text = token.text;
  positioned.style = token.style;
  positioned.x = currentLineWidth_;
  positioned.y = currentY_;
  positioned.width = width;
  positioned.height = height;
  positioned.visibleOffset = token.visibleOffset;
  currentLineText_.push_back(positioned);
  currentLineWidth_ = AddClamped(currentLineWidth_, width);
  currentLineHeight_ = std::max(currentLineHeight_, height);
  if (currentLineText_.size() == 1 && currentLineImages_.empty())
    currentLineVisibleStart_ = token.visibleOffset;
  return true;
}

bool IncrementalLayout::Step(const TextMeasurer &measurer,
                             std::size_t workBudget) {
  if (complete_)
    return true;
  if (!document_ || workBudget == 0)
    return false;

  std::size_t work = 0;
  while (work < workBudget && blockIndex_ < document_->blocks.size()) {
    if (!blockPrepared_)
      PrepareBlock();
    if (!document_ || blockIndex_ >= document_->blocks.size())
      break;
    const document::DocumentBlock &block = document_->blocks[blockIndex_];
    if (block.hidden) {
      FinishBlock(measurer);
      ++work;
      continue;
    }
    if (block.kind == document::BlockKind::IMAGE) {
      AddImage(block, measurer);
      FinishBlock(measurer);
      ++work;
      continue;
    }
    if (block.kind == document::BlockKind::BREAK ||
        block.kind == document::BlockKind::HORIZONTAL_RULE) {
      FinishLine(measurer);
      FinishBlock(measurer);
      ++work;
      continue;
    }
    if (tokenIndex_ >= tokens_.size()) {
      FinishBlock(measurer);
      ++work;
      continue;
    }
    const Token token = tokens_[tokenIndex_];
    if (!AddToken(token, measurer)) {
      FinishLine(measurer);
      ++work;
      continue;
    }
    ++tokenIndex_;
    ++work;
  }

  if (blockIndex_ >= document_->blocks.size()) {
    if (!currentLineText_.empty() || !currentLineImages_.empty())
      FinishLine(measurer);
    if (!pages_.empty() && pages_.back().lines.empty())
      pages_.pop_back();
    complete_ = true;
  }
  return complete_;
}

std::size_t IncrementalLayout::PageForVisibleOffset(
    uint32_t offset, bool preferFirstAtOffset) const {
  if (pages_.empty())
    return 0;
  std::size_t result = 0;
  for (std::size_t i = 0; i < pages_.size(); ++i) {
    if (pages_[i].visibleStart > offset)
      break;
    result = i;
    if (preferFirstAtOffset && pages_[i].visibleStart == offset)
      return i;
  }
  return result;
}

uint32_t IncrementalLayout::CurrentVisibleOffset() const {
  if (!document_)
    return 0;
  return std::min(targetVisibleOffset_, document_->visibleTextLength);
}

} // namespace layout
