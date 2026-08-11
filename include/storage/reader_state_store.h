#pragma once

#include "storage/record_store.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace storage {

static const size_t kBookPathBytes = 256;
static const size_t kFragmentBytes = 128;
static const size_t kBookmarkLabelBytes = 96;
static const size_t kMaxProgressEntries = 64;
static const size_t kMaxBookmarkEntries = 64;

struct ReadingPosition {
  int32_t chapterIndex;
  uint32_t visibleOffset;
  int32_t pageHint;
  char fragment[kFragmentBytes];

  ReadingPosition()
      : chapterIndex(-1), visibleOffset(0), pageHint(-1), fragment() {}

  void Clear() {
    chapterIndex = -1;
    visibleOffset = 0;
    pageHint = -1;
    fragment[0] = '\0';
  }
};

struct BookProgressRecord {
  uint32_t sequence;
  char bookPath[kBookPathBytes];
  uint64_t contentIdentity;
  ReadingPosition position;

  BookProgressRecord()
      : sequence(0), bookPath(), contentIdentity(0), position() {}
};

struct BookmarkRecord {
  uint32_t id;
  uint32_t sequence;
  char bookPath[kBookPathBytes];
  uint64_t contentIdentity;
  ReadingPosition position;
  char label[kBookmarkLabelBytes];

  BookmarkRecord()
      : id(0), sequence(0), bookPath(), contentIdentity(0), position(),
        label() {}
};

class ReaderStateStore {
public:
  ReaderStateStore()
      : progressCount_(0), bookmarksCount_(0), nextBookmarkId_(1),
        nextSequence_(1), progressLoaded_(false), bookmarksLoaded_(false),
        progressDirty_(false), bookmarksDirty_(false),
        mutationTimeValid_(false), dirtySinceMs_(0), debounceMs_(750) {}

  void Clear() {
    progressCount_ = 0;
    bookmarksCount_ = 0;
    nextBookmarkId_ = 1;
    nextSequence_ = 1;
    progressLoaded_ = false;
    bookmarksLoaded_ = false;
    progressDirty_ = false;
    bookmarksDirty_ = false;
    mutationTimeValid_ = false;
    dirtySinceMs_ = 0;
  }

  RecordStatus Load(const PersistencePaths &paths) {
    Clear();
    const RecordStatus progressStatus = LoadProgress(paths.progress.c_str());
    const RecordStatus bookmarkStatus = LoadBookmarks(paths.bookmarks.c_str());

    if (progressStatus == RecordStatus::Ok ||
        bookmarkStatus == RecordStatus::Ok)
      return RecordStatus::Ok;
    if (progressStatus == RecordStatus::Invalid ||
        bookmarkStatus == RecordStatus::Invalid)
      return RecordStatus::Invalid;
    if (progressStatus == RecordStatus::TooLarge ||
        bookmarkStatus == RecordStatus::TooLarge)
      return RecordStatus::TooLarge;
    if (progressStatus == RecordStatus::Unsupported ||
        bookmarkStatus == RecordStatus::Unsupported)
      return RecordStatus::Unsupported;
    if (progressStatus == RecordStatus::IoError ||
        bookmarkStatus == RecordStatus::IoError)
      return RecordStatus::IoError;
    if (progressStatus == RecordStatus::BadArgument ||
        bookmarkStatus == RecordStatus::BadArgument)
      return RecordStatus::BadArgument;
    if (progressStatus == RecordStatus::NotNeeded &&
        bookmarkStatus == RecordStatus::NotNeeded)
      return RecordStatus::NotNeeded;
    return RecordStatus::Missing;
  }

  bool HasProgressRecord() const { return progressLoaded_; }
  bool HasBookmarksRecord() const { return bookmarksLoaded_; }

  size_t ProgressCount() const { return progressCount_; }
  size_t BookmarkCount() const { return bookmarksCount_; }

  const BookProgressRecord *ProgressAt(size_t index) const {
    return index < progressCount_ ? &progress_[index] : nullptr;
  }

  const BookmarkRecord *BookmarkAt(size_t index) const {
    return index < bookmarksCount_ ? &bookmarks_[index] : nullptr;
  }

  const BookProgressRecord *FindProgress(const char *bookPath,
                                         uint64_t contentIdentity = 0) const {
    if (!bookPath || bookPath[0] == '\0')
      return nullptr;
    for (size_t i = 0; i < progressCount_; ++i) {
      if (std::strcmp(progress_[i].bookPath, bookPath) == 0 &&
          (contentIdentity == 0 || progress_[i].contentIdentity == 0 ||
           progress_[i].contentIdentity == contentIdentity))
        return &progress_[i];
    }
    return nullptr;
  }

  const BookProgressRecord *MostRecentProgress() const {
    if (progressCount_ == 0)
      return nullptr;
    size_t newest = 0;
    for (size_t i = 1; i < progressCount_; ++i) {
      if (progress_[i].sequence > progress_[newest].sequence)
        newest = i;
    }
    return &progress_[newest];
  }

  const BookmarkRecord *FindBookmark(uint32_t id) const {
    for (size_t i = 0; i < bookmarksCount_; ++i) {
      if (bookmarks_[i].id == id)
        return &bookmarks_[i];
    }
    return nullptr;
  }

  bool SetProgress(const char *bookPath, int32_t chapterIndex,
                   uint32_t visibleOffset, const char *fragment = nullptr,
                   int32_t pageHint = -1, uint64_t contentIdentity = 0) {
    return SetProgressInternal(bookPath, chapterIndex, visibleOffset, fragment,
                               pageHint, contentIdentity, false, 0);
  }

  bool SetProgressAt(const char *bookPath, int32_t chapterIndex,
                     uint32_t visibleOffset, const char *fragment,
                     int32_t pageHint, uint64_t contentIdentity,
                     uint32_t nowMs) {
    return SetProgressInternal(bookPath, chapterIndex, visibleOffset, fragment,
                               pageHint, contentIdentity, true, nowMs);
  }

  bool SetProgressRecord(const BookProgressRecord &record,
                         uint32_t nowMs = 0, bool hasTimestamp = false) {
    if (!ValidProgressRecord(record))
      return false;

    BookProgressRecord replacement = record;
    replacement.sequence = AllocateSequence();
    for (size_t i = 0; i < progressCount_; ++i) {
      if (std::strcmp(progress_[i].bookPath, replacement.bookPath) == 0) {
        if (SameProgress(progress_[i], replacement))
          return true;
        progress_[i] = replacement;
        MarkProgressDirty(nowMs, hasTimestamp);
        return true;
      }
    }

    if (progressCount_ >= kMaxProgressEntries)
      return false;
    progress_[progressCount_++] = replacement;
    MarkProgressDirty(nowMs, hasTimestamp);
    return true;
  }

  bool AddBookmark(const char *bookPath, int32_t chapterIndex,
                   uint32_t visibleOffset, const char *fragment,
                   const char *label, uint32_t *outId = nullptr,
                   int32_t pageHint = -1, uint64_t contentIdentity = 0) {
    return AddBookmarkInternal(bookPath, chapterIndex, visibleOffset, fragment,
                               label, outId, pageHint, contentIdentity, false,
                               0);
  }

  bool AddBookmarkAt(const char *bookPath, int32_t chapterIndex,
                     uint32_t visibleOffset, const char *fragment,
                     const char *label, uint32_t *outId, int32_t pageHint,
                     uint64_t contentIdentity, uint32_t nowMs) {
    return AddBookmarkInternal(bookPath, chapterIndex, visibleOffset, fragment,
                               label, outId, pageHint, contentIdentity, true,
                               nowMs);
  }

  bool RemoveBookmark(uint32_t id, uint32_t nowMs = 0,
                      bool hasTimestamp = false) {
    for (size_t i = 0; i < bookmarksCount_; ++i) {
      if (bookmarks_[i].id != id)
        continue;
      for (size_t move = i + 1; move < bookmarksCount_; ++move)
        bookmarks_[move - 1] = bookmarks_[move];
      --bookmarksCount_;
      MarkBookmarksDirty(nowMs, hasTimestamp);
      return true;
    }
    return false;
  }

  bool ClearBookmarksForBook(const char *bookPath, uint32_t nowMs = 0,
                             bool hasTimestamp = false) {
    if (!bookPath || bookPath[0] == '\0')
      return false;
    bool removed = false;
    size_t writeIndex = 0;
    for (size_t i = 0; i < bookmarksCount_; ++i) {
      if (std::strcmp(bookmarks_[i].bookPath, bookPath) == 0) {
        removed = true;
      } else {
        if (writeIndex != i)
          bookmarks_[writeIndex] = bookmarks_[i];
        ++writeIndex;
      }
    }
    if (removed) {
      bookmarksCount_ = writeIndex;
      MarkBookmarksDirty(nowMs, hasTimestamp);
    }
    return removed;
  }

  void SetDebounceMs(uint32_t debounceMs) { debounceMs_ = debounceMs; }
  uint32_t DebounceMs() const { return debounceMs_; }

  bool IsDirty() const { return progressDirty_ || bookmarksDirty_; }

  bool ShouldFlush(uint32_t nowMs) const {
    if (!IsDirty() || !mutationTimeValid_)
      return false;
    return static_cast<uint32_t>(nowMs - dirtySinceMs_) >= debounceMs_;
  }

  RecordStatus FlushIfDue(const PersistencePaths &paths, uint32_t nowMs) {
    if (!ShouldFlush(nowMs))
      return RecordStatus::NotNeeded;
    return Flush(paths, false);
  }

  RecordStatus Flush(const PersistencePaths &paths, bool force = false) {
    RecordStatus firstFailure = RecordStatus::Ok;
    bool attempted = false;

    if (force || progressDirty_) {
      if (!paths.HasProgress()) {
        if (progressDirty_ || progressCount_ != 0)
          firstFailure = RecordStatus::BadArgument;
      } else {
        attempted = true;
        const RecordStatus status = WriteProgress(paths.progress.c_str());
        if (status == RecordStatus::Ok)
          progressDirty_ = false;
        else if (firstFailure == RecordStatus::Ok)
          firstFailure = status;
      }
    }

    if (force || bookmarksDirty_) {
      if (!paths.HasBookmarks()) {
        if ((bookmarksDirty_ || bookmarksCount_ != 0) &&
            firstFailure == RecordStatus::Ok)
          firstFailure = RecordStatus::BadArgument;
      } else {
        attempted = true;
        const RecordStatus status = WriteBookmarks(paths.bookmarks.c_str());
        if (status == RecordStatus::Ok)
          bookmarksDirty_ = false;
        else if (firstFailure == RecordStatus::Ok)
          firstFailure = status;
      }
    }

    if (firstFailure != RecordStatus::Ok)
      return firstFailure;
    return attempted ? RecordStatus::Ok : RecordStatus::NotNeeded;
  }

private:
  static bool HasTerminator(const char *text, size_t fieldBytes,
                            bool allowEmpty) {
    if (!text || !std::memchr(text, 0, fieldBytes))
      return false;
    return allowEmpty || text[0] != '\0';
  }

  static bool CopyText(char *destination, size_t fieldBytes, const char *source,
                       bool allowEmpty) {
    if (!destination || fieldBytes == 0 || !source)
      return allowEmpty && destination && fieldBytes != 0 &&
             (destination[0] = '\0', true);
    const size_t length = std::strlen(source);
    if (length >= fieldBytes || (!allowEmpty && length == 0))
      return false;
    std::memset(destination, 0, fieldBytes);
    std::memcpy(destination, source, length);
    return true;
  }

  static bool SamePosition(const ReadingPosition &left,
                           const ReadingPosition &right) {
    return left.chapterIndex == right.chapterIndex &&
           left.visibleOffset == right.visibleOffset &&
           left.pageHint == right.pageHint &&
           std::memcmp(left.fragment, right.fragment, kFragmentBytes) == 0;
  }

  static bool SameProgress(const BookProgressRecord &left,
                           const BookProgressRecord &right) {
    return left.contentIdentity == right.contentIdentity &&
           SamePosition(left.position, right.position);
  }

  static bool ValidPosition(const ReadingPosition &position) {
    return HasTerminator(position.fragment, kFragmentBytes, true);
  }

  static bool ValidProgressRecord(const BookProgressRecord &record) {
    return HasTerminator(record.bookPath, kBookPathBytes, false) &&
           ValidPosition(record.position);
  }

  static bool ValidBookmarkRecord(const BookmarkRecord &record) {
    return record.id != 0 &&
           HasTerminator(record.bookPath, kBookPathBytes, false) &&
           ValidPosition(record.position) &&
           HasTerminator(record.label, kBookmarkLabelBytes, true);
  }

  uint32_t AllocateSequence() {
    const uint32_t sequence = nextSequence_ == 0 ? 1 : nextSequence_;
    ++nextSequence_;
    if (nextSequence_ == 0)
      nextSequence_ = 1;
    return sequence;
  }

  uint32_t AllocateBookmarkId() {
    uint32_t candidate = nextBookmarkId_ == 0 ? 1 : nextBookmarkId_;
    for (size_t attempt = 0; attempt < kMaxBookmarkEntries + 1; ++attempt) {
      if (!FindBookmark(candidate)) {
        nextBookmarkId_ = candidate + 1;
        if (nextBookmarkId_ == 0)
          nextBookmarkId_ = 1;
        return candidate;
      }
      ++candidate;
      if (candidate == 0)
        candidate = 1;
    }
    return 0;
  }

  void MarkMutation(uint32_t nowMs, bool hasTimestamp) {
    if (hasTimestamp) {
      mutationTimeValid_ = true;
      dirtySinceMs_ = nowMs;
    }
  }

  void MarkProgressDirty(uint32_t nowMs, bool hasTimestamp) {
    progressDirty_ = true;
    MarkMutation(nowMs, hasTimestamp);
  }

  void MarkBookmarksDirty(uint32_t nowMs, bool hasTimestamp) {
    bookmarksDirty_ = true;
    MarkMutation(nowMs, hasTimestamp);
  }

  bool SetProgressInternal(const char *bookPath, int32_t chapterIndex,
                          uint32_t visibleOffset, const char *fragment,
                          int32_t pageHint, uint64_t contentIdentity,
                          bool hasTimestamp, uint32_t nowMs) {
    BookProgressRecord record;
    if (!CopyText(record.bookPath, kBookPathBytes, bookPath, false) ||
        !CopyText(record.position.fragment, kFragmentBytes,
                  fragment ? fragment : "", true))
      return false;
    record.contentIdentity = contentIdentity;
    record.position.chapterIndex = chapterIndex;
    record.position.visibleOffset = visibleOffset;
    record.position.pageHint = pageHint;
    return SetProgressRecord(record, nowMs, hasTimestamp);
  }

  bool AddBookmarkInternal(const char *bookPath, int32_t chapterIndex,
                           uint32_t visibleOffset, const char *fragment,
                           const char *label, uint32_t *outId,
                           int32_t pageHint, uint64_t contentIdentity,
                           bool hasTimestamp, uint32_t nowMs) {
    if (bookmarksCount_ >= kMaxBookmarkEntries)
      return false;

    BookmarkRecord record;
    if (!CopyText(record.bookPath, kBookPathBytes, bookPath, false) ||
        !CopyText(record.position.fragment, kFragmentBytes,
                  fragment ? fragment : "", true) ||
        !CopyText(record.label, kBookmarkLabelBytes, label ? label : "",
                  true))
      return false;
    record.id = AllocateBookmarkId();
    if (record.id == 0)
      return false;
    record.sequence = AllocateSequence();
    record.contentIdentity = contentIdentity;
    record.position.chapterIndex = chapterIndex;
    record.position.visibleOffset = visibleOffset;
    record.position.pageHint = pageHint;
    bookmarks_[bookmarksCount_++] = record;
    MarkBookmarksDirty(nowMs, hasTimestamp);
    if (outId)
      *outId = record.id;
    return true;
  }

  RecordStatus LoadProgress(const char *path) {
    if (!path || path[0] == '\0')
      return RecordStatus::NotNeeded;
    RecordData data;
    const RecordStatus status =
        RecordStore::Read(path, RecordType::Progress, &data);
    if (status != RecordStatus::Ok)
      return status;
    if (!DecodeProgress(data.payload))
      return RecordStatus::Invalid;
    progressLoaded_ = true;
    return RecordStatus::Ok;
  }

  RecordStatus LoadBookmarks(const char *path) {
    if (!path || path[0] == '\0')
      return RecordStatus::NotNeeded;
    RecordData data;
    const RecordStatus status =
        RecordStore::Read(path, RecordType::Bookmarks, &data);
    if (status != RecordStatus::Ok)
      return status;
    if (!DecodeBookmarks(data.payload))
      return RecordStatus::Invalid;
    bookmarksLoaded_ = true;
    return RecordStatus::Ok;
  }

  bool DecodeProgress(const std::vector<uint8_t> &payload) {
    wire::ByteReader reader(payload.empty() ? nullptr : payload.data(),
                             payload.size());
    uint16_t count = 0;
    uint16_t reserved = 0;
    uint32_t storedNextSequence = 0;
    if (!reader.ReadU16(&count) || !reader.ReadU16(&reserved) ||
        !reader.ReadU32(&storedNextSequence) ||
        count > kMaxProgressEntries)
      return false;
    (void)reserved;

    const size_t bytesPerEntry = 4 + kBookPathBytes + 8 + 4 + 4 + 4 +
                                 kFragmentBytes;
    if (reader.Remaining() != static_cast<size_t>(count) * bytesPerEntry)
      return false;

    progressCount_ = 0;
    uint32_t maximumSequence = 0;
    for (uint16_t i = 0; i < count; ++i) {
      BookProgressRecord record;
      if (!reader.ReadU32(&record.sequence) ||
          !reader.ReadFixedText(record.bookPath, kBookPathBytes, false) ||
          !reader.ReadU64(&record.contentIdentity) ||
          !reader.ReadI32(&record.position.chapterIndex) ||
          !reader.ReadU32(&record.position.visibleOffset) ||
          !reader.ReadI32(&record.position.pageHint) ||
          !reader.ReadFixedText(record.position.fragment, kFragmentBytes,
                                true) ||
          !ValidProgressRecord(record))
        return false;
      for (size_t existing = 0; existing < progressCount_; ++existing) {
        if (std::strcmp(progress_[existing].bookPath, record.bookPath) == 0)
          return false;
      }
      progress_[progressCount_++] = record;
      if (record.sequence > maximumSequence)
        maximumSequence = record.sequence;
    }

    nextSequence_ = storedNextSequence == 0 ? 1 : storedNextSequence;
    if (nextSequence_ <= maximumSequence)
      nextSequence_ = maximumSequence == 0xffffffffu ? 1 : maximumSequence + 1;
    return reader.Remaining() == 0;
  }

  bool DecodeBookmarks(const std::vector<uint8_t> &payload) {
    wire::ByteReader reader(payload.empty() ? nullptr : payload.data(),
                             payload.size());
    uint16_t count = 0;
    uint16_t reserved = 0;
    uint32_t storedNextId = 0;
    if (!reader.ReadU16(&count) || !reader.ReadU16(&reserved) ||
        !reader.ReadU32(&storedNextId) || count > kMaxBookmarkEntries)
      return false;
    (void)reserved;

    const size_t bytesPerEntry = 4 + 4 + kBookPathBytes + 8 + 4 + 4 + 4 +
                                 kFragmentBytes + kBookmarkLabelBytes;
    if (reader.Remaining() != static_cast<size_t>(count) * bytesPerEntry)
      return false;

    bookmarksCount_ = 0;
    uint32_t maximumId = 0;
    for (uint16_t i = 0; i < count; ++i) {
      BookmarkRecord record;
      if (!reader.ReadU32(&record.id) || !reader.ReadU32(&record.sequence) ||
          !reader.ReadFixedText(record.bookPath, kBookPathBytes, false) ||
          !reader.ReadU64(&record.contentIdentity) ||
          !reader.ReadI32(&record.position.chapterIndex) ||
          !reader.ReadU32(&record.position.visibleOffset) ||
          !reader.ReadI32(&record.position.pageHint) ||
          !reader.ReadFixedText(record.position.fragment, kFragmentBytes,
                                true) ||
          !reader.ReadFixedText(record.label, kBookmarkLabelBytes, true) ||
          !ValidBookmarkRecord(record))
        return false;
      if (FindBookmark(record.id) != nullptr)
        return false;
      bookmarks_[bookmarksCount_++] = record;
      if (record.id > maximumId)
        maximumId = record.id;
    }

    nextBookmarkId_ = storedNextId == 0 ? 1 : storedNextId;
    if (nextBookmarkId_ <= maximumId)
      nextBookmarkId_ = maximumId == 0xffffffffu ? 1 : maximumId + 1;
    return reader.Remaining() == 0;
  }

  RecordStatus WriteProgress(const char *path) const {
    const size_t bytesPerEntry = 4 + kBookPathBytes + 8 + 4 + 4 + 4 +
                                 kFragmentBytes;
    wire::ByteWriter writer(8 + progressCount_ * bytesPerEntry);
    writer.PutU16(static_cast<uint16_t>(progressCount_));
    writer.PutU16(0);
    writer.PutU32(nextSequence_);
    for (size_t i = 0; i < progressCount_; ++i) {
      const BookProgressRecord &record = progress_[i];
      writer.PutU32(record.sequence);
      writer.PutFixedText(record.bookPath, kBookPathBytes);
      writer.PutU64(record.contentIdentity);
      writer.PutI32(record.position.chapterIndex);
      writer.PutU32(record.position.visibleOffset);
      writer.PutI32(record.position.pageHint);
      writer.PutFixedText(record.position.fragment, kFragmentBytes);
    }
    if (writer.Bytes().size() > wire::kMaxRecordPayload)
      return RecordStatus::TooLarge;
    return RecordStore::WriteAtomic(
        path, RecordType::Progress,
        writer.Bytes().empty() ? nullptr : writer.Bytes().data(),
        static_cast<uint32_t>(writer.Bytes().size()), nextSequence_);
  }

  RecordStatus WriteBookmarks(const char *path) const {
    const size_t bytesPerEntry = 4 + 4 + kBookPathBytes + 8 + 4 + 4 + 4 +
                                 kFragmentBytes + kBookmarkLabelBytes;
    wire::ByteWriter writer(8 + bookmarksCount_ * bytesPerEntry);
    writer.PutU16(static_cast<uint16_t>(bookmarksCount_));
    writer.PutU16(0);
    writer.PutU32(nextBookmarkId_);
    for (size_t i = 0; i < bookmarksCount_; ++i) {
      const BookmarkRecord &record = bookmarks_[i];
      writer.PutU32(record.id);
      writer.PutU32(record.sequence);
      writer.PutFixedText(record.bookPath, kBookPathBytes);
      writer.PutU64(record.contentIdentity);
      writer.PutI32(record.position.chapterIndex);
      writer.PutU32(record.position.visibleOffset);
      writer.PutI32(record.position.pageHint);
      writer.PutFixedText(record.position.fragment, kFragmentBytes);
      writer.PutFixedText(record.label, kBookmarkLabelBytes);
    }
    if (writer.Bytes().size() > wire::kMaxRecordPayload)
      return RecordStatus::TooLarge;
    return RecordStore::WriteAtomic(
        path, RecordType::Bookmarks,
        writer.Bytes().empty() ? nullptr : writer.Bytes().data(),
        static_cast<uint32_t>(writer.Bytes().size()), nextSequence_);
  }

  BookProgressRecord progress_[kMaxProgressEntries];
  BookmarkRecord bookmarks_[kMaxBookmarkEntries];
  size_t progressCount_;
  size_t bookmarksCount_;
  uint32_t nextBookmarkId_;
  uint32_t nextSequence_;
  bool progressLoaded_;
  bool bookmarksLoaded_;
  bool progressDirty_;
  bool bookmarksDirty_;
  bool mutationTimeValid_;
  uint32_t dirtySinceMs_;
  uint32_t debounceMs_;
};

} // namespace storage
