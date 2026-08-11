#pragma once

#include <string>

// Paths are resolved once at startup and then passed into storage/library
// components. Keeping this value type platform-neutral lets host tests exercise
// path behavior without PSP or SDL headers.
struct AppPaths {
  std::string root;
  std::string books;
  std::string fonts;
  std::string data;
  std::string settings;
  std::string progress;
  std::string bookmarks;
  std::string libraryCache;

  bool IsValid() const { return !root.empty() && !books.empty() && !fonts.empty(); }
};

std::string JoinAppPath(const std::string &base, const std::string &child);

// Resolve an application root from a launch argument when it names a path,
// otherwise use fallbackRoot. This deliberately does not assume that the
// process current directory is the directory containing EBOOT.PBP.
AppPaths ResolveAppPaths(const char *argv0, const char *fallbackRoot = ".");
