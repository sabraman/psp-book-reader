#include "storage/record_store.h"

// The record implementation is inline so the existing header-only PSP
// SettingsManager remains link-compatible with the current Makefile. This
// translation unit gives host/future builds a stable storage compilation
// boundary without introducing a second implementation.
