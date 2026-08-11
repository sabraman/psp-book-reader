#pragma once

#include "css_parser.h"
#include "document_model.h"

#include <cstddef>
#include <string>

namespace document {

struct ParseOptions {
  std::size_t maxInputBytes = 2 * 1024 * 1024;
  std::size_t maxBlocks = 100000;
  std::size_t maxTextBytes = 2 * 1024 * 1024;
  std::size_t maxStackDepth = 128;
  std::string contentBase;
  const css::Parser *stylesheet = nullptr;
  bool embeddedStyle = true;
};

class XhtmlParser {
public:
  bool Parse(const std::string &xhtml, Document *out,
             const ParseOptions &options = ParseOptions());

  const std::string &LastError() const { return lastError_; }

private:
  std::string lastError_;
};

} // namespace document
