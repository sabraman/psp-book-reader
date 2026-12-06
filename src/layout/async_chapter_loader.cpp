#include "async_chapter_loader.h"
#include "app_paths.h"
#include "debug_logger.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

namespace async {

namespace {

std::string ArchiveParentPath(const std::string &path) {
  const std::size_t slash = path.find_last_of('/');
  return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

std::string LowerAscii(std::string value) {
  for (std::size_t i = 0; i < value.size(); ++i)
    value[i] = static_cast<char>(
        std::tolower(static_cast<unsigned char>(value[i])));
  return value;
}

std::string HtmlTagAttribute(const std::string &tag, const char *name) {
  if (!name || !*name)
    return std::string();
  const std::string lowered = LowerAscii(tag);
  const std::string wanted = LowerAscii(name);
  std::size_t position = 0;
  while ((position = lowered.find(wanted, position)) != std::string::npos) {
    const bool validStart =
        position == 0 || !(std::isalnum(static_cast<unsigned char>(
                               lowered[position - 1])) ||
                           lowered[position - 1] == '-' ||
                           lowered[position - 1] == '_');
    const std::size_t afterName = position + wanted.size();
    const bool validEnd =
        afterName >= lowered.size() ||
        !(std::isalnum(static_cast<unsigned char>(lowered[afterName])) ||
          lowered[afterName] == '-' || lowered[afterName] == '_');
    if (!validStart || !validEnd) {
      position = afterName;
      continue;
    }
    std::size_t cursor = afterName;
    while (cursor < tag.size() &&
           std::isspace(static_cast<unsigned char>(tag[cursor])))
      ++cursor;
    if (cursor >= tag.size() || tag[cursor] != '=') {
      position = afterName;
      continue;
    }
    ++cursor;
    while (cursor < tag.size() &&
           std::isspace(static_cast<unsigned char>(tag[cursor])))
      ++cursor;
    if (cursor >= tag.size())
      return std::string();
    const char quote = (tag[cursor] == '\'' || tag[cursor] == '"')
                           ? tag[cursor++]
                           : '\0';
    const std::size_t begin = cursor;
    while (cursor < tag.size() &&
           ((quote != '\0' && tag[cursor] != quote) ||
            (quote == '\0' &&
             !std::isspace(static_cast<unsigned char>(tag[cursor])) &&
             tag[cursor] != '>')))
      ++cursor;
    return tag.substr(begin, std::min<std::size_t>(cursor - begin, 4096));
  }
  return std::string();
}

void ParseChapterStylesheet(EpubReader &reader, const std::string &chapterPath,
                            const char *rawHtml, css::Parser *stylesheet) {
  if (!stylesheet)
    return;
  *stylesheet = css::Parser();
  if (!rawHtml || chapterPath.empty())
    return;

  const std::string html(rawHtml);
  const std::string lowered = LowerAscii(html);
  std::string combined;
  std::size_t position = 0;
  while (position < lowered.size()) {
    const std::size_t open = lowered.find("<link", position);
    if (open == std::string::npos)
      break;
    const std::size_t close = lowered.find('>', open + 5);
    if (close == std::string::npos)
      break;
    const std::string tag = html.substr(open, close - open + 1);
    const std::string rel = LowerAscii(HtmlTagAttribute(tag, "rel"));
    const std::string href = HtmlTagAttribute(tag, "href");
    if ((rel.find("stylesheet") != std::string::npos ||
         (rel.empty() && href.size() >= 4 &&
          LowerAscii(href.substr(href.size() - 4)) == ".css")) &&
        !href.empty()) {
      epub::ResolvedHref resolved;
      if (epub::ResolveHref(chapterPath, href, &resolved)) {
        size_t size = 0;
        reader.ReadEntry(resolved.path.c_str(), nullptr, 0, &size);
        if (size > 0 && size <= 64 * 1024 &&
            combined.size() <= 128 * 1024 - size) {
          std::vector<char> buffer(size + 1, '\0');
          size_t reported = 0;
          if (reader.ReadEntry(resolved.path.c_str(), buffer.data(), size,
                               &reported) &&
              reported == size) {
            combined.append(buffer.data(), size);
            combined.push_back('\n');
          }
        }
      }
    }
    position = close + 1;
  }
  if (!combined.empty())
    stylesheet->Parse(combined, 2048, 32);
}

} // namespace

AsyncChapterLoader::AsyncChapterLoader()
    : reader_(nullptr), measurer_(nullptr), layoutVersion_(1) {}

AsyncChapterLoader::~AsyncChapterLoader() { Stop(); }

void AsyncChapterLoader::Init(EpubReader *reader,
                              const layout::TextMeasurer *measurer) {
  pspepub::LockGuard lock(stateMutex_);
  reader_ = reader;
  measurer_ = measurer;
  activeChapter_.store(-1, std::memory_order_relaxed);
  activeTargetOffset_.store(0, std::memory_order_relaxed);
  totalChapters_.store(0, std::memory_order_relaxed);
  cache_.clear();
}

bool AsyncChapterLoader::Start() {
  if (running_.load(std::memory_order_acquire))
    return true;

  stopRequested_.store(false, std::memory_order_release);
  running_.store(true, std::memory_order_release);
  bool started = workerThread_.Start(WorkerThreadEntry, "AsyncChapterLoader",
                                     this, true /* lowPriority */);
  if (!started) {
    running_.store(false, std::memory_order_release);
    return false;
  }
  return true;
}

void AsyncChapterLoader::Stop() {
  if (!running_.load(std::memory_order_acquire))
    return;

  stopRequested_.store(true, std::memory_order_release);
  workCond_.Broadcast();
  workerThread_.Wait();
  running_.store(false, std::memory_order_release);
}

void AsyncChapterLoader::RequestChapter(int chapterIndex,
                                        uint32_t targetVisibleOffset) {
  if (chapterIndex < 0)
    return;

  {
    pspepub::LockGuard lock(stateMutex_);
    activeChapter_.store(chapterIndex, std::memory_order_release);
    activeTargetOffset_.store(targetVisibleOffset, std::memory_order_release);

    std::shared_ptr<ChapterCacheEntry> entry = GetOrCreateEntry(chapterIndex);
    if (entry) {
      entry->targetVisibleOffset = targetVisibleOffset;
    }
    PruneCache(chapterIndex);
  }

  // Wake worker thread immediately to process active chapter
  workCond_.Signal();

  // Also schedule pre-fetches for adjacent chapters
  const int total = totalChapters_.load(std::memory_order_relaxed);
  if (chapterIndex + 1 < total) {
    PrefetchChapter(chapterIndex + 1);
  }
  if (chapterIndex - 1 >= 0) {
    PrefetchChapter(chapterIndex - 1);
  }
}

void AsyncChapterLoader::PrefetchChapter(int chapterIndex) {
  if (chapterIndex < 0)
    return;
  const int total = totalChapters_.load(std::memory_order_relaxed);
  if (total > 0 && chapterIndex >= total)
    return;

  {
    pspepub::LockGuard lock(stateMutex_);
    GetOrCreateEntry(chapterIndex);
  }
  workCond_.Signal();
}

void AsyncChapterLoader::InvalidateLayout(const layout::Config &newConfig,
                                          uint32_t currentOffset) {
  pspepub::LockGuard lock(stateMutex_);
  config_ = newConfig;
  ++layoutVersion_;

  const int active = activeChapter_.load(std::memory_order_relaxed);
  for (auto &pair : cache_) {
    ChapterCacheEntry *entry = pair.second.get();
    if (entry->extracted.load(std::memory_order_acquire)) {
      pspepub::LockGuard chLock(entry->mutex);
      uint32_t target = (pair.first == active) ? currentOffset : 0;
      entry->layout.Reset(config_, target);
      entry->targetVisibleOffset = target;
      entry->layoutVersion = layoutVersion_;
      entry->page0Ready.store(false, std::memory_order_release);
      entry->complete.store(false, std::memory_order_release);
      entry->publishedPages.clear();
      entry->pageLineStarts.clear();
      entry->pageAnchors.clear();
    }
  }
  workCond_.Signal();
}

void AsyncChapterLoader::SetConfig(const layout::Config &config) {
  pspepub::LockGuard lock(stateMutex_);
  config_ = config;
}

void AsyncChapterLoader::Clear() {
  pspepub::LockGuard lock(stateMutex_);
  activeChapter_.store(-1, std::memory_order_relaxed);
  activeTargetOffset_.store(0, std::memory_order_relaxed);
  cache_.clear();
}

bool AsyncChapterLoader::IsPage0Ready(int chapterIndex) const {
  if (chapterIndex < 0)
    return false;
  std::shared_ptr<ChapterCacheEntry> entry = FindEntry(chapterIndex);
  return entry && entry->page0Ready.load(std::memory_order_acquire);
}

bool AsyncChapterLoader::IsLayoutComplete(int chapterIndex) const {
  if (chapterIndex < 0)
    return false;
  std::shared_ptr<ChapterCacheEntry> entry = FindEntry(chapterIndex);
  return entry && entry->complete.load(std::memory_order_acquire);
}

bool AsyncChapterLoader::HasError(int chapterIndex) const {
  if (chapterIndex < 0)
    return false;
  std::shared_ptr<ChapterCacheEntry> entry = FindEntry(chapterIndex);
  return entry && entry->hasError.load(std::memory_order_acquire);
}

ChapterState AsyncChapterLoader::GetChapterState(int chapterIndex) const {
  if (chapterIndex < 0)
    return ChapterState::IDLE;
  std::shared_ptr<ChapterCacheEntry> entry = FindEntry(chapterIndex);
  if (!entry)
    return ChapterState::IDLE;
  if (entry->hasError.load(std::memory_order_acquire))
    return ChapterState::ERROR_FAILED;
  if (entry->complete.load(std::memory_order_acquire))
    return ChapterState::COMPLETE;
  if (entry->page0Ready.load(std::memory_order_acquire))
    return ChapterState::LAYOUT_COMPUTING;
  if (entry->extracted.load(std::memory_order_acquire))
    return ChapterState::LAYOUT_PAGE0;
  return ChapterState::EXTRACTING;
}

std::size_t AsyncChapterLoader::GetPageCount(int chapterIndex) const {
  if (chapterIndex < 0)
    return 0;
  std::shared_ptr<ChapterCacheEntry> entry = FindEntry(chapterIndex);
  if (!entry || !entry->page0Ready.load(std::memory_order_acquire))
    return 0;
  pspepub::LockGuard lock(entry->mutex);
  return entry->publishedPages.size();
}

bool AsyncChapterLoader::GetPage(int chapterIndex, std::size_t pageIndex,
                                 layout::Page *outPage) const {
  if (chapterIndex < 0)
    return false;
  std::shared_ptr<ChapterCacheEntry> entry = FindEntry(chapterIndex);
  if (!entry || !entry->page0Ready.load(std::memory_order_acquire))
    return false;
  pspepub::LockGuard lock(entry->mutex);
  if (pageIndex < entry->publishedPages.size()) {
    if (outPage)
      *outPage = entry->publishedPages[pageIndex];
    return true;
  }
  return false;
}

std::size_t AsyncChapterLoader::GetPageForOffset(int chapterIndex,
                                                uint32_t offset) const {
  if (chapterIndex < 0)
    return 0;
  std::shared_ptr<ChapterCacheEntry> entry = FindEntry(chapterIndex);
  if (!entry || !entry->page0Ready.load(std::memory_order_acquire))
    return 0;
  pspepub::LockGuard lock(entry->mutex);
  if (entry->publishedPages.empty())
    return 0;

  std::size_t found = 0;
  for (std::size_t i = 0; i < entry->publishedPages.size(); ++i) {
    if (entry->publishedPages[i].visibleStart <= offset) {
      found = i;
    } else {
      break;
    }
  }
  return found;
}

bool AsyncChapterLoader::GetLegacyPageStarts(
    int chapterIndex, std::vector<int> *outLineStarts,
    std::vector<int> *outAnchors) const {
  if (chapterIndex < 0)
    return false;
  std::shared_ptr<ChapterCacheEntry> entry = FindEntry(chapterIndex);
  if (!entry || !entry->page0Ready.load(std::memory_order_acquire))
    return false;
  pspepub::LockGuard lock(entry->mutex);
  if (outLineStarts)
    *outLineStarts = entry->pageLineStarts;
  if (outAnchors)
    *outAnchors = entry->pageAnchors;
  return true;
}

std::shared_ptr<ChapterCacheEntry>
AsyncChapterLoader::GetOrCreateEntry(int chapterIndex) {
  auto it = cache_.find(chapterIndex);
  if (it != cache_.end())
    return it->second;

  std::shared_ptr<ChapterCacheEntry> entry =
      std::make_shared<ChapterCacheEntry>(chapterIndex);
  cache_[chapterIndex] = entry;
  return entry;
}

std::shared_ptr<ChapterCacheEntry>
AsyncChapterLoader::FindEntry(int chapterIndex) const {
  pspepub::LockGuard lock(stateMutex_);
  auto it = cache_.find(chapterIndex);
  return (it != cache_.end()) ? it->second : nullptr;
}

std::shared_ptr<ChapterCacheEntry>
AsyncChapterLoader::GetChapter(int chapterIndex) const {
  return FindEntry(chapterIndex);
}

void AsyncChapterLoader::PruneCache(int keepActive) {
  if (cache_.size() <= kMaxCachedChapters)
    return;

  // Preserve keepActive, keepActive + 1, and keepActive - 1
  for (auto it = cache_.begin(); it != cache_.end();) {
    int idx = it->first;
    if (idx != keepActive && idx != keepActive + 1 && idx != keepActive - 1) {
      it = cache_.erase(it);
      if (cache_.size() <= kMaxCachedChapters)
        break;
    } else {
      ++it;
    }
  }
}

int AsyncChapterLoader::WorkerThreadEntry(void *data) {
  AsyncChapterLoader *self = static_cast<AsyncChapterLoader *>(data);
  self->WorkerLoop();
  return 0;
}

void AsyncChapterLoader::WorkerLoop() {
  while (!stopRequested_.load(std::memory_order_relaxed)) {
    std::shared_ptr<ChapterCacheEntry> targetEntry;
    bool isPrefetch = false;

    {
      pspepub::LockGuard lock(stateMutex_);
      if (!reader_ || !measurer_) {
        workCond_.WaitTimeout(stateMutex_, 100);
        continue;
      }

      const int active = activeChapter_.load(std::memory_order_relaxed);
      const int total = totalChapters_.load(std::memory_order_relaxed);

      // 1. High priority: Active chapter needs extraction or layout
      if (active >= 0) {
        auto it = cache_.find(active);
        if (it != cache_.end()) {
          ChapterCacheEntry *e = it->second.get();
          if (!e->hasError.load(std::memory_order_relaxed) &&
              (!e->extracted.load(std::memory_order_relaxed) ||
               !e->complete.load(std::memory_order_relaxed))) {
            targetEntry = it->second;
            isPrefetch = false;
          }
        }
      }

      // 2. Medium priority: Prefetch next chapter (active + 1)
      if (!targetEntry && active >= 0 && (active + 1) < total) {
        auto it = cache_.find(active + 1);
        if (it != cache_.end()) {
          ChapterCacheEntry *e = it->second.get();
          if (!e->hasError.load(std::memory_order_relaxed) &&
              (!e->extracted.load(std::memory_order_relaxed) ||
               !e->complete.load(std::memory_order_relaxed))) {
            targetEntry = it->second;
            isPrefetch = true;
          }
        }
      }

      // 3. Low priority: Prefetch previous chapter (active - 1)
      if (!targetEntry && active > 0) {
        auto it = cache_.find(active - 1);
        if (it != cache_.end()) {
          ChapterCacheEntry *e = it->second.get();
          if (!e->hasError.load(std::memory_order_relaxed) &&
              (!e->extracted.load(std::memory_order_relaxed) ||
               !e->complete.load(std::memory_order_relaxed))) {
            targetEntry = it->second;
            isPrefetch = true;
          }
        }
      }

      if (!targetEntry) {
        // All chapters up-to-date, sleep until signaled
        workCond_.WaitTimeout(stateMutex_, 100);
        continue;
      }
    } // stateMutex_ released

    // Process the selected chapter entry
    ChapterCacheEntry *entry = targetEntry.get();
    if (!entry->extracted.load(std::memory_order_acquire)) {
      if (!ExtractChapterOnWorker(entry)) {
        entry->hasError.store(true, std::memory_order_release);
        entry->complete.store(true, std::memory_order_release);
        continue;
      }
    }

    if (!entry->complete.load(std::memory_order_acquire)) {
      // Step layout in bounded chunks (100 tokens)
      const std::size_t kChunkSize = 100;
      StepLayoutOnWorker(entry, kChunkSize);

      // Between chunks, check if user switched to another chapter
      if (isPrefetch) {
        const int currentActive =
            activeChapter_.load(std::memory_order_relaxed);
        auto it = cache_.find(currentActive);
        if (it != cache_.end() &&
            (!it->second->extracted.load(std::memory_order_relaxed) ||
             !it->second->complete.load(std::memory_order_relaxed))) {
          // Interrupt prefetch immediately for active chapter
          continue;
        }
        // Yield 1ms so main UI thread has guaranteed 0-latency access
        pspepub::ThreadYieldMs(1);
      }
    }
  }
}

bool AsyncChapterLoader::ExtractChapterOnWorker(ChapterCacheEntry *entry) {
  if (!reader_ || entry->chapterIndex < 0)
    return false;

  uint8_t *raw_data = reader_->LoadChapter(entry->chapterIndex);
  if (!raw_data) {
    DebugLogger::Log("AsyncLoader: Failed to load chapter %d raw data",
                     entry->chapterIndex);
    return false;
  }

  const EpubMetadata &meta = reader_->GetMetadata();
  std::string chapterPath;
  if (entry->chapterIndex < static_cast<int>(meta.spine.size())) {
    const ChapterInfo &info = meta.spine[entry->chapterIndex];
    chapterPath = info.hrefPath.empty() ? std::string(info.href) : info.hrefPath;
    entry->chapterPath = chapterPath;
  }

  // Parse chapter stylesheets on background thread
  ParseChapterStylesheet(*reader_, chapterPath,
                         reinterpret_cast<const char *>(raw_data),
                         &entry->stylesheet);

  document::ParseOptions options;
  options.contentBase = ArchiveParentPath(chapterPath);
  if (!entry->stylesheet.Rules().empty())
    options.stylesheet = &entry->stylesheet;

  entry->document.Clear();
  bool extracted = extractor_.ExtractDocument(
      reinterpret_cast<const char *>(raw_data), &entry->document, options);
  free(raw_data);

  if (!extracted || entry->document.blocks.empty()) {
    // Generate fallback text block if empty
    document::DocumentBlock fallback;
    fallback.kind = document::BlockKind::PARAGRAPH;
    document::TextStyle style;
    document::AppendTextRun(
        &entry->document, &fallback,
        chapterPath.empty() ? "Chapter" : chapterPath.c_str(), style);
    entry->document.blocks.push_back(fallback);
  }

  {
    pspepub::LockGuard chLock(entry->mutex);
    entry->layout.SetDocument(&entry->document);
    layout::Config currentConfig;
    {
      pspepub::LockGuard stateLock(stateMutex_);
      currentConfig = config_;
    }
    entry->layout.Reset(currentConfig, entry->targetVisibleOffset);
    entry->layoutVersion = layoutVersion_;
    entry->extracted.store(true, std::memory_order_release);
  }

  return true;
}

bool AsyncChapterLoader::StepLayoutOnWorker(ChapterCacheEntry *entry,
                                            std::size_t stepBudget) {
  if (!measurer_)
    return false;

  entry->layout.Step(*measurer_, stepBudget);
  PublishPagesUnderLock(entry);
  return true;
}

void AsyncChapterLoader::PublishPagesUnderLock(ChapterCacheEntry *entry) {
  pspepub::LockGuard lock(entry->mutex);
  entry->publishedPages = entry->layout.Pages();

  entry->pageLineStarts.clear();
  entry->pageAnchors.clear();
  int totalLines = 0;
  for (std::size_t i = 0; i < entry->publishedPages.size(); ++i) {
    const layout::Page &page = entry->publishedPages[i];
    entry->pageLineStarts.push_back(totalLines);
    entry->pageAnchors.push_back(static_cast<int>(page.visibleStart));
    totalLines += static_cast<int>(page.lines.size());
  }

  if (!entry->publishedPages.empty()) {
    entry->page0Ready.store(true, std::memory_order_release);
  }
  if (entry->layout.IsComplete()) {
    entry->complete.store(true, std::memory_order_release);
  }
}

} // namespace async
