#pragma once

#include "common_types.h"
#include "storage/reader_state_store.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

struct AppSettings {
  float fontScale = 1.0f;
  Theme theme = Theme::NIGHT;
  MarginPreset margin = MarginPreset::NORMAL;
  SpacingPreset spacing = SpacingPreset::NORMAL;
  bool showStatus = false;
};
// This remains source-compatible with the first PSP reader. New code should
// use storage::BookProgressRecord, whose visible offset and optional fragment
// survive reflow better than a word index.
struct BookProgress {
  char path[256];
  int32_t chapterIndex;
  int32_t wordIndex;

  BookProgress() : path(), chapterIndex(-1), wordIndex(0) {}
};

inline bool ValidateAppSettings(const AppSettings &value) {
  const int theme = static_cast<int>(value.theme);
  const int margin = static_cast<int>(value.margin);
  const int spacing = static_cast<int>(value.spacing);
  return value.fontScale >= 0.6f && value.fontScale <= 3.0f && theme >= 0 &&
         theme <= 2 && margin >= 0 && margin <= 2 && spacing >= 0 &&
         spacing <= 2;
}

inline void SanitizeAppSettings(AppSettings *value) {
  if (!value)
    return;
  if (!(value->fontScale >= 0.6f && value->fontScale <= 3.0f))
    value->fontScale = 1.0f;
  if (static_cast<int>(value->theme) < 0 ||
      static_cast<int>(value->theme) > 2)
    value->theme = Theme::NIGHT;
  if (static_cast<int>(value->margin) < 0 ||
      static_cast<int>(value->margin) > 2)
    value->margin = MarginPreset::NORMAL;
  if (static_cast<int>(value->spacing) < 0 ||
      static_cast<int>(value->spacing) > 2)
    value->spacing = SpacingPreset::NORMAL;
}

namespace settings_detail {

inline bool ReadExactFile(const char *path, void *destination, size_t bytes) {
  if (!path || path[0] == '\0' || !destination || bytes == 0)
    return false;
  FILE *file = std::fopen(path, "rb");
  if (!file)
    return false;
  const bool readOkay = std::fread(destination, 1, bytes, file) == bytes;
  const int trailing = std::fgetc(file);
  const bool okay = readOkay && std::ferror(file) == 0 && trailing == EOF;
  std::fclose(file);
  return okay;
}

inline bool EncodeSettings(const AppSettings &value,
                           std::vector<uint8_t> *payload) {
  if (!payload || sizeof(float) != 4 || !ValidateAppSettings(value))
    return false;

  uint32_t floatBits = 0;
  std::memcpy(&floatBits, &value.fontScale, sizeof(floatBits));
  storage::wire::ByteWriter writer(8);
  writer.PutU32(floatBits);
  writer.PutU8(static_cast<uint8_t>(value.theme));
  writer.PutU8(static_cast<uint8_t>(value.margin));
  writer.PutU8(static_cast<uint8_t>(value.spacing));
  writer.PutU8(value.showStatus ? 1 : 0);
  *payload = writer.Bytes();
  return true;
}

inline bool DecodeSettings(const std::vector<uint8_t> &payload,
                           AppSettings *value) {
  if (!value || payload.size() != 8)
    return false;

  storage::wire::ByteReader reader(payload.data(), payload.size());
  uint32_t floatBits = 0;
  uint8_t theme = 0;
  uint8_t margin = 0;
  uint8_t spacing = 0;
  uint8_t showStatus = 0;
  if (!reader.ReadU32(&floatBits) || !reader.ReadU8(&theme) ||
      !reader.ReadU8(&margin) || !reader.ReadU8(&spacing) ||
      !reader.ReadU8(&showStatus) || reader.Remaining() != 0 ||
      theme > 2 || margin > 2 || spacing > 2 || showStatus > 1)
    return false;

  AppSettings decoded;
  std::memcpy(&decoded.fontScale, &floatBits, sizeof(decoded.fontScale));
  decoded.theme = static_cast<Theme>(theme);
  decoded.margin = static_cast<MarginPreset>(margin);
  decoded.spacing = static_cast<SpacingPreset>(spacing);
  decoded.showStatus = showStatus != 0;
  if (!ValidateAppSettings(decoded))
    return false;
  *value = decoded;
  return true;
}

inline bool ReadLegacySettings(const char *path, AppSettings *value) {
  uint8_t bytes[20];
  if (!value || !ReadExactFile(path, bytes, sizeof(bytes)))
    return false;

  uint32_t floatBits = storage::wire::ReadU32(bytes);
  AppSettings decoded;
  std::memcpy(&decoded.fontScale, &floatBits, sizeof(decoded.fontScale));
  const int32_t theme = static_cast<int32_t>(storage::wire::ReadU32(bytes + 4));
  const int32_t margin = static_cast<int32_t>(storage::wire::ReadU32(bytes + 8));
  const int32_t spacing =
      static_cast<int32_t>(storage::wire::ReadU32(bytes + 12));
  if (bytes[16] > 1 || theme < 0 || theme > 2 || margin < 0 || margin > 2 ||
      spacing < 0 || spacing > 2)
    return false;
  decoded.theme = static_cast<Theme>(theme);
  decoded.margin = static_cast<MarginPreset>(margin);
  decoded.spacing = static_cast<SpacingPreset>(spacing);
  decoded.showStatus = bytes[16] != 0;
  if (!ValidateAppSettings(decoded))
    return false;
  *value = decoded;
  return true;
}

inline bool ReadLegacyProgress(const char *path, BookProgress *value) {
  uint8_t bytes[264];
  if (!value || !ReadExactFile(path, bytes, sizeof(bytes)))
    return false;

  const void *terminator = std::memchr(bytes, 0, 256);
  if (!terminator)
    return false;

  BookProgress decoded;
  const size_t pathLength =
      static_cast<const uint8_t *>(terminator) - bytes;
  std::memcpy(decoded.path, bytes, pathLength);
  decoded.path[pathLength] = '\0';
  decoded.chapterIndex =
      static_cast<int32_t>(storage::wire::ReadU32(bytes + 256));
  decoded.wordIndex =
      static_cast<int32_t>(storage::wire::ReadU32(bytes + 260));
  *value = decoded;
  return true;
}

inline std::string LegacySiblingPath(const char *path, const char *name) {
  if (!path || !name)
    return std::string();
  const std::string value(path);
  const std::size_t marker = value.rfind("/data/");
  if (marker == std::string::npos)
    return std::string();
  return value.substr(0, marker + 1) + name;
}

inline void CopyLegacyPath(BookProgress *progress, const char *path) {
  if (!progress)
    return;
  std::memset(progress->path, 0, sizeof(progress->path));
  if (!path)
    return;
  const size_t length = std::strlen(path);
  const size_t copied = length < sizeof(progress->path) - 1
                            ? length
                            : sizeof(progress->path) - 1;
  std::memcpy(progress->path, path, copied);
  progress->path[copied] = '\0';
}

inline bool SameLegacyProgress(const BookProgress &left,
                               const BookProgress &right) {
  return std::strcmp(left.path, right.path) == 0 &&
         left.chapterIndex == right.chapterIndex &&
         left.wordIndex == right.wordIndex;
}

} // namespace settings_detail

class SettingsManager {
public:
  static SettingsManager &Get() {
    static SettingsManager instance;
    return instance;
  }

  // Existing callers use the default PSP working-directory paths. Host code
  // should pass explicit paths before Load(), or call the overload directly.
  bool Load() {
    settings = AppSettings();
    progress = BookProgress();
    readerState.Clear();
    legacySnapshot = progress;
    legacySnapshotValid = true;
    settingsGeneration = 1;

    bool loaded = false;
    storage::RecordData settingsRecord;
    if (paths.HasSettings() &&
        storage::RecordStore::Read(paths.settings.c_str(),
                                   storage::RecordType::Settings,
                                   &settingsRecord) == storage::RecordStatus::Ok &&
        settings_detail::DecodeSettings(settingsRecord.payload, &settings)) {
      settingsGeneration = settingsRecord.generation == 0
                               ? 1
                               : settingsRecord.generation;
      loaded = true;
    } else {
      AppSettings legacySettings;
      if (settings_detail::ReadLegacySettings(paths.settings.c_str(),
                                              &legacySettings)) {
        settings = legacySettings;
        loaded = true;
      } else {
        const std::string legacyPath = settings_detail::LegacySiblingPath(
            paths.settings.c_str(), "config.bin");
        if (settings_detail::ReadLegacySettings(legacyPath.c_str(),
                                                &legacySettings)) {
          settings = legacySettings;
          loaded = true;
        }
      }
    }

    const storage::RecordStatus stateStatus = readerState.Load(paths);
    (void)stateStatus;
    if (readerState.HasProgressRecord()) {
      SyncLegacyFromStore();
      loaded = true;
    } else {
      BookProgress legacyProgress;
      if (settings_detail::ReadLegacyProgress(paths.progress.c_str(),
                                              &legacyProgress)) {
        progress = legacyProgress;
        legacySnapshot = progress;
        readerState.SetProgress(progress.path, progress.chapterIndex,
                                progress.wordIndex < 0
                                    ? 0u
                                    : static_cast<uint32_t>(progress.wordIndex));
        loaded = true;
      } else {
        const std::string legacyPath = settings_detail::LegacySiblingPath(
            paths.progress.c_str(), "progress.bin");
        if (settings_detail::ReadLegacyProgress(legacyPath.c_str(),
                                                &legacyProgress)) {
          progress = legacyProgress;
          legacySnapshot = progress;
          readerState.SetProgress(progress.path, progress.chapterIndex,
                                  progress.wordIndex < 0
                                      ? 0u
                                      : static_cast<uint32_t>(progress.wordIndex));
          loaded = true;
        }
      }
    }

    if (readerState.HasBookmarksRecord())
      loaded = true;
    return loaded;
  }

  bool Load(const storage::PersistencePaths &newPaths) {
    paths = newPaths;
    return Load();
  }

  void ConfigurePaths(const storage::PersistencePaths &newPaths) {
    paths = newPaths;
  }

  void ConfigurePaths(const char *settingsPath, const char *progressPath,
                      const char *bookmarksPath = nullptr) {
    paths = storage::PersistencePaths(settingsPath, progressPath,
                                      bookmarksPath);
  }

  const storage::PersistencePaths &GetPaths() const { return paths; }

  bool Save() { return Commit(true); }

  // force=false only commits pending reader-state records. Settings are
  // committed by Save(), allowing future UI code to debounce progress without
  // rewriting config.bin on every page turn.
  bool Flush(bool force = false) { return Commit(force); }

  bool Tick(uint32_t nowMs) {
    SyncLegacyChanges();
    const storage::RecordStatus status =
        readerState.FlushIfDue(paths, nowMs);
    return storage::RecordStatusSucceeded(status);
  }

  bool SaveProgress(const char *path, int chapter, int word) {
    if (!path)
      return false;
    settings_detail::CopyLegacyPath(&progress, path);
    progress.chapterIndex = chapter;
    progress.wordIndex = word;
    const bool okay = readerState.SetProgress(
        progress.path, chapter,
        word < 0 ? 0u : static_cast<uint32_t>(word));
    legacySnapshot = progress;
    legacySnapshotValid = true;
    return okay;
  }

  bool SetProgress(const char *path, int32_t chapterIndex,
                   uint32_t visibleOffset, const char *fragment = nullptr,
                   int32_t pageHint = -1, uint64_t contentIdentity = 0) {
    const bool okay = readerState.SetProgress(path, chapterIndex, visibleOffset,
                                              fragment, pageHint,
                                              contentIdentity);
    if (okay) {
      settings_detail::CopyLegacyPath(&progress, path);
      progress.chapterIndex = chapterIndex;
      progress.wordIndex = visibleOffset > 0x7fffffffU
                               ? 0x7fffffff
                               : static_cast<int32_t>(visibleOffset);
      legacySnapshot = progress;
      legacySnapshotValid = true;
    }
    return okay;
  }

  bool SetProgressAt(const char *path, int32_t chapterIndex,
                     uint32_t visibleOffset, const char *fragment,
                     int32_t pageHint, uint64_t contentIdentity,
                     uint32_t nowMs) {
    const bool okay = readerState.SetProgressAt(
        path, chapterIndex, visibleOffset, fragment, pageHint, contentIdentity,
        nowMs);
    if (okay) {
      settings_detail::CopyLegacyPath(&progress, path);
      progress.chapterIndex = chapterIndex;
      progress.wordIndex = visibleOffset > 0x7fffffffU
                               ? 0x7fffffff
                               : static_cast<int32_t>(visibleOffset);
      legacySnapshot = progress;
      legacySnapshotValid = true;
    }
    return okay;
  }

  bool AddBookmark(const char *path, int32_t chapterIndex,
                   uint32_t visibleOffset, const char *fragment,
                   const char *label, uint32_t *outId = nullptr,
                   int32_t pageHint = -1, uint64_t contentIdentity = 0) {
    return readerState.AddBookmark(path, chapterIndex, visibleOffset, fragment,
                                   label, outId, pageHint, contentIdentity);
  }

  bool AddBookmarkAt(const char *path, int32_t chapterIndex,
                     uint32_t visibleOffset, const char *fragment,
                     const char *label, uint32_t *outId, int32_t pageHint,
                     uint64_t contentIdentity, uint32_t nowMs) {
    return readerState.AddBookmarkAt(path, chapterIndex, visibleOffset,
                                     fragment, label, outId, pageHint,
                                     contentIdentity, nowMs);
  }

  bool RemoveBookmark(uint32_t id) { return readerState.RemoveBookmark(id); }

  storage::ReaderStateStore &GetReaderState() { return readerState; }
  const storage::ReaderStateStore &GetReaderState() const { return readerState; }

  AppSettings &GetSettings() { return settings; }
  const AppSettings &GetSettings() const { return settings; }
  BookProgress &GetProgress() { return progress; }
  const BookProgress &GetProgress() const { return progress; }

  void ResetInMemory() {
    settings = AppSettings();
    progress = BookProgress();
    readerState.Clear();
    legacySnapshot = progress;
    legacySnapshotValid = true;
    settingsGeneration = 1;
  }

private:
  SettingsManager()
      : settings(), progress(), paths(), readerState(), legacySnapshot(),
        legacySnapshotValid(false), settingsGeneration(1) {}

  void SyncLegacyFromStore() {
    const storage::BookProgressRecord *recent =
        readerState.MostRecentProgress();
    if (!recent)
      return;
    settings_detail::CopyLegacyPath(&progress, recent->bookPath);
    progress.chapterIndex = recent->position.chapterIndex;
    progress.wordIndex = recent->position.visibleOffset > 0x7fffffffU
                             ? 0x7fffffff
                             : static_cast<int32_t>(
                                   recent->position.visibleOffset);
    legacySnapshot = progress;
    legacySnapshotValid = true;
  }

  void SyncLegacyChanges() {
    if (legacySnapshotValid &&
        settings_detail::SameLegacyProgress(progress, legacySnapshot))
      return;
    if (progress.path[0] == '\0') {
      legacySnapshot = progress;
      legacySnapshotValid = true;
      return;
    }
    if (readerState.SetProgress(
            progress.path, progress.chapterIndex,
            progress.wordIndex < 0 ? 0u : static_cast<uint32_t>(progress.wordIndex))) {
      legacySnapshot = progress;
      legacySnapshotValid = true;
    }
  }

  bool Commit(bool force) {
    SyncLegacyChanges();
    SanitizeAppSettings(&settings);

    bool settingsOkay = true;
    if (force) {
      std::vector<uint8_t> payload;
      settingsOkay = settings_detail::EncodeSettings(settings, &payload);
      if (settingsOkay) {
        uint32_t generation = settingsGeneration + 1;
        if (generation == 0)
          generation = 1;
        const storage::RecordStatus status = storage::RecordStore::WriteAtomic(
            paths.settings.c_str(), storage::RecordType::Settings,
            payload.empty() ? nullptr : payload.data(),
            static_cast<uint32_t>(payload.size()), generation);
        settingsOkay = status == storage::RecordStatus::Ok;
        if (settingsOkay)
          settingsGeneration = generation;
      }
    }

    const storage::RecordStatus stateStatus = readerState.Flush(paths, force);
    return settingsOkay && storage::RecordStatusSucceeded(stateStatus);
  }

  AppSettings settings;
  BookProgress progress;
  storage::PersistencePaths paths;
  storage::ReaderStateStore readerState;
  BookProgress legacySnapshot;
  bool legacySnapshotValid;
  uint32_t settingsGeneration;
};
