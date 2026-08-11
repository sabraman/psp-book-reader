#include "app_paths.h"

#include <cstddef>

namespace {

bool IsSeparator(char c) { return c == '/' || c == '\\'; }

std::string StripTrailingSeparators(const std::string &path) {
  if (path.empty())
    return path;

  std::size_t end = path.size();
  while (end > 1 && IsSeparator(path[end - 1]))
    --end;
  return path.substr(0, end);
}

std::string ParentDirectory(const std::string &path) {
  const std::string normalized = StripTrailingSeparators(path);
  const std::size_t slash = normalized.find_last_of("/\\");
  if (slash == std::string::npos)
    return std::string();
  if (slash == 0)
    return normalized.substr(0, 1);
  return normalized.substr(0, slash);
}

} // namespace

std::string JoinAppPath(const std::string &base, const std::string &child) {
  if (base.empty())
    return child;
  if (child.empty())
    return base;
  if (IsSeparator(base[base.size() - 1]))
    return base + child;
  return base + "/" + child;
}

AppPaths ResolveAppPaths(const char *argv0, const char *fallbackRoot) {
  std::string root = fallbackRoot ? fallbackRoot : ".";
  if (argv0 && argv0[0] != '\0') {
    const std::string executable(argv0);
    const std::string parent = ParentDirectory(executable);
    // A bare executable name is resolved by the process environment. A path
    // supplied by the launcher is more useful than an unrelated cwd.
    if (!parent.empty())
      root = parent;
  }

  root = StripTrailingSeparators(root);
  if (root.empty())
    root = ".";

  AppPaths paths;
  paths.root = root;
  paths.books = JoinAppPath(root, "books");
  paths.fonts = JoinAppPath(root, "fonts");
  paths.data = JoinAppPath(root, "data");
  paths.settings = JoinAppPath(paths.data, "settings.bin");
  paths.progress = JoinAppPath(paths.data, "progress.bin");
  paths.bookmarks = JoinAppPath(paths.data, "bookmarks.bin");
  paths.libraryCache = JoinAppPath(paths.data, "library.cache");
  return paths;
}
