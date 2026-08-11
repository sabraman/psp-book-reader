#pragma once

#include "document_model.h"

#include <cstddef>
#include <string>
#include <vector>

namespace css {

struct Element {
  std::string tag;
  std::string id;
  std::vector<std::string> classes;
};

struct Declaration {
  std::string property;
  std::string value;
};

struct Selector {
  std::vector<Element> parts;
  int specificity = 0;

  bool Matches(const Element &current,
               const std::vector<Element> &ancestors) const;
};

struct Rule {
  Selector selector;
  std::vector<Declaration> declarations;
  std::size_t sourceOrder = 0;
};

struct ComputedStyle {
  document::TextStyle text;
  document::TextAlignment alignment = document::TextAlignment::LEFT;
  document::TextDirection direction = document::TextDirection::AUTO;
  bool displayNone = false;
  bool block = true;
  int marginBeforePx = 0;
  int marginAfterPx = 0;
  int paddingBeforePx = 0;
  int paddingAfterPx = 0;
  int textIndentPx = 0;
};

class Parser {
public:
  bool Parse(const std::string &stylesheet, std::size_t maxRules = 2048,
             std::size_t maxDeclarationsPerRule = 32);

  void Append(const Parser &other, std::size_t maxRules = 2048);

  ComputedStyle Resolve(const Element &current,
                        const std::vector<Element> &ancestors,
                        const ComputedStyle *parent = nullptr,
                        const std::string &inlineStyle = std::string()) const;

  const std::vector<Rule> &Rules() const { return rules_; }

  static bool ParseInlineDeclarations(const std::string &text,
                                      std::vector<Declaration> *out,
                                      std::size_t maxDeclarations = 32);

private:
  std::vector<Rule> rules_;
};

} // namespace css
