#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace storage {

// The record format is deliberately serialized field-by-field. None of the
// public C++ structs in this module are written to disk directly.
enum class RecordType : uint16_t {
  Unknown = 0,
  Settings = 1,
  Progress = 2,
  Bookmarks = 3,
};

enum class RecordStatus {
  Ok,
  Missing,
  NotNeeded,
  Invalid,
  TooLarge,
  Unsupported,
  BadArgument,
  IoError,
};

inline const char *RecordStatusName(RecordStatus status) {
  switch (status) {
  case RecordStatus::Ok:
    return "ok";
  case RecordStatus::Missing:
    return "missing";
  case RecordStatus::NotNeeded:
    return "not-needed";
  case RecordStatus::Invalid:
    return "invalid";
  case RecordStatus::TooLarge:
    return "too-large";
  case RecordStatus::Unsupported:
    return "unsupported";
  case RecordStatus::BadArgument:
    return "bad-argument";
  case RecordStatus::IoError:
    return "io-error";
  }
  return "unknown";
}

inline bool RecordStatusSucceeded(RecordStatus status) {
  return status == RecordStatus::Ok || status == RecordStatus::NotNeeded;
}

struct PersistencePaths {
  std::string settings;
  std::string progress;
  std::string bookmarks;

  PersistencePaths()
      : settings("config.bin"), progress("progress.bin"),
        bookmarks("bookmarks.bin") {}

  PersistencePaths(const char *settingsPath, const char *progressPath,
                   const char *bookmarksPath = nullptr)
      : settings(settingsPath ? settingsPath : ""),
        progress(progressPath ? progressPath : ""),
        bookmarks(bookmarksPath ? bookmarksPath : "") {}

  bool HasSettings() const { return !settings.empty(); }
  bool HasProgress() const { return !progress.empty(); }
  bool HasBookmarks() const { return !bookmarks.empty(); }
};

struct RecordData {
  RecordType type;
  uint16_t version;
  uint32_t generation;
  std::vector<uint8_t> payload;

  RecordData() : type(RecordType::Unknown), version(0), generation(0) {}

  void Clear() {
    type = RecordType::Unknown;
    version = 0;
    generation = 0;
    payload.clear();
  }
};

namespace wire {

static const uint16_t kRecordVersion = 1;
static const uint32_t kMaxRecordPayload = 128u * 1024u;
static const size_t kRecordHeaderBytes = 20;

inline uint16_t ReadU16(const uint8_t *bytes) {
  return static_cast<uint16_t>(bytes[0]) |
         static_cast<uint16_t>(static_cast<uint16_t>(bytes[1]) << 8);
}

inline uint32_t ReadU32(const uint8_t *bytes) {
  return static_cast<uint32_t>(bytes[0]) |
         (static_cast<uint32_t>(bytes[1]) << 8) |
         (static_cast<uint32_t>(bytes[2]) << 16) |
         (static_cast<uint32_t>(bytes[3]) << 24);
}

inline uint64_t ReadU64(const uint8_t *bytes) {
  uint64_t value = 0;
  for (unsigned int i = 0; i < 8; ++i)
    value |= static_cast<uint64_t>(bytes[i]) << (i * 8);
  return value;
}

inline void WriteU16(uint8_t *bytes, uint16_t value) {
  bytes[0] = static_cast<uint8_t>(value & 0xffu);
  bytes[1] = static_cast<uint8_t>((value >> 8) & 0xffu);
}

inline void WriteU32(uint8_t *bytes, uint32_t value) {
  bytes[0] = static_cast<uint8_t>(value & 0xffu);
  bytes[1] = static_cast<uint8_t>((value >> 8) & 0xffu);
  bytes[2] = static_cast<uint8_t>((value >> 16) & 0xffu);
  bytes[3] = static_cast<uint8_t>((value >> 24) & 0xffu);
}

inline void WriteU64(uint8_t *bytes, uint64_t value) {
  for (unsigned int i = 0; i < 8; ++i)
    bytes[i] = static_cast<uint8_t>((value >> (i * 8)) & 0xffu);
}

inline uint32_t Crc32Update(uint32_t crc, const uint8_t *bytes,
                            size_t length) {
  for (size_t i = 0; i < length; ++i) {
    crc ^= bytes[i];
    for (unsigned int bit = 0; bit < 8; ++bit) {
      const uint32_t mask = static_cast<uint32_t>(-(crc & 1u));
      crc = (crc >> 1) ^ (0xedb88320u & mask);
    }
  }
  return crc;
}

inline uint32_t Crc32(const uint8_t *headerWithoutChecksum,
                      const uint8_t *payload, size_t payloadLength) {
  uint32_t crc = Crc32Update(0xffffffffu, headerWithoutChecksum, 16);
  crc = Crc32Update(crc, payload, payloadLength);
  return ~crc;
}

class ByteWriter {
public:
  explicit ByteWriter(size_t reserveBytes = 0) {
    if (reserveBytes != 0)
      bytes_.reserve(reserveBytes);
  }

  void PutU8(uint8_t value) { bytes_.push_back(value); }

  void PutU16(uint16_t value) {
    uint8_t encoded[2];
    WriteU16(encoded, value);
    PutBytes(encoded, sizeof(encoded));
  }

  void PutU32(uint32_t value) {
    uint8_t encoded[4];
    WriteU32(encoded, value);
    PutBytes(encoded, sizeof(encoded));
  }

  void PutI32(int32_t value) { PutU32(static_cast<uint32_t>(value)); }

  void PutU64(uint64_t value) {
    uint8_t encoded[8];
    WriteU64(encoded, value);
    PutBytes(encoded, sizeof(encoded));
  }

  void PutBytes(const void *bytes, size_t length) {
    if (length == 0)
      return;
    const uint8_t *begin = static_cast<const uint8_t *>(bytes);
    bytes_.insert(bytes_.end(), begin, begin + length);
  }

  void PutFixedText(const char *text, size_t fieldBytes) {
    if (fieldBytes == 0)
      return;
    const size_t length = text ? std::strlen(text) : 0;
    const size_t copied = length < fieldBytes ? length : fieldBytes;
    PutBytes(text, copied);
    for (size_t i = copied; i < fieldBytes; ++i)
      PutU8(0);
  }

  const std::vector<uint8_t> &Bytes() const { return bytes_; }

private:
  std::vector<uint8_t> bytes_;
};

class ByteReader {
public:
  ByteReader(const uint8_t *bytes, size_t length)
      : bytes_(bytes), length_(length), offset_(0) {}

  bool ReadU8(uint8_t *value) {
    if (!value || Remaining() < 1)
      return false;
    *value = bytes_[offset_++];
    return true;
  }

  bool ReadU16(uint16_t *value) {
    if (!value || Remaining() < 2)
      return false;
    *value = ReadU16LE(bytes_ + offset_);
    offset_ += 2;
    return true;
  }

  bool ReadU32(uint32_t *value) {
    if (!value || Remaining() < 4)
      return false;
    *value = ReadU32(bytes_ + offset_);
    offset_ += 4;
    return true;
  }

  bool ReadI32(int32_t *value) {
    uint32_t encoded = 0;
    if (!value || !ReadU32(&encoded))
      return false;
    *value = static_cast<int32_t>(encoded);
    return true;
  }

  bool ReadU64(uint64_t *value) {
    if (!value || Remaining() < 8)
      return false;
    *value = ReadU64LE(bytes_ + offset_);
    offset_ += 8;
    return true;
  }

  bool ReadBytes(void *destination, size_t length) {
    if ((length != 0 && !destination) || Remaining() < length)
      return false;
    if (length != 0)
      std::memcpy(destination, bytes_ + offset_, length);
    offset_ += length;
    return true;
  }

  bool ReadFixedText(char *destination, size_t fieldBytes,
                     bool allowEmpty = true) {
    if (!destination || fieldBytes == 0 || Remaining() < fieldBytes)
      return false;
    if (!ReadBytes(destination, fieldBytes))
      return false;
    const void *terminator = std::memchr(destination, 0, fieldBytes);
    if (!terminator)
      return false;
    if (!allowEmpty && destination[0] == '\0')
      return false;
    return true;
  }

  size_t Remaining() const { return offset_ <= length_ ? length_ - offset_ : 0; }

private:
  static uint16_t ReadU16LE(const uint8_t *bytes) {
    return wire::ReadU16(bytes);
  }

  static uint32_t ReadU32(const uint8_t *bytes) {
    return wire::ReadU32(bytes);
  }

  static uint64_t ReadU64LE(const uint8_t *bytes) {
    return wire::ReadU64(bytes);
  }

  const uint8_t *bytes_;
  size_t length_;
  size_t offset_;
};

} // namespace wire

class RecordStore {
public:
  static RecordStatus Read(const char *path, RecordType expectedType,
                           RecordData *out) {
    if (!path || path[0] == '\0' || !out || expectedType == RecordType::Unknown)
      return RecordStatus::BadArgument;

    out->Clear();
    FILE *file = std::fopen(path, "rb");
    if (!file)
      return RecordStatus::Missing;

    uint8_t header[wire::kRecordHeaderBytes];
    const size_t headerRead = std::fread(header, 1, sizeof(header), file);
    if (headerRead != sizeof(header)) {
      std::fclose(file);
      return RecordStatus::Invalid;
    }

    if (header[0] != 'P' || header[1] != 'S' || header[2] != 'P' ||
        header[3] != 'R') {
      std::fclose(file);
      return RecordStatus::Invalid;
    }

    const uint16_t version = wire::ReadU16(header + 4);
    const uint16_t type = wire::ReadU16(header + 6);
    const uint32_t payloadLength = wire::ReadU32(header + 8);
    const uint32_t generation = wire::ReadU32(header + 12);
    const uint32_t expectedChecksum = wire::ReadU32(header + 16);

    if (version != wire::kRecordVersion)
      return CloseWithStatus(file, RecordStatus::Unsupported);
    if (type != static_cast<uint16_t>(expectedType))
      return CloseWithStatus(file, RecordStatus::Invalid);
    if (payloadLength > wire::kMaxRecordPayload)
      return CloseWithStatus(file, RecordStatus::TooLarge);

    std::vector<uint8_t> payload(payloadLength);
    if (payloadLength != 0 &&
        std::fread(payload.data(), 1, payloadLength, file) != payloadLength)
      return CloseWithStatus(file, RecordStatus::Invalid);

    const int trailing = std::fgetc(file);
    const bool readError = std::ferror(file) != 0;
    std::fclose(file);
    if (readError || trailing != EOF)
      return RecordStatus::Invalid;

    const uint32_t actualChecksum =
        wire::Crc32(header, payload.empty() ? nullptr : payload.data(),
                    payload.size());
    if (actualChecksum != expectedChecksum)
      return RecordStatus::Invalid;

    out->type = static_cast<RecordType>(type);
    out->version = version;
    out->generation = generation;
    out->payload.swap(payload);
    return RecordStatus::Ok;
  }

  static RecordStatus WriteAtomic(const char *path, RecordType type,
                                  const uint8_t *payload,
                                  uint32_t payloadLength,
                                  uint32_t generation = 0) {
    if (!path || path[0] == '\0' || type == RecordType::Unknown)
      return RecordStatus::BadArgument;
    if (payloadLength > wire::kMaxRecordPayload ||
        (payloadLength != 0 && !payload))
      return payloadLength > wire::kMaxRecordPayload ? RecordStatus::TooLarge
                                                      : RecordStatus::BadArgument;

    std::string temporary(path);
    temporary += ".tmp";

    uint8_t header[wire::kRecordHeaderBytes];
    header[0] = 'P';
    header[1] = 'S';
    header[2] = 'P';
    header[3] = 'R';
    wire::WriteU16(header + 4, wire::kRecordVersion);
    wire::WriteU16(header + 6, static_cast<uint16_t>(type));
    wire::WriteU32(header + 8, payloadLength);
    wire::WriteU32(header + 12, generation);
    const uint32_t checksum =
        wire::Crc32(header, payload, static_cast<size_t>(payloadLength));
    wire::WriteU32(header + 16, checksum);

    FILE *file = std::fopen(temporary.c_str(), "wb");
    if (!file)
      return RecordStatus::IoError;

    bool okay = std::fwrite(header, 1, sizeof(header), file) == sizeof(header);
    if (okay && payloadLength != 0)
      okay = std::fwrite(payload, 1, payloadLength, file) == payloadLength;
    if (okay)
      okay = std::fflush(file) == 0;
    const int closeResult = std::fclose(file);
    okay = okay && closeResult == 0;
    if (!okay) {
      std::remove(temporary.c_str());
      return RecordStatus::IoError;
    }

    // C rename is the portable replacement primitive available to PSPdev.
    // The old target is left in place if replacement fails.
    if (std::rename(temporary.c_str(), path) != 0)
      return RecordStatus::IoError;
    return RecordStatus::Ok;
  }

private:
  static RecordStatus CloseWithStatus(FILE *file, RecordStatus status) {
    if (file)
      std::fclose(file);
    return status;
  }
};

} // namespace storage
