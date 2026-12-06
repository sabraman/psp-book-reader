#include "html_text_extractor.h"
#include "debug_logger.h"
#include <cctype>
#include <cstring>
#include <strings.h>

namespace {
  // 's' points just after "</".
  // Returns `true` if the tag name equals `name` (case-insensitive)
  // and ends at '>', '/', whitespace or end of string.
  bool ClosingTagIs(const char *s, const char *name) {
    size_t n = strlen(name);
    if (strlen(s) < n)
      return false; // never let strncasecmp read past the terminator
    if (strncasecmp(s, name, n) != 0)
      return false;
    char e = s[n];
    return e == '>' || e == '/' || e == '\0' || isspace((unsigned char)e);
  }

  bool IsHeading(const char *name) {
    return name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && name[2] == '\0';
  }

  bool IsBlockTag(const char *name) {
    static const char *kBlock[] = {
        "p",       "div",     "li",     "ul",       "ol",     "dl",
        "dt",      "dd",      "tr",     "td",       "th",     "table",
        "thead",   "tbody",   "tfoot",  "caption",  "option", "section",
        "article", "aside",   "header", "footer",   "nav",    "blockquote",
        "pre",     "hr",      "hgroup", "figure",   "figcaption",
        "address", "body"
    };

    for (const char *b : kBlock)
      if (strcmp(name, b) == 0)
        return true;

    return false;
  }

  // Bounded case-insensitive substring search within [begin, end).
  const char *BoundedFindCI(const char *begin, const char *end,
                            const char *needle) {
    size_t n = strlen(needle);
    if (end - begin < (long)n)
      return nullptr;
    for (const char *p = begin; p + n <= end; ++p) {
      if (strncasecmp(p, needle, n) == 0)
        return p;
    }
    return nullptr;
  }

  // Find a CSS property name at a declaration boundary (start of
  // the style value, or after ';'/whitespace), so embedded text
  // like "xfont-weight" does not count.
  const char *FindProperty(const char *v, const char *vEnd,
                           const char *name) {
    const char *p = v;
    while (p) {
      p = BoundedFindCI(p, vEnd, name);
      if (!p)
        return nullptr;
      if (p == v || p[-1] == ';' || isspace((unsigned char)p[-1]))
        return p;
      p++;
    }
    return nullptr;
  }

  // True when `kw` matches at `val` and is followed by a value
  // delimiter (end, whitespace, ';', '!'), so "boldish"/"italicx"
  // do not count as keywords.
  bool KeywordAhead(const char *val, const char *vEnd, const char *kw) {
    size_t n = strlen(kw);
    if (val + (long)n > vEnd || strncasecmp(val, kw, n) != 0)
      return false;
    const char *after = val + n;
    return after >= vEnd || *after == ';' || *after == '!' ||
           isspace((unsigned char)*after);
  }

  // Tri-state emphasis bits returned by StyleAttrFlags: an
  // explicit normal/<600 declaration clears inherited emphasis
  // instead of merely not setting it.
  enum StyleFlagBits : unsigned char {
    SF_BOLD_SET = 1,
    SF_ITALIC_SET = 2,
    SF_BOLD_CLEARED = 4,
    SF_ITALIC_CLEARED = 8,
  };

  // Walk the attribute list in the tag region [p, q) (after the tag
  // name) looking for a style attribute at an attribute-name
  // position, so `style=` inside another attribute's quoted value
  // does not count. Quoted and unquoted values are accepted.
  bool FindStyleAttrValue(const char *p, const char *q, const char **outB,
                          const char **outE) {
    const char *r = p;
    while (r < q) {
      while (r < q && (isspace((unsigned char)*r) || *r == '/'))
        r++;
      if (r >= q || *r == '>')
        break; // '>' inside the region (stray quote): stop, no progress otherwise
      const char *nameStart = r;
      while (r < q && !isspace((unsigned char)*r) && *r != '=' &&
             *r != '>' && *r != '/')
        r++;
      size_t nameLen = (size_t)(r - nameStart);
      while (r < q && isspace((unsigned char)*r))
        r++;
      const char *valB = nullptr;
      const char *valE = nullptr;
      if (r < q && *r == '=') {
        r++;
        while (r < q && isspace((unsigned char)*r))
          r++;
        if (r < q && (*r == '"' || *r == '\'')) {
          char quote = *r++;
          valB = r;
          while (r < q && *r != quote)
            r++;
          valE = r;
          if (r < q)
            r++;
        } else {
          valB = r;
          while (r < q && !isspace((unsigned char)*r) && *r != '>')
            r++;
          valE = r;
        }
      }
      if (valB && nameLen == 5 &&
          strncasecmp(nameStart, "style", 5) == 0) {
        *outB = valB;
        *outE = valE;
        return true;
      }
    }
    return false;
  }

  // Emphasis bits (SF_*) from a style="..." attribute inside the
  // tag region [p, q): font-weight bold/bolder/>=600 set,
  // normal/lighter/<600 cleared; font-style italic/oblique set,
  // normal cleared. Bounded by the region and by a 1 KiB scan
  // window (style= lives near the tag name in practice).
  unsigned char StyleAttrFlags(const char *p, const char *q) {
    unsigned char flags = 0;
    if (q - p > 1024)
      q = p + 1024;
    const char *v = nullptr;
    const char *vEnd = nullptr;
    if (!FindStyleAttrValue(p, q, &v, &vEnd))
      return 0;
    const char *w = FindProperty(v, vEnd, "font-weight");
    if (w) {
      const char *val = w + 11;
      while (val < vEnd &&
             (isspace((unsigned char)*val) || *val == ':'))
        val++;
      if (KeywordAhead(val, vEnd, "bold") ||
          KeywordAhead(val, vEnd, "bolder")) {
        flags |= SF_BOLD_SET;
      } else if (KeywordAhead(val, vEnd, "normal") ||
                 KeywordAhead(val, vEnd, "lighter")) {
        flags |= SF_BOLD_CLEARED;
      } else if (val < vEnd && isdigit((unsigned char)*val)) {
        int weight = 0;
        const char *digitsEnd = val;
        while (digitsEnd < vEnd && isdigit((unsigned char)*digitsEnd)) {
          if (weight <= 10000)
            weight = weight * 10 + (*digitsEnd - '0');
          digitsEnd++;
        }
        bool delimited = digitsEnd >= vEnd || *digitsEnd == ';' ||
                         *digitsEnd == '!' ||
                         isspace((unsigned char)*digitsEnd);
        if (delimited) {
          flags |= weight >= 600 ? SF_BOLD_SET : SF_BOLD_CLEARED;
        }
      }
    }
    const char *st = FindProperty(v, vEnd, "font-style");
    if (st) {
      const char *val = st + 10;
      while (val < vEnd &&
             (isspace((unsigned char)*val) || *val == ':'))
        val++;
      if (KeywordAhead(val, vEnd, "italic") ||
          KeywordAhead(val, vEnd, "oblique")) {
        flags |= SF_ITALIC_SET;
      } else if (KeywordAhead(val, vEnd, "normal")) {
        flags |= SF_ITALIC_CLEARED;
      }
    }
    return flags;
  }

  bool IsVoidElement(const char *name) {
    static const char *kVoid[] = {"br",   "hr",   "img",  "input", "meta",
                                  "link", "col",  "base", "area",  "embed",
                                  "source", "track", "wbr"};
    for (size_t i = 0; i < sizeof(kVoid) / sizeof(kVoid[0]); i++) {
      if (strcmp(name, kVoid[i]) == 0)
        return true;
    }
    return false;
  }

  // Scans forward for the '>' that really ends a markup construct,
  // skipping quoted attribute values (which may contain '>').
  // Returns nullptr if the string ends first. When not null,
  // *sawGtInQuote reports whether a '>' was passed inside an open
  // quote on the way. That is only pattern evidence: the parser cannot
  // distinguish an intentional '>' in a value (title="a > b") from a
  // forgotten closing quote, so the call site logs the pattern without
  // claiming which one happened.
  const char *FindEndGt(const char *q, bool *sawGtInQuote = nullptr) {
    char quote = 0; // when quote == 0 we are outside of quotes
    while (*q) {
      if (quote) {
        if (*q == quote)
          quote = 0;
        else if (*q == '>' && sawGtInQuote)
          *sawGtInQuote = true;
      } else if (*q == '"' || *q == '\'') {
        quote = *q;
      } else if (*q == '>') {
        return q;
      }
      q++;
    }
    return nullptr;
  }

} // namespace

HtmlTextExtractor::HtmlTextExtractor() {}

HtmlTextExtractor::~HtmlTextExtractor() {}

bool HtmlTextExtractor::IsWhitespace(char c) {
  return (c == ' ' || c == '\t' || c == '\n' || c == '\r');
}

int HtmlTextExtractor::ExtractWords(const char *html, char **words,
                                    TextStyle *styles, int *wordLens,
                                    unsigned char *wordFlags, int maxWords,
                                    char *wordBuffer, int bufferSize) {
  if (!html || !words || !styles || !wordLens || maxWords == 0 || !wordBuffer ||
      bufferSize == 0)
    return 0;

  int wordCount = 0;
  int bufferPos = 0;
  TextStyle currentStyle = TextStyle::NORMAL;

  // Inline emphasis state: a bounded stack of open elements with
  // tri-state bold/italic contributions (-1 unset, 0 explicitly
  // cleared, 1 set). Semantic tags and inline style= declarations
  // both write entries; an explicit normal on an inner element
  // cancels inherited emphasis until its close. Reset at
  // block/heading boundaries (see the tag handling below).
  // Elements beyond the cap are not tracked: their content still
  // inherits tracked ancestors, and their close tag may pop a
  // same-name tracked ancestor (documented degradation).
  struct ElementSpan {
    char name[16];
    signed char bold;
    signed char italic;
  };
  ElementSpan elementStack[32];
  int elementStackCount = 0;
  auto resetInlineEmphasis = [&]() { elementStackCount = 0; };
  auto pushElement = [&](const char *name, signed char bold,
                         signed char italic) {
    if (elementStackCount >= 32)
      return;
    ElementSpan &e = elementStack[elementStackCount++];
    memcpy(e.name, name, strlen(name) + 1);
    e.bold = bold;
    e.italic = italic;
  };
  auto popElement = [&](const char *name) {
    for (int i = elementStackCount - 1; i >= 0; --i) {
      if (strcmp(elementStack[i].name, name) == 0) {
        elementStackCount = i;
        return;
      }
    }
  };
  auto currentFlags = [&]() -> unsigned char {
    unsigned char f = 0;
    bool boldDone = false;
    bool italicDone = false;
    for (int i = elementStackCount - 1; i >= 0 && !(boldDone && italicDone);
         --i) {
      if (!boldDone && elementStack[i].bold != -1) {
        if (elementStack[i].bold == 1)
          f |= WORD_FLAG_BOLD;
        boldDone = true;
      }
      if (!italicDone && elementStack[i].italic != -1) {
        if (elementStack[i].italic == 1)
          f |= WORD_FLAG_ITALIC;
        italicDone = true;
      }
    }
    return f;
  };
  // Emphasis snapshot taken at the current word's first character:
  // evaluating depths at commit time would miss words whose closing
  // emphasis tag precedes the whitespace that commits them.
  unsigned char currentWordFlagsSnapshot = 0;

  // When non-null we are inside <script>/<style>/<title>: everything is
  // ignored until the matching closing tag.
  const char *skipElem = nullptr;

  char currentWord[256];
  int currentWordLen = 0;

  auto commitWord = [&]() {
    if (currentWordLen > 0 && wordCount < maxWords) {
      currentWord[currentWordLen] = '\0';
      if (bufferPos + currentWordLen + 1 < bufferSize) {
        strcpy(wordBuffer + bufferPos, currentWord);
        words[wordCount] = wordBuffer + bufferPos;
        styles[wordCount] = currentStyle;
        if (wordFlags)
          wordFlags[wordCount] = currentWordFlagsSnapshot;
        wordLens[wordCount] = currentWordLen;
        wordCount++;
        bufferPos += currentWordLen + 1;
      }
      currentWordLen = 0;
    }
  };

  // force == false: skipped at the very start and if the previous word is
  // already a newline (so nested blocks / </p><p> give one break, not many).
  // force == true (<br>): always pushed; the layout renders a run of two
  // or more '\n' words as a visible blank line (so <br><br> makes one).
  auto pushNewline = [&](bool force) {
    if (!force &&
        (wordCount == 0 || (words[wordCount - 1] && words[wordCount - 1][0] == '\n')))
      return;
    if (wordCount < maxWords && bufferPos + 2 < bufferSize) {
      strcpy(wordBuffer + bufferPos, "\n");
      words[wordCount] = wordBuffer + bufferPos;
      styles[wordCount] = TextStyle::NORMAL; // Newlines are style-neutral
      if (wordFlags)
        wordFlags[wordCount] = 0;
      wordLens[wordCount] = 1;
      wordCount++;
      bufferPos += 2;
    }
  };

  // Main loop through characters
  for (int i = 0; html[i] && wordCount < maxWords; i++) {
    char c = html[i];

    // Part 1: inside <script>/<style>/<title>: looking for a closing tag
    // with the same name. When found - skipping everything in between.
    if (skipElem) {
      // <title> content never contains other tags: hitting a different
      // '<' means </title> is missing. Resume normal parsing there so a
      // broken head cannot swallow the whole chapter body (unlike
      // <script>/<style>, whose content may legitimately embed markup).
      if (c == '<' && strcmp(skipElem, "title") == 0 &&
          !(html[i + 1] == '/' && ClosingTagIs(&html[i + 2], skipElem))) {
        DebugLogger::Log("Unterminated <title>: resuming at the next tag");
        skipElem = nullptr;
        // fall through: let Part 2 below process this tag normally
      } else {
        if (c == '<' && html[i + 1] == '/' &&
            ClosingTagIs(&html[i + 2], skipElem)) {
          const char *gt = FindEndGt(&html[i]);
          if (!gt) {
            // Unterminated quote in the closing tag: lenient fallback
            // (mirrors the tag scan) - recover at the first '>' instead
            // of dropping the rest of the chapter.
            DebugLogger::Log("Malformed tag: recovering at the first '>'");
            gt = strchr(&html[i], '>');
          }
          if (!gt) {
            // The element never closes: the rest of the input is its
            // content, so there is nothing more to render.
            DebugLogger::Log("Unterminated <%s>: rest of chapter skipped",
                             skipElem);
            break;
          }
          i = (int)(gt - html);
          skipElem = nullptr;
        }
        continue;
      }
    }

    // Part 2: markup and tags
    if (c == '<') {

      // Markup: skipping everything inside the markup constructions

      // Comment: skip to "-->"
      if (strncmp(&html[i], "<!--", 4) == 0) {
        commitWord(); // comments are invisible: don't glue the words around
        // HTML5 abrupt-closing-of-empty-comment: <!--> and <!---> are
        // complete comments, not unterminated ones.
        if (html[i + 4] == '>' ||
            (html[i + 4] == '-' && html[i + 5] == '>')) {
          i += (html[i + 4] == '>') ? 4 : 5;
          continue;
        }
        // HTML5: a comment ends at "-->", or - as an incorrectly-closed
        // comment - at "--!>". Take whichever comes first.
        const char *e1 = strstr(&html[i + 4], "-->");
        const char *e2 = strstr(&html[i + 4], "--!>");
        const char *e = nullptr;
        int eOff = 2; // distance from 'e' to the closing '>'
        if (e1 && (!e2 || e1 <= e2)) {
          e = e1;
        } else if (e2) {
          e = e2;
          eOff = 3; // "--!>" is one char longer than "-->"
        }
        if (!e) {
          // Unterminated comment: it runs to the end of input (HTML5 and
          // CrossPoint's lexer agree) - nothing renderable follows it.
          DebugLogger::Log("Unterminated comment: rest of chapter skipped");
          break;
        }
        i = (int)(e - html) + eOff;
        continue;
      }
      // CDATA: skip to "]]>"
      if (strncmp(&html[i], "<![CDATA[", 9) == 0) {
        commitWord(); // CDATA is invisible in HTML: don't glue around it
        const char *e = strstr(&html[i + 9], "]]>");
        if (!e) {
          // Unterminated CDATA: runs to the end of input, like a comment.
          DebugLogger::Log("Unterminated CDATA: rest of chapter skipped");
          break;
        }
        i = (int)(e - html) + 2;
        continue;
      }
      // <?xml ...?>, <!DOCTYPE ...>: skip to the closing '>', ignoring
      // '>' inside quoted values (same rule as normal tags).
      if (html[i + 1] == '!' || html[i + 1] == '?') {
        commitWord(); // declarations are invisible: don't glue around them
        const char *gt = FindEndGt(&html[i]);
        if (!gt) {
          // Unterminated declaration: runs to the end of input.
          DebugLogger::Log("Unterminated declaration: rest of chapter skipped");
          break;
        }
        i = (int)(gt - html);
        continue;
      }

      // HTML tags:
      //  1. Checking if it's a closing tag
      //  2. Reading the name and finding the closing '>' of the tag
      //  3. Checking if it's a self closing tag and decide what to do
      //     with a tag according to its name and status (opening/closing/self-closing).
      const char *t = &html[i + 1];
      bool closingTag = (*t == '/');
      if (closingTag)
        t++;

      // Reading the tag name (lower-cased, max 15 chars).
      char tag_name[16];
      int nl = 0;
      bool tooLong = false;
      const char *p = t;

      while (*p && *p != '>' && *p != '/' && !isspace((unsigned char)*p)) {
        if (nl < 15)
          tag_name[nl++] = (char)tolower((unsigned char)*p);
        else
          tooLong = true;
        p++;
      }

      tag_name[nl] = '\0';
      if (tooLong)
        tag_name[0] = '\0';

      // Looking for the `>` that really ends the tag.
      // Finding just the first `>` isn't enough, because attribute values
      // of a tag can contain one:
      //
      //    <a title="a > b" href="x">link</a>
      //
      // Policy note (settled): if an attribute quote stays open past a
      // '>' (e.g. <a href="x>foo <i>y</i> ">text), the prose up to the
      // tag's real end is swallowed into the attribute value. That is
      // HTML5-tokenizer-accurate (browsers do exactly the same), the
      // loss is bounded to a single tag span, and it is logged below -
      // unlike the EOF case, which recovers leniently at the first '>'.
      // The log wording ("Attribute value spans a '>'") is deliberately
      // pattern-neutral: see FindEndGt for why no verdict is possible.
      bool sawGtInQuote = false;
      const char *q = FindEndGt(p, &sawGtInQuote);

      // q is the real tag end, or null when the tag never closes.
      bool recovered = false;
      if (!q) {
        // Unterminated tag (e.g. an unclosed attribute quote). Lenient
        // fallback, after the CrossPoint firmware pattern: one malformed
        // tag must not cost the reader the rest of the chapter, so resume
        // at the first '>' and keep rendering the text that follows.
        q = strchr(p, '>');
        if (!q) {
          DebugLogger::Log("Unterminated tag: rest of chapter skipped");
          break; // no '>' at all: the tag runs to the end of input
        }
        recovered = true;
        DebugLogger::Log("Malformed tag: recovering at the first '>'");
      } else if (sawGtInQuote) {
        // A '>' was passed inside an attribute value. The parser cannot
        // distinguish an intentional '>' in a value (title="a > b") from
        // a forgotten closing quote that swallowed prose up to this
        // tag's end (href="x>foo <i>y</i> ") - both parse as the same
        // tag, exactly as the HTML5 tokenizer does. Log the pattern
        // without claiming which one happened.
        DebugLogger::Log("Attribute value spans a '>' (HTML5 parses it "
                         "as part of the value)");
      }

      // A recovered tag is malformed by definition: a '/' just before the
      // recovered '>' may be a quote fragment, not a self-closing marker.
      // Treat it as a normal tag so <script src="foo/> (missing closing
      // quote) still enters the skipElem path instead of leaking its body.
      bool selfClosingTag = !recovered && q > p && q[-1] == '/';

      if (!closingTag) {
        if (strcmp(tag_name, "script") == 0) {
          if (!selfClosingTag) {
            commitWord(); // don't glue the words around the skipped element
            skipElem = "script";
          }
        } else if (strcmp(tag_name, "style") == 0) {
          if (!selfClosingTag) {
            commitWord();
            skipElem = "style";
          }
        } else if (strcmp(tag_name, "title") == 0) {
          // <title> is the only text-bearing <head> element in practice;
          // skip to </title> so the chapter title doesn't leak as line 1.
          if (!selfClosingTag) {
            commitWord();
            skipElem = "title";
          }
        } else if (strcmp(tag_name, "br") == 0) {
          commitWord();
          pushNewline(true);
        } else if (IsHeading(tag_name)) {
          commitWord();
          resetInlineEmphasis();
          if (!selfClosingTag) { // it's a rare but valid case for XHTML
            if (tag_name[1] == '1')
              currentStyle = TextStyle::H1;
            else if (tag_name[1] == '2')
              currentStyle = TextStyle::H2;
            else if (tag_name[1] == '3')
              currentStyle = TextStyle::H3;
            else
              currentStyle = TextStyle::NORMAL;
          }
          pushNewline(false);
        } else if (IsBlockTag(tag_name)) {
          commitWord(); // commit pending text with its own style first
          // Simplified model: any block boundary (opening tag or stray
          // closing tag) auto-closes an open heading; block content is
          // always normal-styled here. Not strict HTML5: browsers keep
          // the heading open through <p>/<div> - the symmetry is the
          // point, not browser fidelity.
          currentStyle = TextStyle::NORMAL;
          resetInlineEmphasis();
          pushNewline(false);
        }
        // Track every non-void, non-skipped opening element for
        // emphasis: semantic <b>/<strong>/<i>/<em> set their axis,
        // inline font-weight/font-style declarations override
        // (including explicit normal, which clears inheritance).
        if (!selfClosingTag && !IsVoidElement(tag_name) &&
            strcmp(tag_name, "script") != 0 &&
            strcmp(tag_name, "style") != 0 &&
            strcmp(tag_name, "title") != 0) {
          unsigned char sf = StyleAttrFlags(p, q);
          signed char boldState = -1;
          signed char italicState = -1;
          if (sf & SF_BOLD_CLEARED)
            boldState = 0;
          else if ((sf & SF_BOLD_SET) || strcmp(tag_name, "b") == 0 ||
                   strcmp(tag_name, "strong") == 0)
            boldState = 1;
          if (sf & SF_ITALIC_CLEARED)
            italicState = 0;
          else if ((sf & SF_ITALIC_SET) || strcmp(tag_name, "i") == 0 ||
                   strcmp(tag_name, "em") == 0)
            italicState = 1;
          pushElement(tag_name, boldState, italicState);
        }
        // anything else (span, a, img, ...) is inline: ignored,
        // and does not break the current word.
      } else {
        if (strcmp(tag_name, "br") == 0) {
          // Browsers treat a stray </br> as <br>.
          commitWord();
          pushNewline(true);
        } else if (IsHeading(tag_name)) {
          commitWord(); // commit with the heading's style first
          currentStyle = TextStyle::NORMAL;
          resetInlineEmphasis();
          pushNewline(false);
        } else if (IsBlockTag(tag_name)) {
          commitWord(); // commit pending text with its own style first
          // Same simplified model as the opening branch: any block
          // boundary resets the heading style. (Not strict HTML5: a
          // stray </p> inserts an empty p and an unmatched </div> is
          // ignored, so browsers would keep the heading open - the
          // symmetry is the point.)
          currentStyle = TextStyle::NORMAL;
          resetInlineEmphasis();
          pushNewline(false);
        }
        popElement(tag_name);
      }

      i = (int)(q - html); // now on '>', loop increment moves past it
      continue;
    }

    unsigned char uc = (unsigned char)c;
    // Check for CJK start byte (roughly 0xE0 - 0xEF for common CJK)
    if (uc >= 0xE0 && uc <= 0xEF) {
      // Commit pending word first
      commitWord();

      // Capture the 3-byte char as a standalone "word"
      if (html[i + 1] && html[i + 2]) {
        currentWordFlagsSnapshot = currentFlags();
        currentWord[0] = c;
        currentWord[1] = html[i + 1];
        currentWord[2] = html[i + 2];
        currentWordLen = 3;
        commitWord(); // Commit this character immediately
        i += 2;       // Skip next 2 bytes (loop adds 1 more)
      }
    } else if (IsWhitespace(c)) {
      commitWord();
    } else if (currentWordLen < 255) {
      if (currentWordLen == 0)
        currentWordFlagsSnapshot = currentFlags();
      currentWord[currentWordLen++] = c;
    }
  }

  commitWord();
  if (wordCount < maxWords) {
    words[wordCount] = nullptr;
  }
  DebugLogger::Log("Extracted %d words", wordCount);
  return wordCount;
}
