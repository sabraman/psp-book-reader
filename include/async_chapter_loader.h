#pragma once

#include "css_parser.h"
#include "document_model.h"
#include "epub_reader.h"
#include "html_text_extractor.h"
#include "layout_engine.h"
#include "threading_utils.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace async {

enum class ChapterState {
  IDLE,
  EXTRACTING,       // Unzipping & running XHTML / CSS parser
  LAYOUT_PAGE0,     // Page 0 ready for immediate zero-frame display!
  LAYOUT_COMPUTING, // Layout continuing in background
  COMPLETE,         // All pages computed
  ERROR_FAILED      // Extraction or parsing failed
};

struct ChapterCacheEntry {
  int chapterIndex = -1;
  std::string chapterPath;
  document::Document document;
  css::Parser stylesheet;
  layout::IncrementalLayout layout;

  std::atomic<bool> extracted{false};
  std::atomic<bool> page0Ready{false};
  std::atomic<bool> complete{false};
  std::atomic<bool> hasError{false};
  std::string errorMessage;

  uint32_t targetVisibleOffset = 0;
  uint32_t layoutVersion = 0;

  mutable pspepub::RecursiveMutex mutex;
  std::vector<layout::Page> publishedPages;
  std::vector<int> pageLineStarts;
  std::vector<int> pageAnchors;

  ChapterCacheEntry(int index) : chapterIndex(index) {}
};

class AsyncChapterLoader {
public:
  AsyncChapterLoader();
  ~AsyncChapterLoader();

  // Non-copyable
  AsyncChapterLoader(const AsyncChapterLoader &) = delete;
  AsyncChapterLoader &operator=(const AsyncChapterLoader &) = delete;

  // Initialize with the active EPUB reader and text measurer.
  void Init(EpubReader *reader, const layout::TextMeasurer *measurer);

  // Start background worker thread.
  bool Start();

  // Signal worker thread to stop and wait for it to join.
  void Stop();

  // High-priority request for the active chapter (called when opening a book or turning chapters).
  // Automatically triggers pre-fetching of chapter + 1 and chapter - 1.
  void RequestChapter(int chapterIndex, uint32_t targetVisibleOffset = 0);

  // Low-priority pre-fetch request for an adjacent chapter.
  void PrefetchChapter(int chapterIndex);

  // Invalidate layouts (e.g. font scale change, screen rotation, margins, spacing).
  // High-priority reflow is triggered for active chapter; cached chapters are reflowed.
  void InvalidateLayout(const layout::Config &newConfig, uint32_t currentOffset = 0);

  // Clear all cached chapters and reset state (e.g., when closing book).
  void Clear();

  // --- Thread-Safe UI Query Methods (Non-blocking) ---

  // Check if at least page 0 is ready for display (lock-free atomic check).
  bool IsPage0Ready(int chapterIndex) const;

  // Check if full layout is complete (lock-free atomic check).
  bool IsLayoutComplete(int chapterIndex) const;

  // Check if chapter encountered an error.
  bool HasError(int chapterIndex) const;

  // Get current state of chapter.
  ChapterState GetChapterState(int chapterIndex) const;

  // Get the number of currently laid out pages for a chapter.
  std::size_t GetPageCount(int chapterIndex) const;

  // Thread-safely fetch a copy of a page. Returns true if valid page was copied.
  bool GetPage(int chapterIndex, std::size_t pageIndex, layout::Page *outPage) const;

  // Get active chapter cache entry (shared_ptr) to inspect status or read published pages.
  std::shared_ptr<ChapterCacheEntry> GetChapter(int chapterIndex) const;

  // Find the page index containing a visible document offset.
  std::size_t GetPageForOffset(int chapterIndex, uint32_t offset) const;

  // Get legacy line/anchor mapping if needed.
  bool GetLegacyPageStarts(int chapterIndex, std::vector<int> *outLineStarts,
                           std::vector<int> *outAnchors) const;

  // Get current active chapter index.
  int GetActiveChapterIndex() const {
    return activeChapter_.load(std::memory_order_relaxed);
  }

  // Set total chapters in the book (spine size).
  void SetTotalChapters(int total) {
    totalChapters_.store(total, std::memory_order_relaxed);
  }

  // Check if worker thread is actively running.
  bool IsRunning() const { return running_.load(std::memory_order_acquire); }

  // Set layout configuration.
  void SetConfig(const layout::Config &config);

private:
  static int WorkerThreadEntry(void *data);
  void WorkerLoop();

  // Extraction & Layout steps performed on background thread.
  bool ExtractChapterOnWorker(ChapterCacheEntry *entry);
  bool StepLayoutOnWorker(ChapterCacheEntry *entry, std::size_t stepBudget);

  // Helpers
  std::shared_ptr<ChapterCacheEntry> GetOrCreateEntry(int chapterIndex);
  std::shared_ptr<ChapterCacheEntry> FindEntry(int chapterIndex) const;
  void PruneCache(int keepActive);
  void PublishPagesUnderLock(ChapterCacheEntry *entry);

  EpubReader *reader_;
  const layout::TextMeasurer *measurer_;
  HtmlTextExtractor extractor_;

  layout::Config config_;
  uint32_t layoutVersion_;

  mutable pspepub::RecursiveMutex stateMutex_;
  pspepub::CondVar workCond_;
  pspepub::Thread workerThread_;

  std::atomic<bool> running_{false};
  std::atomic<bool> stopRequested_{false};
  std::atomic<int> activeChapter_{-1};
  std::atomic<uint32_t> activeTargetOffset_{0};
  std::atomic<int> totalChapters_{0};

  // Cache: chapter index -> ChapterCacheEntry
  // Bounded to 4 chapters for PSP memory safety (active, active+1, active-1, +1 spare)
  static const std::size_t kMaxCachedChapters = 4;
  std::unordered_map<int, std::shared_ptr<ChapterCacheEntry>> cache_;
};

} // namespace async
