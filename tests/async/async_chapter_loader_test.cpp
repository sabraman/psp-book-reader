#include "async_chapter_loader.h"
#include "epub_reader.h"
#include "layout_engine.h"
#include "threading_utils.h"

#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

class TestMeasurer : public layout::TextMeasurer {
public:
  int Measure(const std::string &text,
              const document::TextStyle &style) const override {
    int scale = std::max(50, style.fontScalePercent);
    int width = static_cast<int>(text.size()) * 8 * scale / 100;
    return std::max(1, width);
  }

  int LineHeight(const document::TextStyle &style) const override {
    int scale = std::max(50, style.fontScalePercent);
    int height = static_cast<int>(16 * scale / 100 * style.lineHeight);
    return std::max(1, height);
  }
};

void Expect(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << "\n";
    std::exit(1);
  }
}

void TestAsyncChapterPipeline(const char *epubPath) {
  std::cout << "Testing AsyncChapterPipeline with " << epubPath << "...\n";

  EpubReader reader;
  Expect(reader.Open(epubPath), "EpubReader::Open should succeed");
  const EpubMetadata &meta = reader.GetMetadata();
  Expect(!meta.spine.empty(), "Book should have at least 1 chapter in spine");

  TestMeasurer measurer;
  async::AsyncChapterLoader loader;
  loader.Init(&reader, &measurer);
  loader.SetTotalChapters(static_cast<int>(meta.spine.size()));

  layout::Config config;
  config.viewportWidth = 480;
  config.viewportHeight = 272;
  config.marginPx = 24;
  config.fontScale = 1.0f;
  loader.SetConfig(config);

  Expect(loader.Start(), "Loader worker thread should start");
  Expect(loader.IsRunning(), "Loader should report running");

  // Step 1: Request Chapter 0
  loader.RequestChapter(0, 0);

  // Poll with timeout for Page 0 to be ready
  int waitedMs = 0;
  while (!loader.IsPage0Ready(0) && waitedMs < 3000) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    waitedMs += 5;
  }
  Expect(loader.IsPage0Ready(0), "Chapter 0 Page 0 should be ready within timeout");
  std::cout << "  Chapter 0 Page 0 ready in " << waitedMs << " ms\n";

  layout::Page page0;
  Expect(loader.GetPage(0, 0, &page0), "GetPage(0, 0) should return valid page");
  Expect(!page0.lines.empty(), "Page 0 should have rendered lines");
  std::size_t pageCount = loader.GetPageCount(0);
  Expect(pageCount >= 1, "Page count should be at least 1");

  // Step 2: Test automatic pre-fetching of Chapter + 1
  if (meta.spine.size() > 1) {
    std::cout << "  Waiting for prefetch of Chapter 1...\n";
    waitedMs = 0;
    while (!loader.IsPage0Ready(1) && waitedMs < 3000) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      waitedMs += 5;
    }
    Expect(loader.IsPage0Ready(1), "Chapter 1 should be automatically pre-fetched");
    std::cout << "  Chapter 1 pre-fetched and page 0 ready in " << waitedMs << " ms\n";

    // Immediate chapter turn: turning to chapter 1 is INSTANTANEOUS!
    loader.RequestChapter(1, 0);
    Expect(loader.IsPage0Ready(1), "Chapter 1 should already be ready with 0 wait time");
    layout::Page ch1Page0;
    Expect(loader.GetPage(1, 0, &ch1Page0), "GetPage(1, 0) should succeed immediately");
    Expect(!ch1Page0.lines.empty(), "Chapter 1 Page 0 lines should be present");
  }

  // Step 3: Test Layout Invalidation / Reflow
  std::cout << "  Testing layout invalidation / reflow...\n";
  config.fontScale = 1.5f;
  config.marginPx = 10;
  loader.InvalidateLayout(config, 0);

  waitedMs = 0;
  while (!loader.IsPage0Ready(loader.GetActiveChapterIndex()) && waitedMs < 3000) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    waitedMs += 5;
  }
  Expect(loader.IsPage0Ready(loader.GetActiveChapterIndex()), "Active chapter should reflow and have page 0 ready");
  std::cout << "  Reflow complete in " << waitedMs << " ms\n";

  // Step 4: Stop loader cleanly
  loader.Stop();
  Expect(!loader.IsRunning(), "Loader should stop running");
  reader.Close();

  std::cout << "AsyncChapterPipeline test passed!\n";
}

} // namespace

int main(int argc, char *argv[]) {
  const char *epubPath = "books/old-epub-without-images.epub";
  if (argc > 1) {
    epubPath = argv[1];
  }
  TestAsyncChapterPipeline(epubPath);
  return 0;
}
