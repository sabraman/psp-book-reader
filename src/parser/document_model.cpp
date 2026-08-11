#include "document_model.h"

#include <cstddef>

namespace document {
namespace {

bool IsContinuationByte(unsigned char c) { return (c & 0xC0u) == 0x80u; }

std::size_t NextCodepoint(const std::string &text, std::size_t index) {
  if (index >= text.size())
    return index;
  const unsigned char first = static_cast<unsigned char>(text[index]);
  std::size_t length = 1;
  if (first >= 0xC2u && first <= 0xDFu)
    length = 2;
  else if (first >= 0xE0u && first <= 0xEFu)
    length = 3;
  else if (first >= 0xF0u && first <= 0xF4u)
    length = 4;

  if (index + length > text.size())
    return index + 1;
  for (std::size_t i = 1; i < length; ++i) {
    if (!IsContinuationByte(static_cast<unsigned char>(text[index + i])))
      return index + 1;
  }
  return index + length;
}

uint32_t CountCodepoints(const std::string &text) {
  uint32_t count = 0;
  for (std::size_t i = 0; i < text.size();) {
    i = NextCodepoint(text, i);
    ++count;
  }
  return count;
}

} // namespace

void AppendTextRun(Document *book, DocumentBlock *block,
                   const std::string &text, const TextStyle &style,
                   bool joinsPrevious, bool joinsNext) {
  if (!book || !block || text.empty())
    return;

  if (block->runs.empty())
    block->visibleStart = book->visibleTextLength;

  TextRun run;
  run.text = text;
  run.style = style;
  run.visibleOffset = book->visibleTextLength;
  run.joinsPrevious = joinsPrevious;
  run.joinsNext = joinsNext;
  block->runs.push_back(run);

  const uint32_t length = CountCodepoints(text);
  book->visibleTextLength += length;
  block->visibleLength += length;
}

} // namespace document
