#include "epub/epub_package.h"
#include "epub_reader.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

int failures = 0;

void Check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::cerr << "FAIL: " << message << "\n";
  }
}

void TestInternalPaths() {
  std::string normalized;
  Check(epub::NormalizeInternalPath("OPS/./chapter/../text.xhtml",
                                   &normalized),
        "normal path should normalize");
  Check(normalized == "OPS/text.xhtml", "dot segments should be removed");
  Check(!epub::NormalizeInternalPath("../outside.xhtml", &normalized),
        "parent traversal should be rejected");
  Check(!epub::NormalizeInternalPath("OPS/%2e%2e/outside.xhtml", &normalized),
        "encoded parent traversal should be rejected");
  Check(!epub::NormalizeInternalPath("/absolute.xhtml", &normalized),
        "absolute archive paths should be rejected");
  Check(!epub::NormalizeInternalPath("http://example.test/book.xhtml",
                                     &normalized),
        "external schemes should be rejected");

  epub::ResolvedHref resolved;
  Check(epub::ResolveHref("OPS/text/chapter.xhtml",
                          "../images/cover.jpg?cache=1#front", &resolved),
        "relative href should resolve");
  Check(resolved.path == "OPS/images/cover.jpg",
        "relative href should use the containing item's directory");
  Check(resolved.fragment == "front", "href fragment should be retained");
  Check(epub::ResolveHref("OPS/text/chapter.xhtml", "#same", &resolved),
        "fragment-only href should resolve");
  Check(resolved.path == "OPS/text/chapter.xhtml" &&
            resolved.fragment == "same",
        "fragment-only href should retain its base path");
}

void TestFixture(const std::string &path) {
  std::ifstream input(path.c_str());
  if (!input.good())
    return;

  EpubReader reader;
  Check(reader.Open(path.c_str()), "fixture should open: " + path);
  if (reader.GetMetadata().spine.empty())
    return;

  const EpubMetadata &metadata = reader.GetMetadata();
  Check(metadata.title[0] != '\0', "title fallback should be populated");
  Check(metadata.author[0] != '\0', "author fallback should be populated");
  Check(metadata.language[0] != '\0', "language fallback should be populated");

  size_t chapterSize = 0;
  const bool queryResult = reader.ReadChapter(0, nullptr, 0, &chapterSize);
  if (chapterSize > 0)
    Check(!queryResult, "chapter query without a buffer should not extract");
  std::vector<unsigned char> chapterData(chapterSize);
  if (chapterSize > 0) {
    size_t reported = 0;
    Check(!reader.ReadChapter(0, chapterData.data(), chapterSize - 1,
                             &reported) &&
              reported == chapterSize,
          "short chapter buffer should fail without partial extraction");
    Check(reader.ReadChapter(0, chapterData.data(), chapterData.size(),
                             &reported) &&
              reported == chapterSize,
          "bounded chapter extraction should succeed");
  }

  unsigned char *legacyChapter = reader.LoadChapter(0);
  Check(legacyChapter != nullptr,
        "legacy chapter adapter should remain usable: " + path);
  free(legacyChapter);

  unsigned char marker = 0;
  size_t entrySize = 0;
  Check(!reader.ReadEntry("../escape", &marker, sizeof(marker), &entrySize),
        "reader should reject unsafe entry paths");

  if (!metadata.coverPath.empty()) {
    size_t coverSize = 0;
    Check(!reader.ReadCover(nullptr, 0, &coverSize) && coverSize > 0,
          "cover size query should be bounded");
    std::vector<unsigned char> cover(coverSize);
    size_t reported = 0;
    Check(reader.ReadCover(cover.data(), cover.size(), &reported) &&
              reported == coverSize,
          "bounded cover extraction should succeed");
    unsigned char *legacyCover = reader.LoadCover(&reported);
    Check(legacyCover != nullptr && reported == coverSize,
          "legacy cover adapter should remain usable");
    free(legacyCover);
  }
}

} // namespace

int main(int argc, char **argv) {
  TestInternalPaths();
  for (int i = 1; i < argc; ++i)
    TestFixture(argv[i]);
  if (argc == 1) {
    TestFixture("books/old-epub-without-images.epub");
    TestFixture("books/epub3-with-images.epub");
    TestFixture("books/中文测试.epub");
  }
  if (failures != 0)
    std::cerr << failures << " EPUB foundation checks failed\n";
  return failures == 0 ? 0 : 1;
}
