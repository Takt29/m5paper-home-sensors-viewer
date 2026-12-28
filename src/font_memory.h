#pragma once

#include <FS.h>

// Copies a file into the upper PSRAM, which malloc() cannot reach, and exposes it as a
// read-only file system. Reading a glyph from SPIFFS takes hundreds of milliseconds
// because every seek scans the file index; from here it takes microseconds.
// Use from one task only. False if the memory is unavailable or the copy failed.
bool fontMemoryLoad(fs::FS& source, const char* path);
fs::FS& fontMemory();
