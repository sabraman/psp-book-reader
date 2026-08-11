#include "settings_manager.h"
#include "storage/reader_state_store.h"
#include "storage/record_store.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

namespace {

std::string Join(const std::string &base, const char *name) {
  return base + "/" + name;
}

void WriteLegacySettings(const std::string &path, const AppSettings &settings) {
  uint8_t bytes[20] = {};
  uint32_t floatBits = 0;
  std::memcpy(&floatBits, &settings.fontScale, sizeof(floatBits));
  storage::wire::WriteU32(bytes, floatBits);
  storage::wire::WriteU32(bytes + 4, static_cast<uint32_t>(settings.theme));
  storage::wire::WriteU32(bytes + 8, static_cast<uint32_t>(settings.margin));
  storage::wire::WriteU32(bytes + 12, static_cast<uint32_t>(settings.spacing));
  bytes[16] = settings.showStatus ? 1 : 0;

  FILE *file = std::fopen(path.c_str(), "wb");
  assert(file != nullptr);
  assert(std::fwrite(bytes, 1, sizeof(bytes), file) == sizeof(bytes));
  assert(std::fclose(file) == 0);
}

void WriteLegacyProgress(const std::string &path, const char *bookPath,
                         int32_t chapter, int32_t word) {
  uint8_t bytes[264] = {};
  std::strncpy(reinterpret_cast<char *>(bytes), bookPath, 255);
  storage::wire::WriteU32(bytes + 256, static_cast<uint32_t>(chapter));
  storage::wire::WriteU32(bytes + 260, static_cast<uint32_t>(word));

  FILE *file = std::fopen(path.c_str(), "wb");
  assert(file != nullptr);
  assert(std::fwrite(bytes, 1, sizeof(bytes), file) == sizeof(bytes));
  assert(std::fclose(file) == 0);
}

void TestRecordChecksumAndTruncation(const std::string &root) {
  const std::string path = Join(root, "record.bin");
  const uint8_t payload[] = {1, 2, 3, 4, 5};
  assert(storage::RecordStore::WriteAtomic(
             path.c_str(), storage::RecordType::Settings, payload,
             static_cast<uint32_t>(sizeof(payload)), 9) ==
         storage::RecordStatus::Ok);

  storage::RecordData data;
  assert(storage::RecordStore::Read(path.c_str(), storage::RecordType::Settings,
                                    &data) == storage::RecordStatus::Ok);
  assert(data.version == storage::wire::kRecordVersion);
  assert(data.generation == 9);
  assert(data.payload.size() == sizeof(payload));
  assert(std::memcmp(data.payload.data(), payload, sizeof(payload)) == 0);

  FILE *file = std::fopen(path.c_str(), "r+b");
  assert(file != nullptr);
  assert(std::fseek(file, 20, SEEK_SET) == 0);
  const int original = std::fgetc(file);
  assert(original != EOF);
  assert(std::fseek(file, 20, SEEK_SET) == 0);
  assert(std::fputc(original ^ 0x01, file) != EOF);
  assert(std::fclose(file) == 0);
  assert(storage::RecordStore::Read(path.c_str(), storage::RecordType::Settings,
                                    &data) == storage::RecordStatus::Invalid);

  file = std::fopen(path.c_str(), "wb");
  assert(file != nullptr);
  const uint8_t truncated[] = {'P', 'S', 'P'};
  assert(std::fwrite(truncated, 1, sizeof(truncated), file) ==
         sizeof(truncated));
  assert(std::fclose(file) == 0);
  assert(storage::RecordStore::Read(path.c_str(), storage::RecordType::Settings,
                                    &data) == storage::RecordStatus::Invalid);
}

void TestSettingsProgressAndBookmarks(const std::string &root) {
  const storage::PersistencePaths paths(
      Join(root, "config.bin").c_str(), Join(root, "progress.bin").c_str(),
      Join(root, "bookmarks.bin").c_str());
  SettingsManager &manager = SettingsManager::Get();
  manager.ConfigurePaths(paths);
  manager.ResetInMemory();

  AppSettings &settings = manager.GetSettings();
  settings.fontScale = 9.0f;
  settings.theme = static_cast<Theme>(99);
  settings.margin = MarginPreset::WIDE;
  settings.spacing = SpacingPreset::TIGHT;
  settings.showStatus = true;

  assert(manager.SetProgress("books/one.epub", 2, 400, "chapter-2", 8,
                             0x1234u));
  assert(manager.SetProgress("books/two.epub", 4, 800));
  uint32_t bookmarkId = 0;
  assert(manager.AddBookmark("books/one.epub", 2, 410, "anchor", "A note",
                            &bookmarkId, 9, 0x1234u));
  assert(bookmarkId != 0);
  assert(manager.Save());

  assert(std::fopen((paths.settings + ".tmp").c_str(), "rb") == nullptr);
  assert(std::fopen((paths.progress + ".tmp").c_str(), "rb") == nullptr);
  assert(std::fopen((paths.bookmarks + ".tmp").c_str(), "rb") == nullptr);

  manager.ResetInMemory();
  assert(manager.Load(paths));
  assert(manager.GetSettings().fontScale == 1.0f);
  assert(manager.GetSettings().theme == Theme::NIGHT);
  assert(manager.GetSettings().margin == MarginPreset::WIDE);
  assert(manager.GetSettings().spacing == SpacingPreset::TIGHT);
  assert(manager.GetSettings().showStatus);

  const storage::BookProgressRecord *one =
      manager.GetReaderState().FindProgress("books/one.epub", 0x1234u);
  const storage::BookProgressRecord *two =
      manager.GetReaderState().FindProgress("books/two.epub");
  assert(one != nullptr && two != nullptr);
  assert(one->position.visibleOffset == 400);
  assert(std::strcmp(one->position.fragment, "chapter-2") == 0);
  assert(two->position.chapterIndex == 4);
  assert(manager.GetReaderState().BookmarkCount() == 1);
  const storage::BookmarkRecord *bookmark =
      manager.GetReaderState().FindBookmark(bookmarkId);
  assert(bookmark != nullptr);
  assert(std::strcmp(bookmark->label, "A note") == 0);
  assert(std::strcmp(manager.GetProgress().path, "books/two.epub") == 0);
}

void TestDebouncedFlush(const std::string &root) {
  const storage::PersistencePaths paths(
      "", Join(root, "debounced-progress.bin").c_str(),
      Join(root, "debounced-bookmarks.bin").c_str());
  storage::ReaderStateStore store;
  store.SetDebounceMs(100);
  assert(store.SetProgressAt("book.epub", 1, 20, "frag", -1, 0, 1000));
  assert(store.IsDirty());
  assert(store.FlushIfDue(paths, 1099) == storage::RecordStatus::NotNeeded);
  assert(store.FlushIfDue(paths, 1100) == storage::RecordStatus::Ok);
  assert(!store.IsDirty());

  storage::ReaderStateStore reloaded;
  assert(reloaded.Load(paths) == storage::RecordStatus::Ok);
  assert(reloaded.FindProgress("book.epub") != nullptr);
}

void TestLegacyMigration(const std::string &root) {
  const std::string settingsPath = Join(root, "legacy-config.bin");
  const std::string progressPath = Join(root, "legacy-progress.bin");
  const storage::PersistencePaths paths(settingsPath.c_str(),
                                        progressPath.c_str(), "");
  AppSettings legacySettings;
  legacySettings.fontScale = 1.8f;
  legacySettings.theme = Theme::SEPIA;
  legacySettings.margin = MarginPreset::NARROW;
  legacySettings.spacing = SpacingPreset::LOOSE;
  legacySettings.showStatus = true;
  WriteLegacySettings(settingsPath, legacySettings);
  WriteLegacyProgress(progressPath, "books/legacy.epub", 3, 77);

  SettingsManager &manager = SettingsManager::Get();
  manager.ConfigurePaths(paths);
  manager.ResetInMemory();
  assert(manager.Load());
  assert(manager.GetSettings().fontScale == 1.8f);
  assert(manager.GetSettings().theme == Theme::SEPIA);
  assert(std::strcmp(manager.GetProgress().path, "books/legacy.epub") == 0);
  assert(manager.GetProgress().chapterIndex == 3);
  assert(manager.GetProgress().wordIndex == 77);
  assert(manager.Save());

  storage::RecordData data;
  assert(storage::RecordStore::Read(settingsPath.c_str(),
                                    storage::RecordType::Settings,
                                    &data) == storage::RecordStatus::Ok);
  assert(storage::RecordStore::Read(progressPath.c_str(),
                                    storage::RecordType::Progress,
                                    &data) == storage::RecordStatus::Ok);
}

void TestLegacySiblingMigration(const std::string &root) {
  const std::string dataRoot = Join(root, "data");
  assert(mkdir(dataRoot.c_str(), 0700) == 0);
  const std::string legacySettings = Join(root, "config.bin");
  const std::string legacyProgress = Join(root, "progress.bin");
  const std::string settingsPath = Join(dataRoot, "settings.bin");
  const std::string progressPath = Join(dataRoot, "progress.bin");
  const storage::PersistencePaths paths(settingsPath.c_str(),
                                         progressPath.c_str(), "");

  AppSettings settings;
  settings.fontScale = 1.4f;
  settings.theme = Theme::LIGHT;
  WriteLegacySettings(legacySettings, settings);
  WriteLegacyProgress(legacyProgress, "books/old.epub", 5, 12);

  SettingsManager &manager = SettingsManager::Get();
  manager.ConfigurePaths(paths);
  manager.ResetInMemory();
  assert(manager.Load());
  assert(manager.GetSettings().fontScale == 1.4f);
  assert(manager.GetProgress().chapterIndex == 5);
  assert(manager.Save());

  storage::RecordData data;
  assert(storage::RecordStore::Read(settingsPath.c_str(),
                                    storage::RecordType::Settings,
                                    &data) == storage::RecordStatus::Ok);
  assert(storage::RecordStore::Read(progressPath.c_str(),
                                    storage::RecordType::Progress,
                                    &data) == storage::RecordStatus::Ok);
  std::remove(legacySettings.c_str());
  std::remove(legacyProgress.c_str());
  std::remove(settingsPath.c_str());
  std::remove(progressPath.c_str());
  assert(rmdir(dataRoot.c_str()) == 0);
}

} // namespace

int main() {
  char directory[] = "/tmp/pspepub-persistence-XXXXXX";
  char *rootValue = mkdtemp(directory);
  assert(rootValue != nullptr);
  const std::string root(rootValue);

  TestRecordChecksumAndTruncation(root);
  TestSettingsProgressAndBookmarks(root);
  TestDebouncedFlush(root);
  TestLegacyMigration(root);
  TestLegacySiblingMigration(root);

  const std::string names[] = {
      "record.bin",          "config.bin",          "progress.bin",
      "bookmarks.bin",       "debounced-progress.bin",
      "debounced-bookmarks.bin", "legacy-config.bin",
      "legacy-progress.bin",
  };
  for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
    std::remove(Join(root, names[i].c_str()).c_str());
    std::remove((Join(root, names[i].c_str()) + ".tmp").c_str());
  }
  assert(rmdir(root.c_str()) == 0);
  std::puts("persistence tests passed");
  return 0;
}
