// Host-side regression tests for HtmlTextExtractor and the shared
// blank-line layout logic.
//
// The extractor is a pure function over caller-owned buffers and the
// layout decision lives in src/core/blank_line_layout.h, so both run on
// any host with no PSP toolchain: TextStyle and DebugLogger are stubbed
// in tests/stubs/. Run with `make host-test`, which builds with
// ASan+UBSan and runs the assertions plus a seeded fuzz pass.
//
// Case groups:
//   1. the original self-closing-tag patch
//   2. lenient recovery for malformed markup (CrossPoint-style)
//   3. the extractor/layout newline-run contract (blank lines)
//   4. <title>/<script>/<style> skipping and word boundaries
//   5. heading style lifecycle
//   6. the layout-side blank-line rules (shared blank_line_layout.h)
//   7. diagnostics logs for malformed markup
//   8. integration sanity (also covered by the --fuzz pass)
//   9. font selection fallback (shared font_selection.h, issue #7)
//   10. emphasis flags (extractor word flags, issue #10)
//   11. line segment builder (shared line_segments.h, issue #10)

#include "html_text_extractor.h"
#include "debug_logger.h"
#include "blank_line_layout.h"
#include "font_selection.h"
#include "line_segments.h"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

// --- DebugLogger stub implementation (see tests/stubs/debug_logger.h) ---
int DebugLogger::logsEmitted = 0;
char DebugLogger::lastLog[256];
bool DebugLogger::quiet = false;
bool DebugLogger::capturing = false;
char DebugLogger::logBuffer[8192];

void DebugLogger::Init() {}
void DebugLogger::Close() {}

void DebugLogger::Log(const char *format, ...) {
  va_list args;
  va_start(args, format);
  vsnprintf(lastLog, sizeof(lastLog), format, args);
  va_end(args);
  logsEmitted++;
  if (capturing) {
    size_t used = strlen(logBuffer);
    if (used + 1 < sizeof(logBuffer)) {
      strncat(logBuffer, lastLog, sizeof(logBuffer) - used - 1);
      strncat(logBuffer, "\n", sizeof(logBuffer) - strlen(logBuffer) - 1);
    }
  }
  if (!quiet)
    printf("[log] %s\n", lastLog);
}

static int passes = 0;
static int failures = 0;

static void check(const char *name, bool cond) {
  if (cond) {
    passes++;
    printf("PASS %s\n", name);
  } else {
    failures++;
    printf("FAIL %s\n", name);
  }
}

static std::vector<std::string> extract(const char *html) {
  HtmlTextExtractor ex;
  static char *words[2048];
  static TextStyle styles[2048];
  static int lens[2048];
  static char buf[262144];
  int n = ex.ExtractWords(html, words, styles, lens, nullptr, 2048, buf,
                          (int)sizeof(buf));
  std::vector<std::string> out;
  for (int i = 0; i < n; i++)
    out.push_back(std::string(words[i], lens[i]));
  return out;
}

static std::string join(const std::vector<std::string> &v) {
  std::string s;
  for (size_t i = 0; i < v.size(); i++) {
    if (i)
      s += "|";
    s += v[i] == "\n" ? "\\n" : v[i];
  }
  return s;
}

static void expect(const char *name, const char *html, const char *want) {
  std::string s = join(extract(html));
  if (s == want) {
    passes++;
    printf("PASS %s\n", name);
  } else {
    failures++;
    printf("FAIL %s\n  got:  %s\n  want: %s\n", name, s.c_str(), want);
  }
}

// Asserts that extracting `html` emits a log line containing `needle`
// somewhere during the call (the trailing "Extracted N words" line is
// part of the capture too, so mid-run messages are found).
static void expectLogFires(const char *name, const char *html,
                           const char *needle) {
  DebugLogger::logBuffer[0] = '\0';
  DebugLogger::capturing = true;
  extract(html);
  DebugLogger::capturing = false;
  check(name, strstr(DebugLogger::logBuffer, needle) != nullptr);
}

static std::vector<TextStyle> extractStyles(const char *html) {
  HtmlTextExtractor ex;
  static char *words[2048];
  static TextStyle styles[2048];
  static int lens[2048];
  static char buf[262144];
  int n = ex.ExtractWords(html, words, styles, lens, nullptr, 2048, buf,
                          (int)sizeof(buf));
  std::vector<TextStyle> out;
  for (int i = 0; i < n; i++)
    out.push_back(styles[i]);
  (void)words;
  return out;
}

static void expectWordStyle(const char *name, const char *html,
                            const char *word, TextStyle want) {
  auto got = extract(html);
  auto st = extractStyles(html);
  bool found = false;
  TextStyle gotStyle = TextStyle::NORMAL;
  for (size_t i = 0; i < got.size(); i++) {
    if (got[i] == word) {
      found = true;
      gotStyle = st[i];
      break;
    }
  }
  if (found && gotStyle == want) {
    passes++;
    printf("PASS %s (style %d)\n", name, (int)want);
  } else {
    failures++;
    printf("FAIL %s: word %s %s, style %d (want %d)\n", name, word,
           found ? "found" : "MISSING", found ? (int)gotStyle : -1,
           (int)want);
  }
}

// Asserts the WORD_FLAG_* bits produced for each word, encoded as
// word:B / word:I / word:X (both) / word:- (none), newline words
// as \n:- (newlines are emphasis-neutral).
static void expectFlags(const char *name, const char *html,
                        const char *want) {
  HtmlTextExtractor ex;
  static char *words[2048];
  static TextStyle styles[2048];
  static int lens[2048];
  static unsigned char flags[2048];
  static char buf[262144];
  memset(flags, 0xFF, sizeof(flags)); // poison: unwritten entries must fail
  int n = ex.ExtractWords(html, words, styles, lens, flags, 2048, buf,
                          (int)sizeof(buf));
  std::string s;
  for (int i = 0; i < n; i++) {
    if (i)
      s += "|";
    std::string w(words[i], lens[i]);
    s += (w == "\n") ? "\\n" : w;
    s += ":";
    s += flags[i] == 3 ? "X"
         : flags[i] == 2 ? "I"
         : flags[i] == 1 ? "B"
         : flags[i] == 0 ? "-"
                         : "?";
  }
  if (s == want) {
    passes++;
    printf("PASS %s\n", name);
  } else {
    failures++;
    printf("FAIL %s\n  got:  %s\n  want: %s\n", name, s.c_str(), want);
  }
}

// Fixed-seed tag-soup fuzz: shakes out memory-safety bugs in the
// hand-rolled scanner (meaningful under the ASan+UBSan build).
static void fuzz(int iters) {
  const char *alpha = "<>/=\"'!-? abcdpdivscriptstyletitletbodyh1c\n\t";
  const int n = (int)strlen(alpha);
  unsigned seed = 12345; // fixed seed: reproducible failures
  HtmlTextExtractor ex;
  static char *words[2048];
  static TextStyle styles[2048];
  static int lens[2048];
  static unsigned char flags[2048];
  static char buf[262144];

  DebugLogger::quiet = true; // keep the pass output readable
  // Token-based generation half the time so emphasis/style paths
  // (<b>/<strong>/<em>, style= spans, CJK) actually form; the
  // char soup alone can never spell them.
  static const char *tokens[] = {
      "<b>", "</b>", "<i>", "</i>", "<strong>", "</strong>", "<em>",
      "</em>", "<span style=\"font-weight:700\">",
      "<span style='font-style:italic'>", "<span style=\"font-weight:bold\">",
      "<span>", "</span>", "<p>", "</p>", "<h1>", "</h1>", "<br>",
      "word ", "\xE4\xB8\xAD", "<span style=font-weight:bold>", "x "};
  const int nTokens = (int)(sizeof(tokens) / sizeof(tokens[0]));
  for (int it = 0; it < iters; it++) {
    char html[513];
    int len = 0;
    if (it % 2 == 0) {
      seed = seed * 1103515245 + 12345;
      int goal = (seed >> 16) % 480;
      while (len < goal) {
        seed = seed * 1103515245 + 12345;
        const char *tok = tokens[(seed >> 16) % nTokens];
        int tl = (int)strlen(tok);
        if (len + tl >= 512)
          break;
        memcpy(html + len, tok, tl);
        len += tl;
      }
    } else {
      seed = seed * 1103515245 + 12345;
      len = (seed >> 16) % 512;
      for (int j = 0; j < len; j++) {
        seed = seed * 1103515245 + 12345;
        html[j] = alpha[(seed >> 16) % n];
      }
    }
    html[len] = '\0';

    // Periodically exercise the tiny-buffer / small-budget paths too.
    int bufSize = (it % 4 == 0) ? 64 : (int)sizeof(buf);
    int maxWords = (it % 7 == 0) ? 3 : 2048;

    memset(flags, 0xFF, sizeof(flags));
    int got = ex.ExtractWords(html, words, styles, lens, flags, maxWords,
                              buf, bufSize);
    // Invariants: every returned word has flags within {0..3}
    // (poison catches unwritten entries) and newlines are neutral.
    for (int i = 0; i < got; i++) {
      if (flags[i] > 3) {
        failures++;
        printf("FAIL fuzz flags invariant it=%d word=%d flags=%d\n", it,
               i, (int)flags[i]);
        break;
      }
      if (lens[i] == 1 && words[i] && words[i][0] == '\n' &&
          flags[i] != 0) {
        failures++;
        printf("FAIL fuzz newline flags it=%d word=%d\n", it, i);
        break;
      }
    }
  }
  DebugLogger::quiet = false;
  printf("fuzz done: %d iterations\n", iters);
}

// Host-side mirror of main.cpp's LineInfo shape, for driving the shared
// blank-line logic in src/core/blank_line_layout.h.
struct TestLine {
  char text[256];
  TextStyle style;
  int startWordIdx;
  unsigned long long cacheKey;
  bool isBlank;
  int segCount;
};

static void layoutTests() {
  printf("--- layout newline-run rules (shared blank_line_layout.h) ---\n");

  // A fresh run of 2 emits exactly one blank slot with the contract fields.
  {
    TestLine slots[4] = {};
    slots[0].segCount = 99; // poison: blank-line writer must zero it
    auto r = LayoutNewlineRun(7, 2, 0, 4, 10, false, -1, 9, slots);
    check("run of 2 emits one blank", r.emitted && r.newTotalLines == 1);
    check("blank slot has empty text and isBlank set",
          slots[0].text[0] == '\0' && slots[0].isBlank &&
              slots[0].segCount == 0);
    check("blank slot style/start/cache contract",
          slots[0].style == TextStyle::NORMAL && slots[0].startWordIdx == 7 &&
              slots[0].cacheKey == 0);
    check("no anchor before a full page",
          !r.pushAnchor && r.emittedSlotIndex == 0 && !r.focusTarget);
  }

  // A single newline is only a line terminator.
  {
    TestLine slots[4] = {};
    auto r = LayoutNewlineRun(0, 1, 0, 4, 10, false, -1, 1, slots);
    check("single newline emits nothing",
          !r.emitted && r.newTotalLines == 0 && !slots[0].isBlank);
  }

  // THE chunk-split regression pin: a run of 4 split 2+2 across
  // per-frame budgets must yield exactly one blank slot, not two.
  {
    TestLine slots[4] = {};
    int blanks = 0, totalLines = 0;
    for (int chunk = 0; chunk < 2; chunk++) {
      bool prevBlank = totalLines > 0 && slots[totalLines - 1].isBlank;
      auto r = LayoutNewlineRun(chunk * 2, 2, totalLines, 4, 10, prevBlank,
                                -1, chunk * 2 + 2, slots);
      totalLines = r.newTotalLines;
      if (r.emitted)
        blanks++;
    }
    check("chunk-split run (2+2) emits exactly one blank", blanks == 1 &&
          totalLines == 1 && slots[0].isBlank && !slots[1].isBlank);
  }

  // An intact run of 4 also collapses to one blank.
  {
    TestLine slots[4] = {};
    auto r = LayoutNewlineRun(0, 4, 0, 4, 10, false, -1, 4, slots);
    check("intact run of 4 emits exactly one blank",
          r.emitted && r.newTotalLines == 1);
  }

  // Capacity: no slot beyond maxLines.
  {
    TestLine slots[4] = {};
    auto r = LayoutNewlineRun(0, 2, 4, 4, 10, false, -1, 2, slots);
    check("run at capacity emits nothing", !r.emitted);
  }

  // Position recovery fires only for targets inside the run.
  {
    TestLine slots[4] = {};
    check("target inside run focuses",
          LayoutNewlineRun(0, 2, 0, 4, 10, false, 1, 2, slots).focusTarget);
    check("target before run does not focus",
          !LayoutNewlineRun(2, 2, 0, 4, 10, false, 1, 4, slots).focusTarget);
    check("target at run end does not focus",
          !LayoutNewlineRun(0, 2, 0, 4, 10, false, 2, 2, slots).focusTarget);
    check("negative target never focuses",
          !LayoutNewlineRun(0, 2, 0, 4, 10, false, -1, 2, slots).focusTarget);
  }

  // prevBlank forces the early return with all result fields defaulted.
  {
    TestLine slots[4] = {};
    auto r = LayoutNewlineRun(0, 2, 0, 4, 10, true, 5, 2, slots);
    check("prevBlank short-circuits with defaults",
          !r.emitted && !r.focusTarget && !r.pushAnchor &&
              r.newTotalLines == 0 && r.emittedSlotIndex == -1);
  }

  // A standalone caller cannot hit a division by zero: linesPerPage is
  // clamped internally (clamping to 1 makes every line a page boundary).
  {
    TestLine slots[4] = {};
    auto r = LayoutNewlineRun(0, 2, 0, 4, 0, false, -1, 2, slots);
    check("linesPerPage clamped to 1, no division by zero",
          r.emitted && r.pushAnchor);
  }

  // Pagination: anchor lands exactly on page boundaries.
  {
    TestLine slots[20] = {};
    check("anchor pushed when the blank fills a page",
          LayoutNewlineRun(0, 2, 9, 20, 10, false, -1, 2, slots).pushAnchor);
    check("no anchor mid-page",
          !LayoutNewlineRun(0, 2, 0, 20, 10, false, -1, 2, slots).pushAnchor);
  }
}

// Injected existence predicate for ResolveFontPath tests: only the
// exact current existingPath/existingPath2 "exist" (two slots so the
// both-exist precedence case can be pinned).
static std::string existingPath;
static std::string existingPath2;
static bool TestExists(const std::string &path) {
  return path == existingPath || path == existingPath2;
}

// Issue #7: on device some styles' primary font failed to load while
// the others succeeded. PickFont must fall back per style instead of
// rendering nothing. Sentinels: 0 = not loaded.
static void fontSelectionTests() {
  printf("--- font selection fallback (shared font_selection.h) ---\n");
  const int P = 11, F = 22, PN = 33, FN = 44, NONE = 0;

  check("SMART ascii uses primary",
        PickFont(P, F, PN, FN, FontMode::SMART, false) == P);
  check("SMART wide text uses fallback",
        PickFont(P, F, PN, FN, FontMode::SMART, true) == F);
  check("SMART wide text without fallback uses primary",
        PickFont(P, NONE, PN, FN, FontMode::SMART, true) == P);
  check("SMART without primary uses fallback",
        PickFont(NONE, F, PN, FN, FontMode::SMART, false) == F);
  check("INTER_ONLY uses primary",
        PickFont(P, F, PN, FN, FontMode::INTER_ONLY, false) == P);
  check("INTER_ONLY without primary uses fallback (issue #7)",
        PickFont(NONE, F, PN, FN, FontMode::INTER_ONLY, false) == F);
  check("INTER_ONLY without style fonts borrows primary NORMAL",
        PickFont(NONE, NONE, PN, FN, FontMode::INTER_ONLY, false) == PN);
  check("INTER_ONLY without any primary borrows fallback NORMAL",
        PickFont(NONE, NONE, NONE, FN, FontMode::INTER_ONLY, false) == FN);
  check("FALLBACK_ONLY uses fallback",
        PickFont(P, F, PN, FN, FontMode::FALLBACK_ONLY, false) == F);
  check("FALLBACK_ONLY without fallback uses primary",
        PickFont(P, NONE, PN, FN, FontMode::FALLBACK_ONLY, false) == P);
  check("FALLBACK_ONLY without style fonts borrows fallback NORMAL",
        PickFont(NONE, NONE, PN, FN, FontMode::FALLBACK_ONLY, false) == FN);
  check("nothing loaded returns no font",
        PickFont(NONE, NONE, NONE, NONE, FontMode::SMART, false) == NONE);
  // Borrow-NORMAL branch in the default SMART mode, plus wide-text
  // preference: wide text borrows the fallback family first, since
  // that is the family likely to have the glyphs.
  check("SMART without style fonts borrows primary NORMAL",
        PickFont(NONE, NONE, PN, FN, FontMode::SMART, false) == PN);
  check("SMART without style fonts borrows fallback NORMAL if no primary",
        PickFont(NONE, NONE, NONE, FN, FontMode::SMART, false) == FN);
  check("SMART wide without style fonts borrows fallback NORMAL first",
        PickFont(NONE, NONE, PN, FN, FontMode::SMART, true) == FN);
  check("SMART wide without style fonts borrows primary NORMAL if no fallback",
        PickFont(NONE, NONE, PN, NONE, FontMode::SMART, true) == PN);
  check("FALLBACK_ONLY without style fonts borrows primary NORMAL if no fallback",
        PickFont(NONE, NONE, PN, NONE, FontMode::FALLBACK_ONLY, false) ==
            PN);
  // Language-locked modes are not overridden by wide text.
  check("INTER_ONLY ignores wide text",
        PickFont(P, F, PN, FN, FontMode::INTER_ONLY, true) == P);
  check("FALLBACK_ONLY ignores wide text",
        PickFont(P, F, PN, FN, FontMode::FALLBACK_ONLY, true) == F);
  check("INTER_ONLY wide borrow still prefers primary NORMAL",
        PickFont(NONE, NONE, PN, FN, FontMode::INTER_ONLY, true) == PN);
  check("FALLBACK_ONLY wide borrow still prefers fallback NORMAL",
        PickFont(NONE, NONE, PN, FN, FontMode::FALLBACK_ONLY, true) == FN);

  // AnyLoaded: a map full of failed (zero) entries is not "valid" —
  // this is the exact lie !fonts.empty() told in issue #7.
  {
    std::unordered_map<TextStyle, int> empty;
    std::unordered_map<TextStyle, int> allZero;
    allZero[TextStyle::NORMAL] = 0;
    allZero[TextStyle::SMALL] = 0;
    std::unordered_map<TextStyle, int> oneLoaded;
    oneLoaded[TextStyle::SMALL] = FN;
    check("AnyLoaded empty map is false", !AnyLoaded<int>(empty));
    check("AnyLoaded all-zero map is false", !AnyLoaded<int>(allZero));
    check("AnyLoaded one loaded entry is true", AnyLoaded<int>(oneLoaded));
    // The renderer validity OR, pinned so reverting IsValid to a
    // single-map emptiness check fails the suite.
    check("AnyFontLoaded both empty is false",
          !AnyFontLoaded<int>(empty, empty));
    check("AnyFontLoaded both all-zero is false",
          !AnyFontLoaded<int>(allZero, allZero));
    check("AnyFontLoaded primary-only loaded is true",
          AnyFontLoaded<int>(oneLoaded, allZero));
    check("AnyFontLoaded fallback-only loaded is true",
          AnyFontLoaded<int>(allZero, oneLoaded));
  }

  // FindFont/PickFontFromMaps glue: absent keys and zero values both
  // count as missing, probing must not insert entries, and the
  // style == NORMAL aliasing case behaves.
  {
    std::unordered_map<TextStyle, int> primaries, fallbacks;
    primaries[TextStyle::NORMAL] = PN;
    fallbacks[TextStyle::TITLE] = F;
    size_t before = primaries.size();
    check("FindFont absent key returns none and does not insert",
          FindFont<int>(primaries, TextStyle::H1) == NONE &&
              primaries.size() == before);
    primaries[TextStyle::SMALL] = 0;
    fallbacks[TextStyle::SMALL] = FN;
    check("zero-valued primary counts as missing, fallback wins",
          PickFontFromMaps<int>(primaries, fallbacks, TextStyle::SMALL,
                                FontMode::INTER_ONLY, false) == FN);
    primaries[TextStyle::NORMAL] = 0;
    check("NORMAL with both families missing returns none",
          PickFontFromMaps<int>(primaries, fallbacks, TextStyle::NORMAL,
                                FontMode::SMART, false) == NONE);
    primaries[TextStyle::NORMAL] = PN;
    size_t primBefore = primaries.size();
    size_t fallBefore = fallbacks.size();
    check("style with both families missing borrows primary NORMAL",
          PickFontFromMaps<int>(primaries, fallbacks, TextStyle::H2,
                                FontMode::SMART, false) == PN);
    check("PickFontFromMaps probing a missing style inserts nothing",
          primaries.size() == primBefore &&
              fallbacks.size() == fallBefore);
    fallbacks[TextStyle::NORMAL] = FN;
    primBefore = primaries.size();
    fallBefore = fallbacks.size();
    check("wide SMART borrow via maps prefers fallback NORMAL",
          PickFontFromMaps<int>(primaries, fallbacks, TextStyle::H2,
                                FontMode::SMART, true) == FN);
    check("wide PickFontFromMaps probing inserts nothing",
          primaries.size() == primBefore &&
              fallbacks.size() == fallBefore);
  }

  // HasWideChars: Cyrillic must stay with Inter (0xD0/0xD1 lead
  // bytes); only 0xE0-0xEF lead bytes trigger the fallback font.
  check("wide: nullptr is not wide", !HasWideChars(nullptr));
  check("wide: empty is not wide", !HasWideChars(""));
  check("wide: ascii is not wide", !HasWideChars("plain text"));
  check("wide: Cyrillic is not wide",
        !HasWideChars("\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82"));
  check("wide: CJK is wide", HasWideChars("\xE4\xB8\xAD\xE6\x96\x87"));
  check("wide: mixed ascii+CJK is wide",
        HasWideChars("abc\xE4\xB8\xAD" "def"));
  check("wide: lead byte 0xE0 is wide", HasWideChars("\xE0\x80\x80"));
  check("wide: lead byte 0xEF is wide", HasWideChars("\xEF\xBF\xBF"));
  check("wide: lead byte 0xF0 is not wide",
        !HasWideChars("\xF0\x90\x80\x80"));

  // ResolveFontPath policy with an injected existence predicate:
  // relative path wins when it exists (installs that already work),
  // base path is consulted only when fonts/ is not under the cwd.
  {
    existingPath = "fonts/Inter-Regular.ttf";
    check("path: existing relative wins over base",
          ResolveFontPath("ms0:/PSP/GAME/Reader/", "Inter-Regular.ttf",
                          &TestExists) == "fonts/Inter-Regular.ttf");
    existingPath = "ms0:/PSP/GAME/Reader/fonts/Inter-Regular.ttf";
    check("path: base with trailing slash used when relative missing",
          ResolveFontPath("ms0:/PSP/GAME/Reader/", "Inter-Regular.ttf",
                          &TestExists) == existingPath);
    check("path: base without trailing slash gets separator",
          ResolveFontPath("ms0:/PSP/GAME/Reader", "Inter-Regular.ttf",
                          &TestExists) == existingPath);
    existingPath = "C:\\games\\reader\\fonts/Inter-Regular.ttf";
    check("path: base ending in backslash gets no extra separator",
          ResolveFontPath("C:\\games\\reader\\", "Inter-Regular.ttf",
                          &TestExists) == existingPath);
    existingPath = "unrelated";
    check("path: empty base falls back to relative",
          ResolveFontPath("", "Inter-Regular.ttf", &TestExists) ==
              "fonts/Inter-Regular.ttf");
    check("path: missing candidate falls back to relative",
          ResolveFontPath("ms0:/PSP/GAME/Reader/", "Inter-Regular.ttf",
                          &TestExists) == "fonts/Inter-Regular.ttf");
    std::string longBase(300, 'a');
    longBase += '/';
    existingPath = longBase + "fonts/Inter-Regular.ttf";
    existingPath2 = "";
    check("path: overlong base rejected even if candidate exists",
          ResolveFontPath(longBase, "Inter-Regular.ttf", &TestExists) ==
              "fonts/Inter-Regular.ttf");
    // Both exist: relative must win (a base-first resolver fails here).
    existingPath = "fonts/Inter-Regular.ttf";
    existingPath2 = "ms0:/PSP/GAME/Reader/fonts/Inter-Regular.ttf";
    check("path: relative wins when both exist",
          ResolveFontPath("ms0:/PSP/GAME/Reader/", "Inter-Regular.ttf",
                          &TestExists) == "fonts/Inter-Regular.ttf");
    existingPath2 = "";
    // Cap boundary: 240 accepted, 241 rejected.
    std::string capBase(239, 'a');
    capBase += '/';
    existingPath = capBase + "fonts/Inter-Regular.ttf";
    check("path: base of exactly 240 accepted",
          ResolveFontPath(capBase, "Inter-Regular.ttf", &TestExists) ==
              existingPath);
    std::string overCapBase(240, 'a');
    overCapBase += '/';
    existingPath = overCapBase + "fonts/Inter-Regular.ttf";
    check("path: base of 241 rejected",
          ResolveFontPath(overCapBase, "Inter-Regular.ttf", &TestExists) ==
              "fonts/Inter-Regular.ttf");
  }

  // Cache-hash flag separation: dropping flags from the hash would
  // silently reuse regular textures/metrics for bold text.
  {
    uint64_t k0 = FontCacheHash("hello", TextStyle::NORMAL,
                                FontMode::SMART, 0);
    uint64_t k1 = FontCacheHash("hello", TextStyle::NORMAL,
                                FontMode::SMART, 1);
    uint64_t k2 = FontCacheHash("hello", TextStyle::NORMAL,
                                FontMode::SMART, 2);
    uint64_t k3 = FontCacheHash("hello", TextStyle::NORMAL,
                                FontMode::SMART, 3);
    check("cache hash distinct per flags",
          k0 != k1 && k0 != k2 && k0 != k3 && k1 != k2 && k1 != k3 &&
              k2 != k3);
    check("cache hash deterministic",
          FontCacheHash("hello", TextStyle::NORMAL, FontMode::SMART,
                        1) == k1);
    check("cache hash masks stray flag bits",
          FontCacheHash("hello", TextStyle::NORMAL, FontMode::SMART,
                        4) == k0 &&
              FontCacheHash("hello", TextStyle::NORMAL, FontMode::SMART,
                            255) == k3);
    check("cache hash differs by style and mode",
          FontCacheHash("hello", TextStyle::H1, FontMode::SMART, 0) !=
                  k0 &&
              FontCacheHash("hello", TextStyle::NORMAL,
                            FontMode::INTER_ONLY, 0) != k0);
  }

  // Synthetic style bits: flags OR onto the current style, other
  // bits (e.g. underline=4) preserved, stray bits masked.
  check("synthetic flags 0 leaves style unchanged",
        SyntheticStyleForFlags(0, 0) == 0 &&
            SyntheticStyleForFlags(0, 4) == 4);
  check("synthetic bold/italic/both bits",
        SyntheticStyleForFlags(1, 0) == 1 &&
            SyntheticStyleForFlags(2, 0) == 2 &&
            SyntheticStyleForFlags(3, 0) == 3);
  check("synthetic preserves existing bits and masks strays",
        SyntheticStyleForFlags(1, 4) == 5 &&
            SyntheticStyleForFlags(255, 4) == 7);

  // Variant pick: preferred family wins; cross-family only when
  // the preferred regular face is also missing.
  check("variant preferred present wins",
        PickVariantFont(22, 11, true, 1) == 22);
  check("variant preferred missing + regular usable -> none (synthetic)",
        PickVariantFont(0, 11, true, 1) == 0);
  check("variant preferred missing + regular missing -> other family",
        PickVariantFont(0, 11, false, 1) == 11);
  check("variant 0 never picks",
        PickVariantFont(22, 11, false, 0) == 0);

  // Variant file naming table.
  check("variant file names",
        VariantFileName(0, 1) == "Inter-Bold.ttf" &&
            VariantFileName(0, 2) == "Inter-Italic.ttf" &&
            VariantFileName(0, 3) == "Inter-BoldItalic.ttf" &&
            VariantFileName(1, 1) == "DroidSansFallback-Bold.ttf" &&
            VariantFileName(1, 2) == "DroidSansFallback-Italic.ttf" &&
            VariantFileName(1, 3) == "DroidSansFallback-BoldItalic.ttf");
}

// Issue #10: emphasis flags from semantic tags and inline style
// attributes, captured at each word's first character.
static void flagTests() {
  printf("--- emphasis flags (issue #10) ---\n");
  expectFlags("b/i/both tags",
              "<p>plain <b>bold</b> <i>ital</i> <b><i>both</i></b> "
              "end</p>",
              "plain:-|bold:B|ital:I|both:X|end:-|\\n:-");
  expectFlags("strong/em tags", "<p><strong>str</strong> <em>em</em></p>",
              "str:B|em:I|\\n:-");
  expectFlags("two-word strong keeps bold on second word",
              "<p><strong>Strong text</strong> and "
              "<em>emphasized text</em> end</p>",
              "Strong:B|text:B|and:-|emphasized:I|text:I|end:-|\\n:-");
  expectFlags("nested emphasis restores outer flag",
              "<p><b>bold <i>bi</i> again</b> plain</p>",
              "bold:B|bi:X|again:B|plain:-|\\n:-");
  expectFlags("unclosed emphasis resets at block boundary",
              "<b>bold para<p>regular</p>",
              "bold:B|para:B|\\n:-|regular:-|\\n:-");
  expectFlags("inline style weight/style on span",
              "<p><span style=\"font-weight:bold\">sb</span> "
              "<span style=\"font-style:italic\">si</span> plain</p>",
              "sb:B|si:I|plain:-|\\n:-");
  expectFlags("numeric font-weight >= 600 is bold, 400 is not",
              "<span style=\"font-weight:700\">n700</span> "
              "<span style=\"font-weight:400\">n400</span>",
              "n700:B|n400:-");
  expectFlags("self-closing b does not leak emphasis",
              "<p><b/>plain</p>", "plain:-|\\n:-");
  expectFlags("bold inside heading, reset after heading",
              "<h1><b>Head</b></h1><p>body</p>",
              "Head:B|\\n:-|body:-|\\n:-");
  expectFlags("style on block element scopes to its content",
              "<p style=\"font-weight:bold\">all bold</p><p>plain</p>",
              "all:B|bold:B|\\n:-|plain:-|\\n:-");
  expectFlags("mid-word emphasis start does not flag the word",
              "<p>wo<b>rd</b> rest</p>", "word:-|rest:-|\\n:-");

  // Style-attribute parsing matrix: values, boundaries, casings.
  expectFlags("weight 599 is not bold, 600 is",
              "<span style=\"font-weight:599\">w599</span> "
              "<span style=\"font-weight:600\">w600</span>",
              "w599:-|w600:B");
  expectFlags("weight with leading zeros",
              "<span style=\"font-weight:0600\">wz</span>", "wz:B");
  expectFlags("oblique and oblique angle are italic",
              "<span style=\"font-style:oblique\">ob</span> "
              "<span style=\"font-style:oblique 10deg\">oa</span>",
              "ob:I|oa:I");
  expectFlags("bolder is bold",
              "<span style=\"font-weight:bolder\">bo</span>", "bo:B");
  expectFlags("single-quoted style value",
              "<span style='font-weight:bold'>sq</span>", "sq:B");
  expectFlags("spaces around = and colon",
              "<span style = \"font-weight : bold\">sp</span>", "sp:B");
  expectFlags("uppercase STYLE/property/value and <B>/<EM> tags",
              "<SPAN STYLE=\"FONT-WEIGHT:BOLD\">up</SPAN> "
              "<B>ub</B> <EM>ue</EM>",
              "up:B|ub:B|ue:I");
  expectFlags("both properties in one attribute give both flags",
              "<span style=\"font-weight:bold;font-style:italic\">bo"
              "</span>",
              "bo:X");
  expectFlags("other properties interleaved",
              "<span style=\"color:red;font-weight:700;margin:0\">"
              "il</span>",
              "il:B");
  expectFlags("other attributes before style",
              "<span class=\"c\" id=\"i\" style=\"font-weight:bold\">"
              "oa</span>",
              "oa:B");
  expectFlags("duplicate style attributes: first wins",
              "<span style=\"font-weight:bold\" "
              "style=\"font-weight:normal\">du</span>",
              "du:B");
  expectFlags("data-style attribute does not count as style",
              "<span data-style=\"font-weight:bold\">ds</span> plain",
              "ds:-|plain:-");
  expectFlags("unrelated style declarations set no flags",
              "<span style=\"color:red;margin:0\">un</span>", "un:-");
  expectFlags("unquoted style value",
              "<span style=font-weight:bold>uq</span>", "uq:B");
  expectFlags("newline after semicolon before property",
              "<span style=\"color:red;\nfont-weight:bold\">nl1</span>",
              "nl1:B");
  expectFlags("newline after colon before value",
              "<span style=\"font-weight:\nbold\">nl2</span>", "nl2:B");
  expectFlags("newline after keyword and CRLF before property",
              "<span style=\"font-weight:bold\n\">nl3</span> "
              "<span style=\"color:red;\r\nfont-style:italic\">nl4"
              "</span>",
              "nl3:B|nl4:I");
  expectFlags("keyword prefix without delimiter is not bold",
              "<span style=\"font-weight:boldish\">bi</span>", "bi:-");
  expectFlags("italicx is not italic",
              "<span style=\"font-style:italicx\">ix</span>", "ix:-");
  expectFlags("600px is not a numeric weight",
              "<span style=\"font-weight:600px\">px</span>", "px:-");
  expectFlags("embedded xfont-weight is not a property boundary",
              "<span style=\"xfont-weight:bold\">xf</span>", "xf:-");
  expectFlags("huge numeric weight saturates to bold",
              "<span style=\"font-weight:99999999999999999999\">hu"
              "</span>",
              "hu:B");
  expectFlags("quoted > in earlier attribute does not hide style",
              "<span title=\"a>b\" style=\"font-weight:bold\">x</span>",
              "x:B");
  expectFlags("stray quote before > does not hang (regression)",
              "<p><span \"a>b\" style=\"font-weight:bold\">x</span> "
              "y</p>",
              "x:-|y:-|\\n:-");

  // Span/stack semantics: nesting identity, normal-clears, stray
  // closes, crossed tags, self-closing forms.
  expectFlags("plain inner span does not cancel styled outer span",
              "<span style=\"font-weight:bold\">a <span>b</span> c"
              "</span> d",
              "a:B|b:B|c:B|d:-");
  expectFlags("nested styled spans with different properties",
              "<span style=\"font-weight:bold\">a "
              "<span style=\"font-style:italic\">b</span> c</span> d",
              "a:B|b:X|c:B|d:-");
  expectFlags("same-flag nested styled spans count depth",
              "<span style=\"font-weight:bold\">a "
              "<span style=\"font-weight:bold\">b</span> c</span> d",
              "a:B|b:B|c:B|d:-");
  expectFlags("explicit normal cancels inherited emphasis",
              "<span style=\"font-weight:bold\">a "
              "<span style=\"font-weight:normal\">b</span> c</span>",
              "a:B|b:-|c:B");
  expectFlags("font-style normal cancels inherited italic",
              "<i>a <span style=\"font-style:normal\">b</span> c</i>",
              "a:I|b:-|c:I");
  expectFlags("normal on semantic tag overrides its own emphasis",
              "<b style=\"font-weight:normal\">x</b> y", "x:-|y:-");
  expectFlags("semantic plus style on same element combines",
              "<b style=\"font-style:italic\">x</b> y", "x:X|y:-");
  expectFlags("crossed tags pop through the matching open",
              "<b><i>x</b> y </i> z", "x:X|y:-|z:-");
  expectFlags("stray closes are no-ops",
              "</b>plain <i>x</i></i> y", "plain:-|x:I|y:-");
  expectFlags("end-mid-word close still flags the whole word",
              "<p><b>bo</b>ld rest</p>", "bold:B|rest:-|\\n:-");
  expectFlags("glued word after close keeps start flags",
              "<b>bold</b>word rest", "boldword:B|rest:-");
  expectFlags("emphasis persists across br",
              "<b>bold<br>still</b> plain", "bold:B|\\n:-|still:B|plain:-");
  expectFlags("unclosed emphasis at EOF", "<b>bold", "bold:B");
  expectFlags("heading open resets inherited emphasis",
              "<b>bold<h1>Head</h1>plain",
              "bold:B|\\n:-|Head:-|\\n:-|plain:-");
  expectFlags("stray block close resets emphasis",
              "<b>bold</p>plain", "bold:B|\\n:-|plain:-");
  expectFlags("self-closing emphasis tags do not leak",
              "<i/>a <em/>b <strong/>c "
              "<span style=\"font-weight:bold\"/>d",
              "a:-|b:-|c:-|d:-");
  expectFlags("CJK words inside emphasis are flagged",
              "<b>\xE4\xB8\xAD\xE6\x96\x87</b> plain",
              "\xE4\xB8\xAD:B|\xE6\x96\x87:B|plain:-");
  {
    // 16 nested styled spans: all tracked. A 17th styled element
    // inside still inherits; after it closes the outer flag holds.
    std::string html, closes;
    for (int i = 0; i < 16; i++)
      html += "<span style=\"font-weight:bold\">";
    html += "<span style=\"font-style:italic\">x</span> y";
    for (int i = 0; i < 16; i++)
      html += "</span>";
    html += " z";
    expectFlags("16 nested styled spans plus inner italic span",
                html.c_str(), "x:X|y:B|z:-");
  }
  {
    // 100 nested <b>: stack cap keeps flags sane, closes drain it.
    std::string html;
    for (int i = 0; i < 100; i++)
      html += "<b>";
    html += "x";
    for (int i = 0; i < 100; i++)
      html += "</b>";
    html += " y";
    expectFlags("100 nested b tags", html.c_str(), "x:B|y:-");
  }
}

// --- Segment builder (shared line_segments.h, issue #10) ---
struct TestSeg {
  int start;
  int len;
  int width;
  unsigned char flags;
};

struct SegCase {
  const char *words[20];
  int lens[20];
  unsigned char flags[20];
  int widths[20];
  int spaces[4];
  int n;
  int cap;
  bool nullFlags;
};

static SegCase MakeSegCase(const char *const *words,
                           const unsigned char *flags, const int *widths,
                           int n, int spaceAll, int cap,
                           bool nullFlags = false) {
  SegCase c = {};
  c.n = n;
  c.cap = cap;
  c.nullFlags = nullFlags;
  for (int f = 0; f < 4; f++)
    c.spaces[f] = spaceAll;
  for (int i = 0; i < n; i++) {
    c.words[i] = words[i];
    c.lens[i] = (int)strlen(words[i]);
    c.flags[i] = flags ? flags[i] : 0;
    c.widths[i] = widths ? widths[i] : 0;
  }
  return c;
}

static void RunSegCase(const char *name, const SegCase &c,
                       const char *wantText, const char *wantSegs) {
  TestSeg segs[8];
  char text[256];
  int flatSpaces[24] = {};
  for (int f = 0; f < 4; f++)
    flatSpaces[f] = c.spaces[f]; // NORMAL row (all styles NORMAL here)
  TextStyle styles[20];
  for (int i = 0; i < c.n; i++)
    styles[i] = TextStyle::NORMAL;
  int outLen = -1;
  int segCount = BuildLineSegments(
      c.words, c.lens, styles, c.nullFlags ? nullptr : c.flags, c.widths,
      flatSpaces, 0, c.n, text, c.cap ? c.cap : 256, segs, 8, &outLen);
  std::string gotText(text, outLen);
  std::string gotSegs;
  int tilePos = 0;
  bool tiles = true;
  for (int i = 0; i < segCount; i++) {
    if (segs[i].start != tilePos)
      tiles = false;
    tilePos += segs[i].len;
    char buf[64];
    snprintf(buf, sizeof(buf), "%d,%d,%d,%d;", segs[i].start, segs[i].len,
             (int)segs[i].flags, segs[i].width);
    gotSegs += buf;
  }
  if (tilePos != outLen)
    tiles = false;
  if (tiles && gotText == wantText && gotSegs == wantSegs) {
    passes++;
    printf("PASS %s\n", name);
  } else {
    failures++;
    printf("FAIL %s\n  got:  text=%s segs=%s tiles=%d\n  want: text=%s "
           "segs=%s\n",
           name, gotText.c_str(), gotSegs.c_str(), (int)tiles, wantText,
           wantSegs);
  }
}

static void segmentTests() {
  printf("--- line segment builder (shared line_segments.h) ---\n");
  {
    const char *w[] = {"a", "b", "c", "d"};
    unsigned char f[] = {0, 1, 1, 0};
    int wd[] = {10, 10, 10, 10};
    RunSegCase("mixed run tiles text with boundary before space",
               MakeSegCase(w, f, wd, 4, 5, 0), "a b c d",
               "0,1,0,10;1,4,1,30;5,2,0,15;");
  }
  {
    const char *w[] = {"Bold", "x", "plain"};
    unsigned char f[] = {1, 1, 0};
    int wd[] = {40, 10, 50};
    RunSegCase("first-word flagged line",
               MakeSegCase(w, f, wd, 3, 5, 0), "Bold x plain",
               "0,6,1,55;6,6,0,55;");
  }
  {
    const char *w[] = {"a", "b"};
    unsigned char f[] = {1, 1};
    int wd[] = {10, 10};
    RunSegCase("uniform flagged line is one segment",
               MakeSegCase(w, f, wd, 2, 5, 0), "a b", "0,3,1,25;");
  }
  {
    const char *w[] = {"a", "b", "c", "d", "e", "f", "g", "h", "i", "j",
                       "k", "l", "m", "n", "o", "p", "q", "r", "s", "t"};
    unsigned char f[20];
    int wd[20];
    for (int i = 0; i < 20; i++) {
      f[i] = (unsigned char)(i % 2);
      wd[i] = 10;
    }
    RunSegCase("overflow beyond 8 segments merges into last",
               MakeSegCase(w, f, wd, 20, 5, 0),
               "a b c d e f g h i j k l m n o p q r s t",
               "0,1,0,10;1,2,1,15;3,2,0,15;5,2,1,15;7,2,0,15;9,2,1,15;"
               "11,2,0,15;13,26,1,195;");
  }
  {
    const char *w[] = {"aaaa", "bbbb", "cccc"};
    unsigned char f[] = {0, 1, 1};
    int wd[] = {10, 10, 10};
    RunSegCase("truncation at line cap tiles truncated text",
               MakeSegCase(w, f, wd, 3, 5, 10), "aaaa", "0,4,0,10;");
  }
  {
    const char *w[] = {"aa", "bb", "cc"};
    unsigned char f[] = {0, 1, 1};
    int wd[] = {20, 20, 20};
    RunSegCase("boundary just inside the cap",
               MakeSegCase(w, f, wd, 3, 5, 10), "aa bb cc",
               "0,2,0,20;2,6,1,50;");
  }
  {
    RunSegCase("empty range", MakeSegCase(nullptr, nullptr, nullptr, 0, 5, 0),
               "", "");
  }
  {
    const char *w[] = {"a", "b"};
    int wd[] = {10, 10};
    RunSegCase("nullptr flags array yields one plain segment",
               MakeSegCase(w, nullptr, wd, 2, 5, 0, true), "a b",
               "0,3,0,25;");
  }
}

int main(int argc, char **argv) {
  DebugLogger::Init();

  // --- 1. Self-closing tags (the original patch) ---
  expect("self-closing script doesn't swallow chapter",
         "<script src=\"x.js\"/><p>visible</p>", "visible|\\n");
  expect("quote-aware '>' inside attribute",
         "<a title=\"a > b\" href=\"x\">link</a>", "link");
  expect("li breaks lines", "<ul><li>one</li><li>two</li></ul>",
         "one|\\n|two|\\n");

  // --- 2. Lenient recovery for malformed markup ---
  expect("unterminated quote recovers tail",
         "<p>good</p><a title=\"unclosed>text more words here</a>",
         "good|\\n|text|more|words|here");
  expect("unterminated tag, no '>' at all", "<p>a</p><img src=\"x", "a|\\n");
  expect("unterminated comment stops cleanly", "A<!-- never closed", "A");
  expect("unterminated script stops cleanly", "<p>x</p><script>var x=1;",
         "x|\\n");
  expect("unterminated </script at EOF stops cleanly",
         "<p>x</p><script>a</", "x|\\n");
  expect("closing tag with unterminated quote recovers (skipElem)",
         "<p>x</p><script>a</script \">after", "x|\\n|after");
  expect("unterminated CDATA stops cleanly", "A<![CDATA[ never closed", "A");
  expect("unterminated declaration stops cleanly",
         "A<!DOCTYPE html lang=\"en", "A");
  expect("recovered script with '/' in quote still skips",
         "<p>a</p><script src=\"foo/>var x=1;</script>after",
         "a|\\n|after");
  // Settled policy: a quote that spans a '>' makes the span part of the
  // attribute value, exactly like the HTML5 tokenizer; the loss is
  // bounded to one tag span and the pattern is logged.
  expect("quote spanning '>' swallows prose (HTML5-accurate, logged)",
         "<a href=\"x>foo <i>y</i> \">text</a>", "text");

  // --- 3. Newline-run contract with the layout (blank lines) ---
  expect("<br><br> emits two newline words", "para one<br/><br/>para two",
         "para|one|\\n|\\n|para|two");
  expect("</br> treated as <br>", "one</br>two", "one|\\n|two");
  expect("single block boundary is one newline", "<p>a</p><p>b</p>",
         "a|\\n|b|\\n");

  // --- 4. Skipping elements; word boundaries around skips ---
  expect("title skipped",
         "<head><title>Chapter 3: The Beginning</title></head><p>Body "
         "text</p>",
         "Body|text|\\n");
  expect("self-closing title harmless", "<title/><p>Body</p>", "Body|\\n");
  expect("title mixed case skipped", "<TITLE>Leak</TITLE><p>ok</p>",
         "ok|\\n");
  // A missing </title> must resume at the next tag instead of eating
  // the chapter body (titles never contain other tags).
  expect("unclosed title resumes at next tag",
         "<html><head><title>Broken</head><body><p>text</p></body></html>",
         "text|\\n");
  expect("no glue around script", "before<script>var x=1;</script>after",
         "before|after");
  expect("no glue around style", "a<style>p{}</style>b", "a|b");
  expect("comment breaks words", "<p>foo<!-- c -->bar</p>", "foo|bar|\\n");
  expect("incorrectly-closed comment (--!>) breaks words",
         "a<!-- x --!>b<p>c</p>", "a|b|\\n|c|\\n");
  expect("CDATA breaks words", "foo<![CDATA[x]]>bar", "foo|bar");
  expect("declaration breaks words", "foo<?xml v?>bar", "foo|bar");
  expect("quoted '>' in DOCTYPE skipped",
         "<!DOCTYPE html PUBLIC \"a>b\"><p>Body</p>", "Body|\\n");
  expect("closing tag with quoted '>' skipped cleanly",
         "<p>x</p><script>a</script b=\"c>d\">after", "x|\\n|after");
  expect("abrupt comment close '<!-->'", "<p>a</p><!--><p>b</p>",
         "a|\\n|b|\\n");
  expect("abrupt comment close '<!--->", "<p>a</p><!---><p>b</p>",
         "a|\\n|b|\\n");
  expect("abrupt comment close mid-word", "foo<!-->bar", "foo|bar");
  expect("td cells are separate words",
         "<table><tr><td>cell1</td><td>cell2</td></tr></table>",
         "cell1|\\n|cell2|\\n");

  // --- 5. Heading style lifecycle ---
  expectWordStyle("h1 styled", "<h1>Big</h1>", "Big", TextStyle::H1);
  expectWordStyle("h2 text styled", "<h2>Title Here</h2>after", "Title",
                  TextStyle::H2);
  expectWordStyle("text after </h2> back to normal", "<h2>T</h2>after",
                  "after", TextStyle::NORMAL);
  expectWordStyle("self-closing h3 keeps style", "<h3/>after", "after",
                  TextStyle::NORMAL);
  // Simplified model: any block boundary (open or stray close)
  // auto-closes an unclosed heading.
  expectWordStyle("heading auto-closed at block open", "<h1>Title<p>para",
                  "Title", TextStyle::H1);
  expectWordStyle("block after unclosed heading is normal", "<h1>Title<p>para",
                  "para", TextStyle::NORMAL);
  expectWordStyle("heading auto-closed at stray </p>", "<h1>T</p>rest",
                  "T", TextStyle::H1);
  expectWordStyle("block after stray </p> is normal", "<h1>T</p>rest",
                  "rest", TextStyle::NORMAL);

  // --- 6. Layout-side blank-line rules (the shared logic) ---
  layoutTests();

  // --- 7. Diagnostics logs for malformed markup ---
  expectLogFires("quote spanning '>' logs the pattern",
                 "<a href=\"x>foo <i>y</i> \">text</a>",
                 "Attribute value spans a '>'");
  expectLogFires("valid '>' in attribute logs the same pattern",
                 "<a title=\"a > b\" href=\"x\">link</a>",
                 "Attribute value spans a '>'");
  expectLogFires("truly unterminated tag logs the skip",
                 "<p>a</p><img src=\"x", "Unterminated tag");
  expectLogFires("unterminated comment logs the skip",
                 "A<!-- never closed", "Unterminated comment");
  expectLogFires("skipElem closing-quote recovery logs",
                 "<p>x</p><script>a</script \">after",
                 "recovering at the first '>'");

  // --- 8. Integration sanity ---
  expect("realistic chapter",
         "<?xml version=\"1.0\"?><!DOCTYPE html>"
         "<html><head><title>Ch 1</title><style>p{}</style></head>"
         "<body><h1>One</h1><p>First para.</p><!-- note --><p>Second</p>"
         "<script>if(1)</script><p>End.</p></body></html>",
         "One|\\n|First|para.|\\n|Second|\\n|End.|\\n");
  expect("CJK char is standalone word", "ab\xE4\xB8\xAD" "cd",
         "ab|\xE4\xB8\xAD|cd");

  // --- 9. Font selection fallback (issue #7) ---
  fontSelectionTests();

  // --- 10. Emphasis flags (issue #10) ---
  flagTests();

  // --- 11. Line segment builder (issue #10) ---
  segmentTests();

  printf("\n%d passed, %d failed\n", passes, failures);

  bool doFuzz = argc > 1 && strcmp(argv[1], "--fuzz") == 0;
  if (doFuzz)
    fuzz(argc > 2 ? atoi(argv[2]) : 20000);

  return failures == 0 ? 0 : 1;
}
