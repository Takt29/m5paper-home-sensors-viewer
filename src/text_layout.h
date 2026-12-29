#pragma once

#include <stddef.h>
#include <functional>
#include <string>
#include <vector>

// Returns the advance width in pixels of one UTF-8 character.
using CharWidth = std::function<int(const std::string&)>;

// Replaces characters the bundled font or 16-bit text renderer cannot draw.
std::string textForDisplay(const std::string& text);

// Wraps text into at most maxLines, preferring spaces, and ends with "…" if it does not fit.
std::vector<std::string> fitText(const std::string& text, int maxWidth, size_t maxLines,
                                 const CharWidth& width);
