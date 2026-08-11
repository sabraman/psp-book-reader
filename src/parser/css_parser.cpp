#include "css_parser.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <map>
#include <sstream>

namespace css {
namespace {

std::string Trim(const std::string &value) {
  std::size_t begin = 0;
  while (begin < value.size() &&
         std::isspace(static_cast<unsigned char>(value[begin])))
    ++begin;
  std::size_t end = value.size();
  while (end > begin &&
         std::isspace(static_cast<unsigned char>(value[end - 1])))
    --end;
  return value.substr(begin, end - begin);
}

std::string Lower(std::string value) {
  for (std::size_t i = 0; i < value.size(); ++i)
    value[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(value[i])));
  return value;
}

std::vector<std::string> Split(const std::string &value, char delimiter) {
  std::vector<std::string> result;
  std::size_t start = 0;
  for (std::size_t i = 0; i <= value.size(); ++i) {
    if (i == value.size() || value[i] == delimiter) {
      result.push_back(Trim(value.substr(start, i - start)));
      start = i + 1;
    }
  }
  return result;
}

bool HasClass(const Element &element, const std::string &name) {
  for (std::size_t i = 0; i < element.classes.size(); ++i) {
    if (element.classes[i] == name)
      return true;
  }
  return false;
}

bool MatchesSimple(const Element &wanted, const Element &actual) {
  if (!wanted.tag.empty() && wanted.tag != "*" &&
      Lower(wanted.tag) != Lower(actual.tag))
    return false;
  if (!wanted.id.empty() && wanted.id != actual.id)
    return false;
  for (std::size_t i = 0; i < wanted.classes.size(); ++i) {
    if (!HasClass(actual, wanted.classes[i]))
      return false;
  }
  return true;
}

bool ParseSimpleSelector(const std::string &source, Element *element,
                         int *specificity) {
  if (!element || !specificity)
    return false;
  std::size_t i = 0;
  if (source.empty())
    return false;

  if (source[i] == '*' || std::isalpha(static_cast<unsigned char>(source[i])) ||
      source[i] == '_') {
    const std::size_t begin = i++;
    while (i < source.size() &&
           (std::isalnum(static_cast<unsigned char>(source[i])) ||
            source[i] == '_' || source[i] == '-'))
      ++i;
    element->tag = Lower(source.substr(begin, i - begin));
    if (element->tag != "*")
      *specificity += 1;
  }

  while (i < source.size()) {
    const char marker = source[i++];
    if (marker != '#' && marker != '.')
      return false;
    const std::size_t begin = i;
    while (i < source.size() &&
           (std::isalnum(static_cast<unsigned char>(source[i])) ||
            source[i] == '_' || source[i] == '-'))
      ++i;
    if (begin == i)
      return false;
    const std::string name = source.substr(begin, i - begin);
    if (marker == '#') {
      element->id = name;
      *specificity += 100;
    } else {
      element->classes.push_back(name);
      *specificity += 10;
    }
  }
  return !element->tag.empty() || !element->id.empty() ||
         !element->classes.empty();
}

bool ParseSelector(const std::string &source, Selector *selector) {
  if (!selector)
    return false;
  std::istringstream stream(Trim(source));
  std::string part;
  while (stream >> part) {
    Element element;
    if (!ParseSimpleSelector(part, &element, &selector->specificity))
      return false;
    selector->parts.push_back(element);
  }
  return !selector->parts.empty();
}

std::string StripComments(const std::string &source) {
  std::string result;
  result.reserve(source.size());
  for (std::size_t i = 0; i < source.size();) {
    if (i + 1 < source.size() && source[i] == '/' && source[i + 1] == '*') {
      const std::size_t end = source.find("*/", i + 2);
      if (end == std::string::npos)
        break;
      i = end + 2;
    } else {
      result.push_back(source[i++]);
    }
  }
  return result;
}

bool ParseLength(const std::string &raw, int minValue, int maxValue,
                 int *out) {
  if (!out)
    return false;
  std::string value = Lower(Trim(raw));
  if (value.empty())
    return false;
  char *end = nullptr;
  const double number = std::strtod(value.c_str(), &end);
  if (!end || end == value.c_str())
    return false;
  const std::string unit = Trim(value.substr(static_cast<std::size_t>(end - value.c_str())));
  double pixels = number;
  if (unit == "em" || unit == "rem")
    pixels = number * 16.0;
  else if (unit == "%")
    pixels = number * 0.16;
  else if (!unit.empty() && unit != "px" && unit != "pt")
    return false;
  if (pixels < minValue)
    pixels = minValue;
  if (pixels > maxValue)
    pixels = maxValue;
  *out = static_cast<int>(pixels + (pixels >= 0 ? 0.5 : -0.5));
  return true;
}

bool ParseColor(const std::string &raw, uint32_t *out) {
  if (!out)
    return false;
  const std::string value = Lower(Trim(raw));
  if (value.size() == 7 && value[0] == '#') {
    char *end = nullptr;
    const unsigned long rgb = std::strtoul(value.c_str() + 1, &end, 16);
    if (end && *end == '\0') {
      *out = 0xFF000000u | static_cast<uint32_t>(rgb);
      return true;
    }
  }
  if (value == "black") {
    *out = 0xFF000000u;
    return true;
  }
  if (value == "white") {
    *out = 0xFFFFFFFFu;
    return true;
  }
  return false;
}

void ApplyDeclaration(const Declaration &declaration, ComputedStyle *style) {
  if (!style)
    return;
  const std::string property = Lower(Trim(declaration.property));
  const std::string value = Lower(Trim(declaration.value));
  if (property == "display") {
    if (value == "none")
      style->displayNone = true;
    else if (value == "block" || value == "list-item")
      style->block = true;
    else if (value == "inline")
      style->block = false;
  } else if (property == "font-size") {
    int pixels = 16;
    if (ParseLength(value, 6, 72, &pixels))
      style->text.fontScalePercent = pixels * 100 / 16;
  } else if (property == "font-weight") {
    if (value == "normal")
      style->text.weight = 400;
    else if (value == "bold" || value == "bolder")
      style->text.weight = 700;
    else
      style->text.weight =
          std::max(100, std::min(900, std::atoi(value.c_str())));
  } else if (property == "font-style") {
    style->text.italic = value == "italic" || value == "oblique";
  } else if (property == "text-decoration") {
    style->text.underline = value.find("underline") != std::string::npos;
    style->text.strikeThrough = value.find("line-through") != std::string::npos;
  } else if (property == "text-align") {
    if (value == "right")
      style->alignment = document::TextAlignment::RIGHT;
    else if (value == "center")
      style->alignment = document::TextAlignment::CENTER;
    else if (value == "justify")
      style->alignment = document::TextAlignment::JUSTIFY;
    else
      style->alignment = document::TextAlignment::LEFT;
  } else if (property == "text-indent") {
    ParseLength(value, -256, 256, &style->textIndentPx);
  } else if (property == "line-height") {
    if (value == "normal")
      style->text.lineHeight = 1.25f;
    else {
      char *end = nullptr;
      const double line = std::strtod(value.c_str(), &end);
      if (end && end != value.c_str())
        style->text.lineHeight = static_cast<float>(std::max(0.8, std::min(3.0, line)));
    }
  } else if (property == "margin-top" || property == "padding-top") {
    int pixels = 0;
    if (ParseLength(value, 0, 256, &pixels)) {
      if (property[0] == 'm')
        style->marginBeforePx = pixels;
      else
        style->paddingBeforePx = pixels;
    }
  } else if (property == "margin-bottom" || property == "padding-bottom") {
    int pixels = 0;
    if (ParseLength(value, 0, 256, &pixels)) {
      if (property[0] == 'm')
        style->marginAfterPx = pixels;
      else
        style->paddingAfterPx = pixels;
    }
  } else if (property == "direction") {
    if (value == "rtl")
      style->direction = document::TextDirection::RTL;
    else if (value == "ltr")
      style->direction = document::TextDirection::LTR;
  } else if (property == "color") {
    ParseColor(value, &style->text.foreground);
  } else if (property == "background-color") {
    ParseColor(value, &style->text.background);
  } else if (property == "vertical-align") {
    if (value == "super")
      style->text.baselineShift = 1;
    else if (value == "sub")
      style->text.baselineShift = -1;
  }
}

} // namespace

bool Selector::Matches(const Element &current,
                       const std::vector<Element> &ancestors) const {
  if (parts.empty() || !MatchesSimple(parts.back(), current))
    return false;
  std::size_t ancestorIndex = ancestors.size();
  for (std::size_t partIndex = parts.size() - 1; partIndex > 0; --partIndex) {
    bool found = false;
    while (ancestorIndex > 0) {
      --ancestorIndex;
      if (MatchesSimple(parts[partIndex - 1], ancestors[ancestorIndex])) {
        found = true;
        break;
      }
    }
    if (!found)
      return false;
  }
  return true;
}

bool Parser::ParseInlineDeclarations(const std::string &text,
                                     std::vector<Declaration> *out,
                                     std::size_t maxDeclarations) {
  if (!out)
    return false;
  out->clear();
  const std::vector<std::string> values = Split(text, ';');
  for (std::size_t i = 0; i < values.size() && out->size() < maxDeclarations; ++i) {
    const std::size_t colon = values[i].find(':');
    if (colon == std::string::npos)
      continue;
    Declaration declaration;
    declaration.property = Trim(values[i].substr(0, colon));
    declaration.value = Trim(values[i].substr(colon + 1));
    if (!declaration.property.empty() && !declaration.value.empty())
      out->push_back(declaration);
  }
  return true;
}

bool Parser::Parse(const std::string &stylesheet, std::size_t maxRules,
                   std::size_t maxDeclarationsPerRule) {
  rules_.clear();
  if (stylesheet.size() > 256 * 1024)
    return false;
  const std::string source = StripComments(stylesheet);
  std::size_t position = 0;
  while (position < source.size() && rules_.size() < maxRules) {
    const std::size_t open = source.find('{', position);
    if (open == std::string::npos)
      break;
    const std::size_t close = source.find('}', open + 1);
    if (close == std::string::npos)
      break;
    const std::vector<std::string> selectors = Split(source.substr(position, open - position), ',');
    std::vector<Declaration> declarations;
    ParseInlineDeclarations(source.substr(open + 1, close - open - 1),
                            &declarations, maxDeclarationsPerRule);
    for (std::size_t i = 0; i < selectors.size() && rules_.size() < maxRules; ++i) {
      Rule rule;
      if (!ParseSelector(selectors[i], &rule.selector) || declarations.empty())
        continue;
      rule.declarations = declarations;
      rule.sourceOrder = rules_.size();
      rules_.push_back(rule);
    }
    position = close + 1;
  }
  return true;
}

void Parser::Append(const Parser &other, std::size_t maxRules) {
  for (std::size_t i = 0; i < other.rules_.size() && rules_.size() < maxRules;
       ++i) {
    Rule rule = other.rules_[i];
    rule.sourceOrder = rules_.size();
    rules_.push_back(rule);
  }
}

ComputedStyle Parser::Resolve(const Element &current,
                              const std::vector<Element> &ancestors,
                              const ComputedStyle *parent,
                              const std::string &inlineStyle) const {
  ComputedStyle result;
  if (parent) {
    result.text = parent->text;
    result.direction = parent->direction;
  }

  struct Winner {
    Declaration declaration;
    int specificity;
    std::size_t order;
  };
  std::map<std::string, Winner> winners;

  for (std::size_t i = 0; i < rules_.size(); ++i) {
    if (!rules_[i].selector.Matches(current, ancestors))
      continue;
    const int specificity = rules_[i].selector.specificity;
    for (std::size_t j = 0; j < rules_[i].declarations.size(); ++j) {
      const std::string property = Lower(Trim(rules_[i].declarations[j].property));
      if (property.empty())
        continue;
      std::map<std::string, Winner>::iterator current = winners.find(property);
      if (current == winners.end() || specificity > current->second.specificity ||
          (specificity == current->second.specificity &&
           rules_[i].sourceOrder >= current->second.order)) {
        winners[property] = {rules_[i].declarations[j], specificity,
                             rules_[i].sourceOrder};
      }
    }
  }

  std::vector<Declaration> inlineDeclarations;
  ParseInlineDeclarations(inlineStyle, &inlineDeclarations);
  for (std::size_t i = 0; i < inlineDeclarations.size(); ++i) {
    const std::string property = Lower(Trim(inlineDeclarations[i].property));
    if (!property.empty())
      winners[property] = {inlineDeclarations[i], 1000, i};
  }

  for (std::map<std::string, Winner>::const_iterator it = winners.begin();
       it != winners.end(); ++it)
    ApplyDeclaration(it->second.declaration, &result);
  return result;
}

} // namespace css
