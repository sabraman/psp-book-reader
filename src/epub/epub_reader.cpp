#include "epub_reader.h"

#include "miniz.h"
#include "pugixml.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <new>
#include <string>
#include <vector>

namespace {

// These limits are deliberately conservative for the PSP Go.  They bound
// every allocation made by this translation unit; miniz itself still owns the
// archive central directory allocation performed during Open().
static const size_t kMaxContainerBytes = 64 * 1024;
static const size_t kMaxPackageBytes = 1024 * 1024;
static const size_t kMaxNavigationBytes = 1024 * 1024;
static const size_t kMaxChapterBytes = 4 * 1024 * 1024;
static const size_t kMaxCoverBytes = 2 * 1024 * 1024;
static const size_t kMaxGenericEntryBytes = 8 * 1024 * 1024;
static const size_t kMaxCompressedEntryBytes = 16 * 1024 * 1024;
static const size_t kMaxManifestItems = 4096;
static const size_t kMaxSpineItems = 4096;
static const size_t kMaxMetadataTextBytes = 4096;
static const size_t kMaxIdBytes = 128;
static const size_t kMaxMediaTypeBytes = 128;
static const size_t kMaxPropertiesBytes = 512;
static const size_t kMaxTitleBytes = 256;
static const size_t kMaxIdentifierBytes = 256;
static const size_t kMaxXmlDepth = 128;

static bool IsHexDigit(char value) {
  return (value >= '0' && value <= '9') ||
         (value >= 'a' && value <= 'f') || (value >= 'A' && value <= 'F');
}

static unsigned char HexValue(char value) {
  if (value >= '0' && value <= '9')
    return static_cast<unsigned char>(value - '0');
  if (value >= 'a' && value <= 'f')
    return static_cast<unsigned char>(value - 'a' + 10);
  return static_cast<unsigned char>(value - 'A' + 10);
}

static bool PercentDecode(const std::string &input, std::string *output) {
  if (!output)
    return false;
  output->clear();
  if (input.size() > epub::kMaxInternalPathBytes * 4)
    return false;

  output->reserve(input.size());
  for (size_t i = 0; i < input.size(); ++i) {
    unsigned char byte = static_cast<unsigned char>(input[i]);
    if (input[i] == '%') {
      if (i + 2 >= input.size() || !IsHexDigit(input[i + 1]) ||
          !IsHexDigit(input[i + 2])) {
        return false;
      }
      byte = static_cast<unsigned char>((HexValue(input[i + 1]) << 4) |
                                        HexValue(input[i + 2]));
      i += 2;
    }
    if (byte == 0 || byte < 0x20 || byte == 0x7f)
      return false;
    output->push_back(static_cast<char>(byte));
  }
  return true;
}

static bool ContainsEncodedDot(const std::string &input) {
  for (size_t i = 0; i + 2 < input.size(); ++i) {
    if (input[i] != '%')
      continue;
    const char first = static_cast<char>(std::tolower(
        static_cast<unsigned char>(input[i + 1])));
    const char second = static_cast<char>(std::tolower(
        static_cast<unsigned char>(input[i + 2])));
    if (first == '2' && second == 'e')
      return true;
  }
  return false;
}

static bool IsXmlWhitespace(char value) {
  return value == ' ' || value == '\t' || value == '\r' || value == '\n';
}

static std::string TrimAndCollapse(const std::string &input,
                                   size_t maxBytes) {
  std::string output;
  output.reserve(std::min(input.size(), maxBytes));
  bool pendingSpace = false;
  for (size_t i = 0; i < input.size() && output.size() < maxBytes; ++i) {
    const char value = input[i];
    if (IsXmlWhitespace(value)) {
      if (!output.empty())
        pendingSpace = true;
      continue;
    }
    if (pendingSpace && output.size() < maxBytes) {
      output.push_back(' ');
      pendingSpace = false;
    }
    if (output.size() < maxBytes)
      output.push_back(value);
  }
  return output;
}

static bool EqualsIgnoreCase(const std::string &left, const char *right) {
  if (!right)
    return false;
  const size_t rightLength = strlen(right);
  if (left.size() != rightLength)
    return false;
  for (size_t i = 0; i < rightLength; ++i) {
    if (std::tolower(static_cast<unsigned char>(left[i])) !=
        std::tolower(static_cast<unsigned char>(right[i]))) {
      return false;
    }
  }
  return true;
}

static bool HasToken(const std::string &value, const char *token) {
  if (!token || !*token)
    return false;
  size_t begin = 0;
  while (begin < value.size()) {
    while (begin < value.size() &&
           std::isspace(static_cast<unsigned char>(value[begin]))) {
      ++begin;
    }
    size_t end = begin;
    while (end < value.size() &&
           !std::isspace(static_cast<unsigned char>(value[end]))) {
      ++end;
    }
    if (end > begin && strlen(token) == end - begin) {
      bool matches = true;
      for (size_t i = 0; i < end - begin; ++i) {
        if (std::tolower(static_cast<unsigned char>(value[begin + i])) !=
            std::tolower(static_cast<unsigned char>(token[i]))) {
          matches = false;
          break;
        }
      }
      if (matches)
        return true;
    }
    begin = end;
  }
  return false;
}

static bool ContainsIgnoreCase(const std::string &value, const char *needle) {
  if (!needle || !*needle)
    return false;
  std::string loweredValue(value);
  std::string loweredNeedle(needle);
  for (size_t i = 0; i < loweredValue.size(); ++i)
    loweredValue[i] = static_cast<char>(std::tolower(
        static_cast<unsigned char>(loweredValue[i])));
  for (size_t i = 0; i < loweredNeedle.size(); ++i)
    loweredNeedle[i] = static_cast<char>(std::tolower(
        static_cast<unsigned char>(loweredNeedle[i])));
  return loweredValue.find(loweredNeedle) != std::string::npos;
}

static const char *LocalName(const char *qualifiedName) {
  if (!qualifiedName)
    return "";
  const char *colon = strrchr(qualifiedName, ':');
  return colon ? colon + 1 : qualifiedName;
}

static bool NameIs(const pugi::xml_node &node, const char *localName) {
  return localName && strcmp(LocalName(node.name()), localName) == 0;
}

static const char *AttributeValueLocal(const pugi::xml_node &node,
                                       const char *localName) {
  if (!localName)
    return "";
  for (pugi::xml_attribute attribute = node.first_attribute(); attribute;
       attribute = attribute.next_attribute()) {
    if (strcmp(LocalName(attribute.name()), localName) == 0)
      return attribute.value();
  }
  return "";
}

static pugi::xml_node ChildByLocalName(const pugi::xml_node &parent,
                                       const char *localName) {
  for (pugi::xml_node child = parent.first_child(); child;
       child = child.next_sibling()) {
    if (NameIs(child, localName))
      return child;
  }
  return pugi::xml_node();
}

static pugi::xml_node FindDescendantByLocalName(const pugi::xml_node &parent,
                                                const char *localName,
                                                size_t depth = 0) {
  if (depth > kMaxXmlDepth)
    return pugi::xml_node();
  for (pugi::xml_node child = parent.first_child(); child;
       child = child.next_sibling()) {
    if (NameIs(child, localName))
      return child;
    pugi::xml_node result =
        FindDescendantByLocalName(child, localName, depth + 1);
    if (result)
      return result;
  }
  return pugi::xml_node();
}

static void CollectText(const pugi::xml_node &node, std::string *output,
                        size_t maxBytes, size_t depth = 0) {
  if (!output || output->size() >= maxBytes || depth > kMaxXmlDepth)
    return;
  for (pugi::xml_node child = node.first_child(); child;
       child = child.next_sibling()) {
    if (child.type() == pugi::node_pcdata || child.type() == pugi::node_cdata) {
      const char *value = child.value();
      if (value) {
        const size_t remaining = maxBytes - output->size();
        output->append(value, std::min(strlen(value), remaining));
      }
    } else {
      CollectText(child, output, maxBytes, depth + 1);
    }
    if (output->size() >= maxBytes)
      return;
  }
}

static std::string NodeText(const pugi::xml_node &node, size_t maxBytes) {
  std::string raw;
  CollectText(node, &raw, maxBytes);
  return TrimAndCollapse(raw, maxBytes);
}

static bool BoundedAttribute(const pugi::xml_node &node, const char *name,
                             size_t maxBytes, std::string *output) {
  if (!output)
    return false;
  const char *value = AttributeValueLocal(node, name);
  if (!value || !*value || strlen(value) > maxBytes)
    return false;
  output->assign(value);
  return true;
}

static bool AttributeEqualsIgnoreCase(const pugi::xml_node &node,
                                      const char *name, const char *expected,
                                      size_t maxBytes) {
  std::string value;
  return BoundedAttribute(node, name, maxBytes, &value) &&
         EqualsIgnoreCase(value, expected);
}

static void CopyCompatibility(char *destination, size_t capacity,
                              const std::string &value) {
  if (!destination || capacity == 0)
    return;
  size_t count = std::min(value.size(), capacity - 1);
  // Do not leave an incomplete UTF-8 sequence at the end of an adapter.
  while (count > 0) {
    size_t lead = count - 1;
    while (lead > 0 &&
           (static_cast<unsigned char>(value[lead]) & 0xc0) == 0x80) {
      --lead;
    }
    const unsigned char first = static_cast<unsigned char>(value[lead]);
    size_t width = 1;
    if ((first & 0xe0) == 0xc0)
      width = 2;
    else if ((first & 0xf0) == 0xe0)
      width = 3;
    else if ((first & 0xf8) == 0xf0)
      width = 4;
    if (width > count - lead)
      count = lead;
    else
      break;
  }
  if (count > 0)
    memcpy(destination, value.data(), count);
  destination[count] = '\0';
}

static uint32_t SaturateUint32(uint64_t value) {
  const uint64_t maximum =
      static_cast<uint64_t>(std::numeric_limits<uint32_t>::max());
  return value > maximum ? std::numeric_limits<uint32_t>::max()
                         : static_cast<uint32_t>(value);
}

static bool IsImageItem(const std::string &mediaType) {
  return mediaType.size() > 6 &&
         std::equal(mediaType.begin(), mediaType.begin() + 6, "image/",
                    [](char a, char b) {
                      return std::tolower(static_cast<unsigned char>(a)) ==
                             std::tolower(static_cast<unsigned char>(b));
                    });
}

struct ManifestItem {
  std::string id;
  std::string path;
  std::string fragment;
  std::string mediaType;
  std::string properties;
  bool isNav;
  bool isCoverImage;

  ManifestItem() : isNav(false), isCoverImage(false) {}
};

static bool FindZipEntry(mz_zip_archive *zip, const std::string &path,
                         mz_uint *outIndex,
                         mz_zip_archive_file_stat *outStat) {
  if (!zip || path.empty())
    return false;
  const int located = mz_zip_reader_locate_file(
      zip, path.c_str(), nullptr, MZ_ZIP_FLAG_CASE_SENSITIVE);
  if (located < 0)
    return false;
  const mz_uint index = static_cast<mz_uint>(located);
  mz_zip_archive_file_stat stat;
  memset(&stat, 0, sizeof(stat));
  if (!mz_zip_reader_file_stat(zip, index, &stat) || stat.m_is_directory ||
      stat.m_is_encrypted || !stat.m_is_supported) {
    return false;
  }
  // Do not trust a case-insensitive or truncated lookup result.
  if (strcmp(stat.m_filename, path.c_str()) != 0)
    return false;
  if (outIndex)
    *outIndex = index;
  if (outStat)
    *outStat = stat;
  return true;
}

static bool IsReadableCover(mz_zip_archive *zip, const std::string &path) {
  mz_zip_archive_file_stat stat;
  if (!FindZipEntry(zip, path, nullptr, &stat))
    return false;
  return stat.m_uncomp_size <= kMaxCoverBytes &&
         stat.m_comp_size <= kMaxCompressedEntryBytes;
}

static void AddUniqueCandidate(const std::string &candidate,
                               std::vector<std::string> *candidates) {
  if (!candidates || candidate.empty())
    return;
  if (std::find(candidates->begin(), candidates->end(), candidate) ==
      candidates->end()) {
    candidates->push_back(candidate);
  }
}

static void CollectNavNodes(const pugi::xml_node &node,
                            std::vector<pugi::xml_node> *nodes,
                            size_t depth = 0) {
  if (!nodes || nodes->size() >= 64 || depth > kMaxXmlDepth)
    return;
  for (pugi::xml_node child = node.first_child(); child;
       child = child.next_sibling()) {
    if (NameIs(child, "nav"))
      nodes->push_back(child);
    CollectNavNodes(child, nodes, depth + 1);
    if (nodes->size() >= 64)
      return;
  }
}

static pugi::xml_node FirstDirectChild(const pugi::xml_node &parent,
                                       const char *name) {
  return ChildByLocalName(parent, name);
}

static bool ParseNavList(const pugi::xml_node &list, const std::string &base,
                         unsigned int depth,
                         std::vector<epub::NavigationEntry> *entries,
                         size_t recursionDepth = 0) {
  if (!entries || recursionDepth > 64)
    return false;
  for (pugi::xml_node item = list.first_child(); item;
       item = item.next_sibling()) {
    if (!NameIs(item, "li"))
      continue;

    pugi::xml_node link = FirstDirectChild(item, "a");
    if (!link)
      link = FindDescendantByLocalName(item, "a");
    const char *href = AttributeValueLocal(link, "href");
    if (href && *href && strlen(href) <= epub::kMaxInternalPathBytes * 2 &&
        entries->size() < epub::kMaxNavigationEntries) {
      epub::ResolvedHref resolved;
      if (epub::ResolveHref(base, href, &resolved)) {
        epub::NavigationEntry entry;
        entry.title = NodeText(link, kMaxTitleBytes);
        if (entry.title.empty())
          entry.title = NodeText(item, kMaxTitleBytes);
        entry.href = resolved.path;
        entry.fragment = resolved.fragment;
        entry.depth = depth;
        entries->push_back(entry);
      }
    }

    for (pugi::xml_node child = item.first_child(); child;
         child = child.next_sibling()) {
      if (NameIs(child, "ol") &&
          !ParseNavList(child, base, depth + 1, entries,
                        recursionDepth + 1)) {
        return false;
      }
    }
  }
  return true;
}

static bool ParseEpub3Nav(mz_zip_archive *zip, const std::string &navPath,
                          std::vector<epub::NavigationEntry> *entries) {
  if (!entries)
    return false;
  entries->clear();

  std::vector<uint8_t> data;
  mz_zip_archive_file_stat stat;
  if (!FindZipEntry(zip, navPath, nullptr, &stat) ||
      stat.m_uncomp_size > kMaxNavigationBytes ||
      stat.m_comp_size > kMaxCompressedEntryBytes ||
      stat.m_uncomp_size > std::numeric_limits<size_t>::max()) {
    return false;
  }
  const size_t size = static_cast<size_t>(stat.m_uncomp_size);
  data.resize(size);
  if (size > 0 && !mz_zip_reader_extract_to_mem(
                     zip, mz_zip_reader_locate_file(
                              zip, navPath.c_str(), nullptr,
                              MZ_ZIP_FLAG_CASE_SENSITIVE),
                     data.data(), size, 0)) {
    return false;
  }

  pugi::xml_document document;
  if (!document.load_buffer(size ? data.data() : nullptr, size))
    return false;

  std::vector<pugi::xml_node> navNodes;
  CollectNavNodes(document, &navNodes);
  pugi::xml_node selected;
  for (size_t i = 0; i < navNodes.size(); ++i) {
    std::string type;
    BoundedAttribute(navNodes[i], "type", 256, &type);
    if (HasToken(type, "toc")) {
      selected = navNodes[i];
      break;
    }
  }
  if (!selected && !navNodes.empty())
    selected = navNodes[0];
  if (!selected)
    return false;

  pugi::xml_node list = FirstDirectChild(selected, "ol");
  if (!list)
    list = FindDescendantByLocalName(selected, "ol");
  if (!list || !ParseNavList(list, navPath, 0, entries) || entries->empty())
    return false;
  return true;
}

static bool ParseNcxPoints(const pugi::xml_node &parent,
                           const std::string &base,
                           std::vector<epub::NavigationEntry> *entries,
                           unsigned int depth, size_t recursionDepth = 0) {
  if (!entries || recursionDepth > 64)
    return false;
  for (pugi::xml_node point = parent.first_child(); point;
       point = point.next_sibling()) {
    if (!NameIs(point, "navPoint"))
      continue;
    pugi::xml_node content = ChildByLocalName(point, "content");
    const char *src = AttributeValueLocal(content, "src");
    if (src && *src && strlen(src) <= epub::kMaxInternalPathBytes * 2 &&
        entries->size() < epub::kMaxNavigationEntries) {
      epub::ResolvedHref resolved;
      if (epub::ResolveHref(base, src, &resolved)) {
        epub::NavigationEntry entry;
        entry.title = NodeText(FindDescendantByLocalName(point, "text"),
                               kMaxTitleBytes);
        entry.href = resolved.path;
        entry.fragment = resolved.fragment;
        entry.depth = depth;
        entries->push_back(entry);
      }
    }
    if (!ParseNcxPoints(point, base, entries, depth + 1,
                        recursionDepth + 1)) {
      return false;
    }
  }
  return true;
}

static bool ParseNcx(mz_zip_archive *zip, const std::string &ncxPath,
                     std::vector<epub::NavigationEntry> *entries) {
  if (!entries)
    return false;
  entries->clear();

  mz_zip_archive_file_stat stat;
  if (!FindZipEntry(zip, ncxPath, nullptr, &stat) ||
      stat.m_uncomp_size > kMaxNavigationBytes ||
      stat.m_comp_size > kMaxCompressedEntryBytes ||
      stat.m_uncomp_size > std::numeric_limits<size_t>::max()) {
    return false;
  }
  const int located = mz_zip_reader_locate_file(
      zip, ncxPath.c_str(), nullptr, MZ_ZIP_FLAG_CASE_SENSITIVE);
  if (located < 0)
    return false;
  const size_t size = static_cast<size_t>(stat.m_uncomp_size);
  std::vector<uint8_t> data(size);
  if (size > 0 && !mz_zip_reader_extract_to_mem(
                     zip, static_cast<mz_uint>(located), data.data(), size,
                     0)) {
    return false;
  }
  pugi::xml_document document;
  if (!document.load_buffer(size ? data.data() : nullptr, size))
    return false;
  pugi::xml_node navMap = FindDescendantByLocalName(document, "navMap");
  if (!navMap || !ParseNcxPoints(navMap, ncxPath, entries, 0) ||
      entries->empty()) {
    return false;
  }
  return true;
}

static bool ReadArchivePathText(mz_zip_archive *zip, const std::string &path,
                                size_t maxBytes,
                                std::vector<uint8_t> *data) {
  if (!zip || !data)
    return false;
  mz_zip_archive_file_stat stat;
  if (!FindZipEntry(zip, path, nullptr, &stat) ||
      stat.m_uncomp_size > maxBytes ||
      stat.m_comp_size > kMaxCompressedEntryBytes ||
      stat.m_uncomp_size > std::numeric_limits<size_t>::max()) {
    return false;
  }
  const int located = mz_zip_reader_locate_file(
      zip, path.c_str(), nullptr, MZ_ZIP_FLAG_CASE_SENSITIVE);
  if (located < 0)
    return false;
  const size_t size = static_cast<size_t>(stat.m_uncomp_size);
  data->assign(size, 0);
  if (size == 0)
    return true;
  return mz_zip_reader_extract_to_mem(zip, static_cast<mz_uint>(located),
                                     data->data(), size, 0) != 0;
}

} // namespace

namespace epub {

bool NormalizeInternalPath(const std::string &raw, std::string *normalized) {
  if (!normalized)
    return false;
  normalized->clear();
  if (raw.empty() || raw.size() > kMaxInternalPathBytes * 4)
    return false;
  // Encoded dot segments are rejected instead of being silently reinterpreted
  // as a different archive path. Raw dot segments are normalized below when
  // they remain inside the archive root.
  if (ContainsEncodedDot(raw))
    return false;

  std::string decoded;
  if (!PercentDecode(raw, &decoded) || decoded.empty())
    return false;
  std::replace(decoded.begin(), decoded.end(), '\\', '/');
  if (decoded.empty() || decoded[0] == '/')
    return false;
  if (decoded.size() >= 2 &&
      std::isalpha(static_cast<unsigned char>(decoded[0])) &&
      decoded[1] == ':') {
    return false;
  }

  std::vector<std::string> segments;
  size_t begin = 0;
  while (begin <= decoded.size()) {
    const size_t end = decoded.find('/', begin);
    const size_t length = end == std::string::npos ? decoded.size() - begin
                                                    : end - begin;
    const std::string segment = decoded.substr(begin, length);
    if (!segment.empty() && segment != ".") {
      if (segment == "..") {
        if (segments.empty())
          return false;
        segments.pop_back();
      } else {
        if (segments.empty() && segment.find(':') != std::string::npos)
          return false;
        segments.push_back(segment);
      }
    }
    if (end == std::string::npos)
      break;
    begin = end + 1;
  }

  if (segments.empty())
    return false;
  size_t total = 0;
  for (size_t i = 0; i < segments.size(); ++i)
    total += segments[i].size() + (i ? 1 : 0);
  if (total == 0 || total > kMaxInternalPathBytes)
    return false;

  normalized->reserve(total);
  for (size_t i = 0; i < segments.size(); ++i) {
    if (i)
      normalized->push_back('/');
    normalized->append(segments[i]);
  }
  return true;
}

static bool ResolveRelativePath(const std::string &base,
                                const std::string &rawPath,
                                std::string *resolved) {
  if (!resolved || rawPath.empty())
    return false;
  if (ContainsEncodedDot(rawPath))
    return false;
  std::string decoded;
  if (!PercentDecode(rawPath, &decoded) || decoded.empty())
    return false;
  std::replace(decoded.begin(), decoded.end(), '\\', '/');
  if (decoded[0] == '/')
    return false;

  std::vector<std::string> segments;
  size_t baseBegin = 0;
  while (baseBegin <= base.size()) {
    const size_t baseEnd = base.find('/', baseBegin);
    const size_t length = baseEnd == std::string::npos
                              ? base.size() - baseBegin
                              : baseEnd - baseBegin;
    if (length > 0)
      segments.push_back(base.substr(baseBegin, length));
    if (baseEnd == std::string::npos)
      break;
    baseBegin = baseEnd + 1;
  }

  bool firstHrefSegment = true;
  size_t begin = 0;
  while (begin <= decoded.size()) {
    const size_t end = decoded.find('/', begin);
    const size_t length = end == std::string::npos ? decoded.size() - begin
                                                    : end - begin;
    const std::string segment = decoded.substr(begin, length);
    if (!segment.empty() && segment != ".") {
      if (segment == "..") {
        if (segments.empty())
          return false;
        segments.pop_back();
      } else {
        if (firstHrefSegment && segment.find(':') != std::string::npos)
          return false;
        segments.push_back(segment);
      }
    }
    firstHrefSegment = false;
    if (end == std::string::npos)
      break;
    begin = end + 1;
  }

  if (segments.empty())
    return false;
  size_t total = 0;
  for (size_t i = 0; i < segments.size(); ++i)
    total += segments[i].size() + (i ? 1 : 0);
  if (total == 0 || total > kMaxInternalPathBytes)
    return false;
  resolved->clear();
  resolved->reserve(total);
  for (size_t i = 0; i < segments.size(); ++i) {
    if (i)
      resolved->push_back('/');
    resolved->append(segments[i]);
  }
  return true;
}

bool ResolveHref(const std::string &baseFile, const std::string &href,
                 ResolvedHref *resolved) {
  if (!resolved)
    return false;
  resolved->path.clear();
  resolved->fragment.clear();

  std::string base;
  if (!NormalizeInternalPath(baseFile, &base))
    return false;
  if (href.size() > kMaxInternalPathBytes * 4 + kMaxFragmentBytes)
    return false;

  const size_t hash = href.find('#');
  const std::string fragment =
      hash == std::string::npos ? std::string() : href.substr(hash + 1);
  const std::string beforeFragment =
      hash == std::string::npos ? href : href.substr(0, hash);
  const size_t query = beforeFragment.find('?');
  const std::string hrefPath = query == std::string::npos
                                   ? beforeFragment
                                   : beforeFragment.substr(0, query);
  if (fragment.size() > kMaxFragmentBytes)
    return false;
  for (size_t i = 0; i < fragment.size(); ++i) {
    if (fragment[i] == '\0' || static_cast<unsigned char>(fragment[i]) < 0x20)
      return false;
  }

  if (hrefPath.empty()) {
    resolved->path = base;
  } else {
    if (hrefPath[0] == '/' || hrefPath[0] == '\\')
      return false;
    const size_t slash = base.find_last_of('/');
    const std::string directory =
        slash == std::string::npos ? std::string() : base.substr(0, slash);
    if (!ResolveRelativePath(directory, hrefPath, &resolved->path))
      return false;
  }
  resolved->fragment = fragment;
  return true;
}

} // namespace epub

EpubReader::EpubReader() : zipArchive(nullptr) { ResetMetadata(); }

EpubReader::~EpubReader() { Close(); }

void EpubReader::ResetMetadata() { metadata = EpubMetadata(); }

void EpubReader::SetError(const char *message) {
  lastError = message && *message ? message : "EPUB error";
}

bool EpubReader::Open(const char *path) {
  pspepub::LockGuard lock(archiveMutex);
  Close();
  if (!path || !*path) {
    SetError("empty EPUB path");
    return false;
  }

  try {
    mz_zip_archive *zip = new (std::nothrow) mz_zip_archive;
    if (!zip) {
      SetError("unable to allocate ZIP reader");
      return false;
    }
    mz_zip_zero_struct(zip);
    zipArchive = zip;
    if (!mz_zip_reader_init_file(zip, path, 0)) {
      Close();
      SetError("invalid or unreadable ZIP archive");
      return false;
    }

    std::string opfPath;
    if (!ReadContainerXml(opfPath)) {
      Close();
      SetError("EPUB container.xml has no usable package rootfile");
      return false;
    }

    std::vector<uint8_t> opfData;
    if (!ExtractBoundedText(opfPath, kMaxPackageBytes, &opfData)) {
      Close();
      SetError("EPUB package document is missing or too large");
      return false;
    }
    if (!ParseContentOpf(opfData.empty() ? nullptr : opfData.data(),
                         opfData.size(), opfPath)) {
      Close();
      SetError("EPUB package metadata, manifest, or spine is invalid");
      return false;
    }
    return true;
  } catch (...) {
    Close();
    SetError("EPUB parsing failed safely");
    return false;
  }
}

void EpubReader::Close() {
  pspepub::LockGuard lock(archiveMutex);
  if (zipArchive) {
    mz_zip_archive *zip = static_cast<mz_zip_archive *>(zipArchive);
    mz_zip_reader_end(zip);
    delete zip;
    zipArchive = nullptr;
  }
  ResetMetadata();
  lastError.clear();
}

bool EpubReader::ReadContainerXml(std::string &outPath) {
  outPath.clear();
  if (!zipArchive)
    return false;
  std::vector<uint8_t> data;
  const std::string containerPath("META-INF/container.xml");
  if (!ReadArchivePathText(static_cast<mz_zip_archive *>(zipArchive),
                           containerPath, kMaxContainerBytes, &data)) {
    return false;
  }

  pugi::xml_document document;
  if (!document.load_buffer(data.empty() ? nullptr : data.data(), data.size()))
    return false;
  pugi::xml_node container = FindDescendantByLocalName(document, "container");
  pugi::xml_node rootfiles = ChildByLocalName(container, "rootfiles");
  if (!rootfiles)
    return false;

  std::string fallback;
  for (pugi::xml_node rootfile = rootfiles.first_child(); rootfile;
       rootfile = rootfile.next_sibling()) {
    if (!NameIs(rootfile, "rootfile"))
      continue;
    const char *fullPath = AttributeValueLocal(rootfile, "full-path");
    if (!fullPath || !*fullPath || strlen(fullPath) > epub::kMaxInternalPathBytes)
      continue;
    std::string normalized;
    if (!epub::NormalizeInternalPath(TrimAndCollapse(fullPath, epub::kMaxInternalPathBytes),
                                     &normalized)) {
      continue;
    }
    if (!FindZipEntry(static_cast<mz_zip_archive *>(zipArchive), normalized,
                      nullptr, nullptr)) {
      continue;
    }
    if (AttributeEqualsIgnoreCase(rootfile, "media-type",
                                  "application/oebps-package+xml", 128)) {
      outPath = normalized;
      return true;
    }
    if (fallback.empty())
      fallback = normalized;
  }
  if (!fallback.empty()) {
    outPath = fallback;
    return true;
  }
  return false;
}

bool EpubReader::ParseContentOpf(const uint8_t *data, size_t size,
                                 const std::string &opfPath) {
  if (!data || size == 0 || opfPath.empty() || !zipArchive)
    return false;

  pugi::xml_document document;
  if (!document.load_buffer(data, size))
    return false;
  const pugi::xml_node package = FindDescendantByLocalName(document, "package");
  const pugi::xml_node metadataNode = ChildByLocalName(package, "metadata");
  const pugi::xml_node manifestNode = ChildByLocalName(package, "manifest");
  const pugi::xml_node spineNode = ChildByLocalName(package, "spine");
  if (!package || !metadataNode || !manifestNode || !spineNode)
    return false;

  EpubMetadata parsed;
  parsed.opfPath = opfPath;
  BoundedAttribute(package, "version", 32, &parsed.packageVersion);

  std::string coverId;
  for (pugi::xml_node child = metadataNode.first_child(); child;
       child = child.next_sibling()) {
    if (NameIs(child, "title") && parsed.titleValue.empty())
      parsed.titleValue = NodeText(child, kMaxMetadataTextBytes);
    else if (NameIs(child, "creator") && parsed.authorValue.empty())
      parsed.authorValue = NodeText(child, kMaxMetadataTextBytes);
    else if (NameIs(child, "language") && parsed.languageValue.empty())
      parsed.languageValue = NodeText(child, 32);
    else if (NameIs(child, "identifier") && parsed.identifier.empty())
      parsed.identifier = NodeText(child, kMaxIdentifierBytes);
    else if (NameIs(child, "meta")) {
      std::string name;
      std::string content;
      std::string property;
      BoundedAttribute(child, "name", 128, &name);
      BoundedAttribute(child, "content", kMaxMetadataTextBytes, &content);
      BoundedAttribute(child, "property", 256, &property);
      if (EqualsIgnoreCase(name, "cover") && content.size() <= kMaxIdBytes)
        coverId = content;
      if (ContainsIgnoreCase(property, "rendition:layout") &&
          EqualsIgnoreCase(content, "pre-paginated")) {
        parsed.fixedLayout = true;
      }
    }
  }
  if (parsed.titleValue.empty())
    parsed.titleValue = "Untitled";
  if (parsed.authorValue.empty())
    parsed.authorValue = "Unknown";
  if (parsed.languageValue.empty())
    parsed.languageValue = "und";

  std::map<std::string, ManifestItem> manifest;
  std::string navPath;
  std::string ncxPath;
  for (pugi::xml_node item = manifestNode.first_child(); item;
       item = item.next_sibling()) {
    if (!NameIs(item, "item"))
      continue;
    if (manifest.size() >= kMaxManifestItems)
      return false;

    ManifestItem parsedItem;
    if (!BoundedAttribute(item, "id", kMaxIdBytes, &parsedItem.id) ||
        !BoundedAttribute(item, "href", epub::kMaxInternalPathBytes * 2,
                          &parsedItem.path)) {
      continue;
    }
    epub::ResolvedHref resolved;
    if (!epub::ResolveHref(opfPath, parsedItem.path, &resolved))
      continue;
    parsedItem.path = resolved.path;
    parsedItem.fragment = resolved.fragment;
    if (!BoundedAttribute(item, "media-type", kMaxMediaTypeBytes,
                          &parsedItem.mediaType)) {
      parsedItem.mediaType.clear();
    }
    if (!BoundedAttribute(item, "properties", kMaxPropertiesBytes,
                          &parsedItem.properties)) {
      parsedItem.properties.clear();
    }
    parsedItem.isNav = HasToken(parsedItem.properties, "nav");
    parsedItem.isCoverImage = HasToken(parsedItem.properties, "cover-image");
    if (manifest.find(parsedItem.id) != manifest.end())
      return false;
    manifest[parsedItem.id] = parsedItem;

    if (parsedItem.isNav && navPath.empty())
      navPath = parsedItem.path;
    if (EqualsIgnoreCase(parsedItem.mediaType,
                         "application/x-dtbncx+xml") && ncxPath.empty())
      ncxPath = parsedItem.path;
  }

  const char *tocId = AttributeValueLocal(spineNode, "toc");
  if (tocId && *tocId && strlen(tocId) <= kMaxIdBytes) {
    std::map<std::string, ManifestItem>::const_iterator toc =
        manifest.find(tocId);
    if (toc != manifest.end())
      ncxPath = toc->second.path;
  }

  std::string guideCoverPath;
  const pugi::xml_node guide = ChildByLocalName(package, "guide");
  for (pugi::xml_node reference = guide.first_child(); reference;
       reference = reference.next_sibling()) {
    if (!NameIs(reference, "reference"))
      continue;
    std::string type;
    BoundedAttribute(reference, "type", 64, &type);
    const char *href = AttributeValueLocal(reference, "href");
    if (EqualsIgnoreCase(type, "cover") && href && *href &&
        strlen(href) <= epub::kMaxInternalPathBytes * 2) {
      epub::ResolvedHref resolved;
      if (epub::ResolveHref(opfPath, href, &resolved)) {
        guideCoverPath = resolved.path;
        break;
      }
    }
  }

  std::vector<epub::NavigationEntry> navigation;
  if (!navPath.empty()) {
    parsed.hasEpub3Nav = ParseEpub3Nav(static_cast<mz_zip_archive *>(zipArchive),
                                       navPath, &navigation);
  }
  // EPUB 3 nav is primary.  A missing or malformed nav document falls back to
  // the EPUB 2 NCX, including NCX files discovered through spine@toc.
  if (!parsed.hasEpub3Nav && !ncxPath.empty()) {
    ParseNcx(static_cast<mz_zip_archive *>(zipArchive), ncxPath, &navigation);
  }
  parsed.navigation = navigation;

  std::map<std::string, std::string> titleByPath;
  for (size_t i = 0; i < navigation.size(); ++i) {
    if (!navigation[i].href.empty() && !navigation[i].title.empty() &&
        titleByPath.find(navigation[i].href) == titleByPath.end()) {
      titleByPath[navigation[i].href] = navigation[i].title;
    }
  }

  size_t itemrefCount = 0;
  size_t linearCount = 0;
  for (pugi::xml_node itemref = spineNode.first_child(); itemref;
       itemref = itemref.next_sibling()) {
    if (!NameIs(itemref, "itemref"))
      continue;
    if (++itemrefCount > kMaxSpineItems)
      return false;
    const char *idref = AttributeValueLocal(itemref, "idref");
    if (!idref || !*idref || strlen(idref) > kMaxIdBytes)
      continue;
    std::map<std::string, ManifestItem>::const_iterator item =
        manifest.find(idref);
    if (item == manifest.end())
      continue;

    mz_zip_archive_file_stat stat;
    if (!FindZipEntry(static_cast<mz_zip_archive *>(zipArchive),
                      item->second.path, nullptr, &stat)) {
      continue;
    }

    ChapterInfo chapter;
    CopyCompatibility(chapter.id, sizeof(chapter.id), item->second.id);
    chapter.hrefPath = item->second.path;
    chapter.hrefFragment = item->second.fragment;
    chapter.mediaType = item->second.mediaType;
    chapter.compSize64 = stat.m_comp_size;
    chapter.uncompSize64 = stat.m_uncomp_size;
    chapter.zipOffset = SaturateUint32(stat.m_local_header_ofs);
    chapter.compSize = SaturateUint32(stat.m_comp_size);
    chapter.uncompSize = SaturateUint32(stat.m_uncomp_size);
    chapter.linear = !AttributeEqualsIgnoreCase(itemref, "linear", "no", 16);

    std::map<std::string, std::string>::const_iterator title =
        titleByPath.find(chapter.hrefPath);
    if (title != titleByPath.end()) {
      CopyCompatibility(chapter.title, sizeof(chapter.title), title->second);
    } else {
      char fallbackTitle[32];
      snprintf(fallbackTitle, sizeof(fallbackTitle),
               chapter.linear ? "Chapter %u" : "Supplement %u",
               static_cast<unsigned int>(linearCount + 1));
      CopyCompatibility(chapter.title, sizeof(chapter.title), fallbackTitle);
    }
    CopyCompatibility(chapter.href, sizeof(chapter.href), chapter.hrefPath);

    if (chapter.linear) {
      ++linearCount;
      parsed.spine.push_back(chapter);
    } else {
      parsed.nonLinearSpine.push_back(chapter);
    }
  }
  // The explicit policy is to exclude spine linear="no" items from normal
  // page-turn order while retaining them for TOC/direct navigation callers.
  if (parsed.spine.empty())
    return false;

  std::vector<std::string> coverCandidates;
  std::map<std::string, ManifestItem>::const_iterator explicitCover =
      manifest.find(coverId);
  if (explicitCover != manifest.end())
    AddUniqueCandidate(explicitCover->second.path, &coverCandidates);
  for (std::map<std::string, ManifestItem>::const_iterator item =
           manifest.begin();
       item != manifest.end(); ++item) {
    if (item->second.isCoverImage)
      AddUniqueCandidate(item->second.path, &coverCandidates);
  }
  AddUniqueCandidate(guideCoverPath, &coverCandidates);
  for (std::map<std::string, ManifestItem>::const_iterator item =
           manifest.begin();
       item != manifest.end(); ++item) {
    if (IsImageItem(item->second.mediaType) &&
        (ContainsIgnoreCase(item->second.id, "cover") ||
         ContainsIgnoreCase(item->second.path, "cover"))) {
      AddUniqueCandidate(item->second.path, &coverCandidates);
    }
  }
  for (std::map<std::string, ManifestItem>::const_iterator item =
           manifest.begin();
       item != manifest.end(); ++item) {
    if (IsImageItem(item->second.mediaType))
      AddUniqueCandidate(item->second.path, &coverCandidates);
  }
  for (size_t i = 0; i < coverCandidates.size(); ++i) {
    if (IsReadableCover(static_cast<mz_zip_archive *>(zipArchive),
                        coverCandidates[i])) {
      parsed.coverPath = coverCandidates[i];
      break;
    }
  }

  CopyCompatibility(parsed.title, sizeof(parsed.title), parsed.titleValue);
  CopyCompatibility(parsed.author, sizeof(parsed.author), parsed.authorValue);
  CopyCompatibility(parsed.language, sizeof(parsed.language),
                    parsed.languageValue);
  CopyCompatibility(parsed.coverHref, sizeof(parsed.coverHref),
                    parsed.coverPath);
  metadata = parsed;
  return true;
}

bool EpubReader::ExtractPathToBuffer(const std::string &path, void *buffer,
                                     size_t capacity, size_t maxBytes,
                                     size_t *outSize) const {
  pspepub::LockGuard lock(archiveMutex);
  if (outSize)
    *outSize = 0;
  if (!zipArchive || path.empty())
    return false;

  mz_zip_archive_file_stat stat;
  mz_uint index = 0;
  if (!FindZipEntry(static_cast<mz_zip_archive *>(zipArchive), path, &index,
                    &stat)) {
    return false;
  }
  if (stat.m_uncomp_size > maxBytes ||
      stat.m_comp_size > kMaxCompressedEntryBytes ||
      stat.m_uncomp_size > std::numeric_limits<size_t>::max()) {
    return false;
  }
  const size_t required = static_cast<size_t>(stat.m_uncomp_size);
  if (outSize)
    *outSize = required;
  if (required == 0)
    return true;
  if (!buffer || capacity < required)
    return false;
  return mz_zip_reader_extract_to_mem(static_cast<mz_zip_archive *>(zipArchive),
                                      index, buffer, required, 0) != 0;
}

bool EpubReader::ExtractBoundedText(const std::string &path, size_t maxBytes,
                                    std::vector<uint8_t> *out) const {
  pspepub::LockGuard lock(archiveMutex);
  if (!out)
    return false;
  out->clear();
  mz_zip_archive_file_stat stat;
  if (!zipArchive ||
      !FindZipEntry(static_cast<mz_zip_archive *>(zipArchive), path, nullptr,
                    &stat) ||
      stat.m_uncomp_size > maxBytes ||
      stat.m_comp_size > kMaxCompressedEntryBytes ||
      stat.m_uncomp_size > std::numeric_limits<size_t>::max()) {
    return false;
  }
  const size_t size = static_cast<size_t>(stat.m_uncomp_size);
  out->assign(size, 0);
  if (size == 0)
    return true;
  return ExtractPathToBuffer(path, out->data(), size, maxBytes, nullptr);
}

bool EpubReader::ReadEntry(const char *archivePath, void *buffer,
                           size_t capacity, size_t *outSize) const {
  if (!archivePath)
    return false;
  std::string normalized;
  if (!epub::NormalizeInternalPath(archivePath, &normalized))
    return false;
  return ExtractPathToBuffer(normalized, buffer, capacity,
                             kMaxGenericEntryBytes, outSize);
}

bool EpubReader::ReadChapter(int chapterIndex, void *buffer, size_t capacity,
                             size_t *outSize) const {
  if (outSize)
    *outSize = 0;
  if (chapterIndex < 0 ||
      static_cast<size_t>(chapterIndex) >= metadata.spine.size()) {
    return false;
  }
  const ChapterInfo &chapter = metadata.spine[chapterIndex];
  const std::string path = chapter.hrefPath.empty()
                               ? std::string(chapter.href)
                               : chapter.hrefPath;
  return ExtractPathToBuffer(path, buffer, capacity, kMaxChapterBytes,
                             outSize);
}

bool EpubReader::ReadCover(void *buffer, size_t capacity,
                           size_t *outSize) const {
  if (outSize)
    *outSize = 0;
  if (metadata.coverPath.empty())
    return false;
  return ExtractPathToBuffer(metadata.coverPath, buffer, capacity,
                             kMaxCoverBytes, outSize);
}

uint8_t *EpubReader::LoadChapter(int chapterIndex) {
  if (chapterIndex < 0 ||
      static_cast<size_t>(chapterIndex) >= metadata.spine.size()) {
    return nullptr;
  }
  const ChapterInfo &chapter = metadata.spine[chapterIndex];
  if (chapter.uncompSize64 > kMaxChapterBytes ||
      chapter.uncompSize64 >
          static_cast<uint64_t>(std::numeric_limits<size_t>::max() - 1)) {
    return nullptr;
  }
  const size_t size = static_cast<size_t>(chapter.uncompSize64);
  uint8_t *buffer = static_cast<uint8_t *>(malloc(size + 1));
  if (!buffer)
    return nullptr;
  size_t extracted = 0;
  if (!ReadChapter(chapterIndex, buffer, size, &extracted) ||
      extracted != size) {
    free(buffer);
    return nullptr;
  }
  buffer[size] = '\0';
  return buffer;
}

uint8_t *EpubReader::LoadCover(size_t *outSize) {
  if (outSize)
    *outSize = 0;
  if (metadata.coverPath.empty())
    return nullptr;

  size_t size = 0;
  // A null buffer is intentional here: ReadCover validates the stat and
  // reports the exact bounded allocation required without extracting.
  if (ReadCover(nullptr, 0, &size) && size == 0)
    return nullptr;
  if (size == 0 || size > kMaxCoverBytes ||
      size > std::numeric_limits<size_t>::max() - 1) {
    return nullptr;
  }
  uint8_t *buffer = static_cast<uint8_t *>(malloc(size));
  if (!buffer)
    return nullptr;
  size_t extracted = 0;
  if (!ReadCover(buffer, size, &extracted) || extracted != size) {
    free(buffer);
    return nullptr;
  }
  if (outSize)
    *outSize = size;
  return buffer;
}
