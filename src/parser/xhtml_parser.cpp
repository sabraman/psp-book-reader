#include "xhtml_parser.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <map>
#include <sstream>

namespace document {
namespace {

struct Context {
  std::string tag;
  css::Element element;
  TextStyle textStyle;
  css::ComputedStyle computed;
  bool hidden = false;
  bool preformatted = false;
  std::string anchor;
  int listIndex = 0;
};

std::string Lower(std::string value) {
  for (std::size_t i = 0; i < value.size(); ++i)
    value[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(value[i])));
  return value;
}

bool IsNameChar(char c) {
  return std::isalnum(static_cast<unsigned char>(c)) || c == ':' || c == '_' ||
         c == '-' || c == '.';
}

std::map<std::string, std::string> ParseAttributes(const std::string &text,
                                                    std::size_t begin,
                                                    std::size_t end) {
  std::map<std::string, std::string> attributes;
  std::size_t i = begin;
  while (i < end) {
    if (attributes.size() >= 64)
      break;
    while (i < end && std::isspace(static_cast<unsigned char>(text[i])))
      ++i;
    if (i >= end || text[i] == '/' || text[i] == '>')
      break;
    const std::size_t nameBegin = i;
    while (i < end && IsNameChar(text[i]))
      ++i;
    if (nameBegin == i) {
      ++i;
      continue;
    }
    const std::string name = Lower(text.substr(nameBegin, i - nameBegin));
    while (i < end && std::isspace(static_cast<unsigned char>(text[i])))
      ++i;
    std::string value;
    if (i < end && text[i] == '=') {
      ++i;
      while (i < end && std::isspace(static_cast<unsigned char>(text[i])))
        ++i;
      if (i < end && (text[i] == '\'' || text[i] == '"')) {
        const char quote = text[i++];
        const std::size_t valueBegin = i;
        while (i < end && text[i] != quote)
          ++i;
        value = text.substr(valueBegin, i - valueBegin);
        if (i < end)
          ++i;
      } else {
        const std::size_t valueBegin = i;
        while (i < end && !std::isspace(static_cast<unsigned char>(text[i])) &&
               text[i] != '>')
          ++i;
        value = text.substr(valueBegin, i - valueBegin);
      }
      if (value.size() > 4096)
        value.resize(4096);
    }
    attributes[name] = value;
  }
  return attributes;
}

void AppendUtf8(std::string *out, uint32_t codepoint) {
  if (!out)
    return;
  if (codepoint <= 0x7Fu) {
    out->push_back(static_cast<char>(codepoint));
  } else if (codepoint <= 0x7FFu) {
    out->push_back(static_cast<char>(0xC0u | (codepoint >> 6)));
    out->push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
  } else if (codepoint <= 0xFFFFu &&
             !(codepoint >= 0xD800u && codepoint <= 0xDFFFu)) {
    out->push_back(static_cast<char>(0xE0u | (codepoint >> 12)));
    out->push_back(static_cast<char>(0x80u | ((codepoint >> 6) & 0x3Fu)));
    out->push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
  } else if (codepoint <= 0x10FFFFu) {
    out->push_back(static_cast<char>(0xF0u | (codepoint >> 18)));
    out->push_back(static_cast<char>(0x80u | ((codepoint >> 12) & 0x3Fu)));
    out->push_back(static_cast<char>(0x80u | ((codepoint >> 6) & 0x3Fu)));
    out->push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
  } else {
    AppendUtf8(out, 0xFFFDu);
  }
}

bool DecodeUtf8(const std::string &text, std::size_t index, uint32_t *value,
                std::size_t *length) {
  if (!value || !length || index >= text.size())
    return false;
  const unsigned char first = static_cast<unsigned char>(text[index]);
  uint32_t codepoint = 0;
  std::size_t count = 1;
  if (first <= 0x7Fu) {
    codepoint = first;
  } else if (first >= 0xC2u && first <= 0xDFu) {
    count = 2;
    codepoint = first & 0x1Fu;
  } else if (first >= 0xE0u && first <= 0xEFu) {
    count = 3;
    codepoint = first & 0x0Fu;
  } else if (first >= 0xF0u && first <= 0xF4u) {
    count = 4;
    codepoint = first & 0x07u;
  } else {
    return false;
  }
  if (index + count > text.size())
    return false;
  for (std::size_t i = 1; i < count; ++i) {
    const unsigned char part = static_cast<unsigned char>(text[index + i]);
    if ((part & 0xC0u) != 0x80u)
      return false;
    codepoint = (codepoint << 6) | (part & 0x3Fu);
  }
  if ((count == 2 && codepoint < 0x80u) ||
      (count == 3 && codepoint < 0x800u) ||
      (count == 4 && codepoint < 0x10000u) ||
      (codepoint >= 0xD800u && codepoint <= 0xDFFFu) ||
      codepoint > 0x10FFFFu)
    return false;
  *value = codepoint;
  *length = count;
  return true;
}

std::string DecodeEntitiesAndUtf8(const std::string &raw) {
  std::string result;
  result.reserve(raw.size());
  for (std::size_t i = 0; i < raw.size();) {
    if (raw[i] == '&') {
      const std::size_t semicolon = raw.find(';', i + 1);
      if (semicolon != std::string::npos && semicolon - i <= 16) {
        const std::string entity = raw.substr(i + 1, semicolon - i - 1);
        if (entity == "amp") {
          result.push_back('&');
          i = semicolon + 1;
          continue;
        }
        if (entity == "lt") {
          result.push_back('<');
          i = semicolon + 1;
          continue;
        }
        if (entity == "gt") {
          result.push_back('>');
          i = semicolon + 1;
          continue;
        }
        if (entity == "quot") {
          result.push_back('"');
          i = semicolon + 1;
          continue;
        }
        if (entity == "apos") {
          result.push_back('\'');
          i = semicolon + 1;
          continue;
        }
        if (entity == "nbsp") {
          AppendUtf8(&result, 0xA0u);
          i = semicolon + 1;
          continue;
        }
        if (entity.size() > 1 && entity[0] == '#') {
          char *end = nullptr;
          const int base = (entity.size() > 2 &&
                            (entity[1] == 'x' || entity[1] == 'X'))
                               ? 16
                               : 10;
          const char *number = entity.c_str() + (base == 16 ? 2 : 1);
          const unsigned long codepoint = std::strtoul(number, &end, base);
          if (end && *end == '\0' && codepoint <= 0x10FFFFu) {
            AppendUtf8(&result, static_cast<uint32_t>(codepoint));
            i = semicolon + 1;
            continue;
          }
        }
      }
    }

    uint32_t codepoint = 0;
    std::size_t length = 0;
    if (!DecodeUtf8(raw, i, &codepoint, &length)) {
      AppendUtf8(&result, 0xFFFDu);
      ++i;
    } else {
      result.append(raw, i, length);
      i += length;
    }
  }
  return result;
}

bool IsAsciiWhitespace(char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f';
}

std::string CollapseWhitespace(const std::string &value, bool preformatted) {
  if (preformatted)
    return value;
  std::string result;
  result.reserve(value.size());
  bool pendingSpace = false;
  for (std::size_t i = 0; i < value.size(); ++i) {
    if (IsAsciiWhitespace(value[i])) {
      pendingSpace = true;
      continue;
    }
    if (pendingSpace && !result.empty())
      result.push_back(' ');
    pendingSpace = false;
    result.push_back(value[i]);
  }
  return result;
}

bool IsBlockTag(const std::string &tag) {
  return tag == "p" || tag == "div" || tag == "section" || tag == "article" ||
         tag == "header" || tag == "footer" || tag == "blockquote" ||
         tag == "li" || tag == "pre" || tag == "body" || tag == "main" ||
         tag == "aside";
}

int HeadingLevel(const std::string &tag) {
  if (tag.size() == 2 && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6')
    return tag[1] - '0';
  return 0;
}

BlockKind BlockKindForTag(const std::string &tag) {
  const int heading = HeadingLevel(tag);
  if (heading > 0)
    return BlockKind::HEADING;
  if (tag == "blockquote")
    return BlockKind::BLOCKQUOTE;
  if (tag == "li")
    return BlockKind::LIST_ITEM;
  if (tag == "pre")
    return BlockKind::PRE;
  return BlockKind::PARAGRAPH;
}

TextStyle TextStyleFromComputed(const css::ComputedStyle &style,
                                const std::string &language) {
  TextStyle result = style.text;
  result.direction = style.direction;
  if (!language.empty())
    result.language = language;
  return result;
}

std::string ResolveHref(const std::string &base, const std::string &href) {
  const std::size_t fragment = href.find('#');
  const std::string file = href.substr(0, fragment);
  if (file.empty())
    return href;
  if (!base.empty() && file[0] != '/') {
    if (base[base.size() - 1] == '/')
      return base + file + (fragment == std::string::npos ? "" : href.substr(fragment));
    return base + "/" + file + (fragment == std::string::npos ? "" : href.substr(fragment));
  }
  return href;
}

int ParseImageDimension(const std::map<std::string, std::string> &attributes,
                        const char *name) {
  if (!name)
    return 0;
  const std::map<std::string, std::string>::const_iterator value =
      attributes.find(name);
  if (value == attributes.end())
    return 0;
  char *end = nullptr;
  const long parsed = std::strtol(value->second.c_str(), &end, 10);
  if (!end || end == value->second.c_str() || parsed <= 0)
    return 0;
  return static_cast<int>(std::max(1L, std::min(4096L, parsed)));
}

} // namespace

bool XhtmlParser::Parse(const std::string &xhtml, Document *out,
                        const ParseOptions &options) {
  lastError_.clear();
  if (!out) {
    lastError_ = "output document is null";
    return false;
  }
  if (xhtml.size() > options.maxInputBytes) {
    lastError_ = "XHTML exceeds input limit";
    return false;
  }
  out->Clear();

  std::vector<Context> stack;
  stack.reserve(16);
  int currentBlock = -1;
  std::size_t textBytes = 0;
  css::Parser embeddedStylesheet;
  if (options.embeddedStyle) {
    const std::string lowered = Lower(xhtml);
    std::size_t styleSearch = 0;
    while (styleSearch < lowered.size()) {
      const std::size_t styleOpen = lowered.find("<style", styleSearch);
      if (styleOpen == std::string::npos)
        break;
      const std::size_t styleTagEnd = lowered.find('>', styleOpen + 6);
      if (styleTagEnd == std::string::npos)
        break;
      const std::size_t styleClose = lowered.find("</style", styleTagEnd + 1);
      if (styleClose == std::string::npos)
        break;
      const std::size_t available = styleClose - styleTagEnd - 1;
      if (available > 128 * 1024) {
        lastError_ = "embedded stylesheet exceeds limit";
        return false;
      }
      embeddedStylesheet.Parse(
          xhtml.substr(styleTagEnd + 1, available), 2048, 32);
      styleSearch = styleClose + 7;
    }
  }
  css::Parser combinedStylesheet;
  const css::Parser *effectiveStylesheet = &embeddedStylesheet;
  if (options.stylesheet) {
    effectiveStylesheet = options.stylesheet;
    if (options.embeddedStyle && !embeddedStylesheet.Rules().empty()) {
      combinedStylesheet = *options.stylesheet;
      combinedStylesheet.Append(embeddedStylesheet);
      effectiveStylesheet = &combinedStylesheet;
    }
  }

  auto ensureBlock = [&](BlockKind kind, const css::ComputedStyle &style,
                         const std::string &anchor, int headingLevel,
                         int listLevel) -> int {
    if (currentBlock >= 0 &&
        static_cast<std::size_t>(currentBlock) < out->blocks.size() &&
        out->blocks[static_cast<std::size_t>(currentBlock)].kind == kind &&
        kind != BlockKind::BREAK && kind != BlockKind::IMAGE)
      return currentBlock;
    if (out->blocks.size() >= options.maxBlocks)
      return -1;
    DocumentBlock block;
    block.kind = kind;
    block.headingLevel = headingLevel;
    block.listLevel = listLevel;
    block.anchor = anchor;
    block.alignment = style.alignment;
    block.marginBeforePx = style.marginBeforePx + style.paddingBeforePx;
    block.marginAfterPx = style.marginAfterPx + style.paddingAfterPx;
    block.textIndentPx = style.textIndentPx;
    block.direction = style.direction;
    out->blocks.push_back(block);
    currentBlock = static_cast<int>(out->blocks.size() - 1);
    return currentBlock;
  };

  auto appendText = [&](const std::string &raw) {
    if (stack.empty() || stack.back().hidden || raw.empty())
      return;
    const std::string decoded = DecodeEntitiesAndUtf8(raw);
    const std::string text = CollapseWhitespace(decoded, stack.back().preformatted);
    if (text.empty())
      return;
    if (textBytes + text.size() > options.maxTextBytes)
      return;
    css::ComputedStyle style = stack.back().computed;
    const std::string anchor = stack.back().anchor;
    int index = currentBlock;
    if (index < 0 || static_cast<std::size_t>(index) >= out->blocks.size() ||
        out->blocks[static_cast<std::size_t>(index)].kind == BlockKind::BREAK ||
        out->blocks[static_cast<std::size_t>(index)].kind == BlockKind::IMAGE ||
        out->blocks[static_cast<std::size_t>(index)].kind ==
            BlockKind::HORIZONTAL_RULE) {
      index = ensureBlock(BlockKind::PARAGRAPH, style, anchor, 0, 0);
    }
    if (index < 0)
      return;
    const std::string language = stack.back().textStyle.language;
    AppendTextRun(out, &out->blocks[static_cast<std::size_t>(index)], text,
                  TextStyleFromComputed(style, language));
    textBytes += text.size();
  };

  std::size_t position = 0;
  while (position < xhtml.size()) {
    const std::size_t open = xhtml.find('<', position);
    if (open == std::string::npos) {
      appendText(xhtml.substr(position));
      break;
    }
    if (open > position)
      appendText(xhtml.substr(position, open - position));

    if (xhtml.compare(open, 4, "<!--") == 0) {
      const std::size_t endComment = xhtml.find("-->", open + 4);
      position = endComment == std::string::npos ? xhtml.size() : endComment + 3;
      continue;
    }
    const std::size_t close = xhtml.find('>', open + 1);
    if (close == std::string::npos)
      break;
    std::size_t nameStart = open + 1;
    while (nameStart < close && std::isspace(static_cast<unsigned char>(xhtml[nameStart])))
      ++nameStart;
    bool closing = false;
    if (nameStart < close && xhtml[nameStart] == '/') {
      closing = true;
      ++nameStart;
    }
    const std::size_t nameEnd = [&]() {
      std::size_t end = nameStart;
      while (end < close && IsNameChar(xhtml[end]))
        ++end;
      return end;
    }();
    const std::string tag = Lower(xhtml.substr(nameStart, nameEnd - nameStart));
    if (tag.empty()) {
      position = close + 1;
      continue;
    }

    if (closing) {
      if (tag == "html")
        break;
      if (tag == "p" || IsBlockTag(tag) || HeadingLevel(tag) > 0)
        currentBlock = -1;
      for (std::size_t i = stack.size(); i > 0; --i) {
        if (stack[i - 1].tag == tag) {
          stack.resize(i - 1);
          break;
        }
      }
      position = close + 1;
      continue;
    }

    const std::map<std::string, std::string> attributes =
        ParseAttributes(xhtml, nameEnd, close);
    css::Element element;
    element.tag = tag;
    std::map<std::string, std::string>::const_iterator id = attributes.find("id");
    if (id != attributes.end())
      element.id = id->second;
    std::map<std::string, std::string>::const_iterator classes = attributes.find("class");
    if (classes != attributes.end()) {
      std::istringstream classStream(classes->second);
      std::string name;
      while (classStream >> name)
        element.classes.push_back(name);
    }
    std::vector<css::Element> ancestors;
    ancestors.reserve(stack.size());
    for (std::size_t i = 0; i < stack.size(); ++i) {
      ancestors.push_back(stack[i].element);
    }
    const css::ComputedStyle *parent = stack.empty() ? nullptr : &stack.back().computed;
    css::ComputedStyle computed;
    if (options.embeddedStyle) {
      std::map<std::string, std::string>::const_iterator inlineValue = attributes.find("style");
      computed = effectiveStylesheet->Resolve(
          element, ancestors, parent,
          inlineValue == attributes.end() ? std::string() : inlineValue->second);
    } else if (parent) {
      computed.text = parent->text;
      computed.direction = parent->direction;
    }

    const int headingLevel = HeadingLevel(tag);
    if (headingLevel > 0) {
      if (computed.text.fontScalePercent == 100)
        computed.text.fontScalePercent =
            headingLevel == 1 ? 180 : (headingLevel == 2 ? 145 : 120);
      if (computed.text.weight == 400)
        computed.text.weight = 700;
    } else if ((tag == "strong" || tag == "b") &&
               computed.text.weight == 400) {
      computed.text.weight = 700;
    } else if ((tag == "em" || tag == "i") && !computed.text.italic) {
      computed.text.italic = true;
    }

    Context context;
    context.tag = tag;
    context.element = element;
    context.computed = computed;
    context.hidden = (!stack.empty() && stack.back().hidden) || computed.displayNone ||
                     tag == "script" || tag == "style" || tag == "head" ||
                     attributes.find("hidden") != attributes.end();
    context.preformatted = (!stack.empty() && stack.back().preformatted) || tag == "pre";
    context.textStyle = TextStyleFromComputed(computed, attributes.find("xml:lang") != attributes.end()
                                                         ? attributes.find("xml:lang")->second
                                                         : (attributes.find("lang") != attributes.end()
                                                                ? attributes.find("lang")->second
                                                                : std::string()));
    std::map<std::string, std::string>::const_iterator anchor = attributes.find("id");
    if (anchor == attributes.end())
      anchor = attributes.find("name");
    if (anchor != attributes.end())
      context.anchor = anchor->second;

    if (tag == "ol") {
      std::map<std::string, std::string>::const_iterator startAttr =
          attributes.find("start");
      if (startAttr != attributes.end()) {
        char *end = nullptr;
        const long val = std::strtol(startAttr->second.c_str(), &end, 10);
        if (end && end != startAttr->second.c_str() && val > 0)
          context.listIndex = static_cast<int>(val) - 1;
      }
    }

    if (stack.size() >= options.maxStackDepth) {
      lastError_ = "XHTML nesting exceeds stack limit";
      return false;
    }
    stack.push_back(context);

    if (context.hidden) {
      position = close + 1;
      continue;
    }
    const bool selfClosing = close > open && xhtml[close - 1] == '/';
    if (tag == "br") {
      if (out->blocks.size() < options.maxBlocks) {
        DocumentBlock block;
        block.kind = BlockKind::BREAK;
        block.anchor = context.anchor;
        out->blocks.push_back(block);
      }
      currentBlock = -1;
    } else if (tag == "img") {
      if (out->blocks.size() < options.maxBlocks) {
        DocumentBlock block;
        block.kind = BlockKind::IMAGE;
        block.anchor = context.anchor;
        block.hasImage = true;
        std::map<std::string, std::string>::const_iterator src = attributes.find("src");
        if (src != attributes.end())
          block.image.href = ResolveHref(options.contentBase, src->second);
        std::map<std::string, std::string>::const_iterator alt = attributes.find("alt");
        if (alt != attributes.end())
          block.image.alt = DecodeEntitiesAndUtf8(alt->second);
        block.image.widthPx = ParseImageDimension(attributes, "width");
        block.image.heightPx = ParseImageDimension(attributes, "height");
        out->blocks.push_back(block);
      }
      currentBlock = -1;
    } else if (tag == "hr") {
      if (out->blocks.size() < options.maxBlocks) {
        DocumentBlock block;
        block.kind = BlockKind::HORIZONTAL_RULE;
        block.anchor = context.anchor;
        out->blocks.push_back(block);
      }
      currentBlock = -1;
    } else if (IsBlockTag(tag) || HeadingLevel(tag) > 0) {
      const int headingLevel = HeadingLevel(tag);
      const BlockKind kind = BlockKindForTag(tag);
      int listLevel = 0;
      for (std::size_t i = 0; i < stack.size(); ++i)
        if (stack[i].tag == "ul" || stack[i].tag == "ol")
          ++listLevel;
      currentBlock = ensureBlock(kind, computed, context.anchor, headingLevel, listLevel);
      if (tag == "li" && currentBlock >= 0) {
        std::string marker = "• ";
        for (std::size_t i = stack.size(); i > 0; --i) {
          if (stack[i - 1].tag == "ol") {
            ++stack[i - 1].listIndex;
            marker = std::to_string(stack[i - 1].listIndex) + ". ";
            break;
          }
          if (stack[i - 1].tag == "ul") {
            marker = "• ";
            break;
          }
        }
        AppendTextRun(out, &out->blocks[static_cast<std::size_t>(currentBlock)],
                      marker, context.textStyle);
      }
    }

    if (selfClosing || tag == "meta" || tag == "link" || tag == "input")
      stack.pop_back();
    position = close + 1;
  }

  return true;
}

} // namespace document
