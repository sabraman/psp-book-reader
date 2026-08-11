#pragma once

#include <cstddef>
#include <string>

// Platform-neutral EPUB package primitives.  These helpers deliberately do
// not depend on ZIP, SDL, or PSP headers so they can be exercised on a host.
namespace epub {

static const std::size_t kMaxInternalPathBytes = 512;
static const std::size_t kMaxFragmentBytes = 256;
static const std::size_t kMaxNavigationEntries = 8192;

struct ResolvedHref {
  std::string path;     // Normalized archive path, without query/fragment.
  std::string fragment; // Fragment retained exactly as supplied.
};

struct NavigationEntry {
  std::string title;
  std::string href;     // Normalized archive path, without fragment.
  std::string fragment; // Empty when the entry targets the whole resource.
  unsigned int depth;

  NavigationEntry() : depth(0) {}
};

// Normalize an EPUB-internal path.  Percent-encoded path bytes are decoded
// before traversal checks, so encoded dot-segments cannot escape the archive.
// Paths are case-sensitive and never resolved against the host filesystem.
bool NormalizeInternalPath(const std::string &raw, std::string *normalized);

// Resolve an EPUB href relative to the archive path of the containing item.
// Query strings are ignored for file lookup; fragments are retained for
// navigation.  Empty paths ("#anchor") resolve to baseFile.
bool ResolveHref(const std::string &baseFile, const std::string &href,
                 ResolvedHref *resolved);

} // namespace epub
