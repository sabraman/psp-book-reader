#pragma once

#include <cstdarg>
#include <cstdio>

class DebugLogger {
public:
  static void Init(const char *path = nullptr);
  static void Log(const char *format, ...);
  static void Close();

private:
  static FILE *logFile;
};
