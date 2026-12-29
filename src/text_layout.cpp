#include "text_layout.h"

#include <stdint.h>

static const char ELLIPSIS[] = "…";

// Length of the UTF-8 character at offset, or 0 if the bytes are not valid.
static size_t charLength(const std::string& text, size_t offset) {
    const uint8_t lead = static_cast<uint8_t>(text[offset]);
    const size_t length = lead < 0x80 ? 1 : (lead & 0xE0) == 0xC0 ? 2
                        : (lead & 0xF0) == 0xE0 ? 3 : (lead & 0xF8) == 0xF0 ? 4 : 0;
    if (length == 0 || length > text.size() - offset) return 0;
    for (size_t i = 1; i < length; ++i) {
        if ((static_cast<uint8_t>(text[offset + i]) & 0xC0) != 0x80) return 0;
    }
    return length;
}

// Closest ASCII letters for U+0100..U+017F. A space marks letters the font does have.
static const char LATIN_BASE[] =
    "    AaCcCcCcCcDd      EeEe  GgGgGgGgHhHh      IiIi  JjKkkLlLlLlL"
    "lLl  Nn  nNn        RrRrRrSsSsSsSsTtTtTt      Uu  UuWwYyYZzZzZzs";

static const char* const REPLACEMENTS[][2] = {
    {"Ĳ", "IJ"}, {"ĳ", "ij"},
    {"\xEF\xB8\x8F", ""}, {"\xE2\x80\x8B", ""}, {"\xE2\x80\x8D", ""},  // Invisible
};

static std::string drawable(const std::string& c) {
    if (c.size() == 4) return "□";  // The renderer handles 16-bit code points only.
    for (const auto& entry : REPLACEMENTS) {
        if (c == entry[0]) return entry[1];
    }
    if (c.size() == 2) {
        const int code = (static_cast<uint8_t>(c[0]) & 0x1F) << 6 | (static_cast<uint8_t>(c[1]) & 0x3F);
        if (code >= 0x100 && code < 0x180 && LATIN_BASE[code - 0x100] != ' ') {
            return std::string(1, LATIN_BASE[code - 0x100]);
        }
        if (code >= 0x300 && code < 0x370) return "";  // Combining accents
    }
    return c;
}

std::string textForDisplay(const std::string& text) {
    std::string out;
    bool space = false;
    for (size_t i = 0; i < text.size();) {
        const size_t length = charLength(text, i);
        if (length == 0) {
            ++i;
            continue;
        }
        const std::string c = text.substr(i, length);
        i += length;
        if (length == 1 && (static_cast<uint8_t>(c[0]) <= 0x20 || c[0] == 0x7F)) {
            space = !out.empty();  // Collapses line breaks and repeated spaces.
            continue;
        }
        const std::string shown = drawable(c);
        if (shown.empty()) continue;
        if (space) out += ' ';
        space = false;
        out += shown;
    }
    return out;
}

// Japanese lines must not start with these, nor end with an opening bracket.
static bool cannotStartLine(const std::string& c) {
    static const std::string MARKS =
        "ー、。，．・：；！？…〜々」』）】〕〉》”’ぁぃぅぇぉっゃゅょゎァィゥェォッャュョヮヵヶ),.:;!?]";
    return c != " " && MARKS.find(c) != std::string::npos;
}

static bool cannotEndLine(const std::string& c) {
    static const std::string MARKS = "「『（【〔〈《“‘([";
    return MARKS.find(c) != std::string::npos;
}

std::vector<std::string> fitText(const std::string& text, int maxWidth, size_t maxLines,
                                 const CharWidth& width) {
    struct Glyph {
        std::string text;
        int width;
    };
    std::vector<Glyph> glyphs;
    for (size_t i = 0; i < text.size();) {
        const size_t length = charLength(text, i);
        if (length == 0) {
            ++i;
            continue;
        }
        const std::string c = text.substr(i, length);
        glyphs.push_back({c, width(c)});
        i += length;
    }

    std::vector<std::string> lines;
    const int ellipsisWidth = width(ELLIPSIS);
    size_t start = 0;
    while (start < glyphs.size() && lines.size() < maxLines) {
        while (start < glyphs.size() && glyphs[start].text == " ") ++start;
        size_t end = start;
        int used = 0;
        size_t breakAt = 0;
        while (end < glyphs.size() && used + glyphs[end].width <= maxWidth) {
            used += glyphs[end].width;
            if (glyphs[end].text == " ") breakAt = end;
            ++end;
        }
        const bool finished = end == glyphs.size();
        const bool lastLine = lines.size() + 1 == maxLines;
        std::string suffix;
        if (!finished && lastLine) {
            while (end > start && used + ellipsisWidth > maxWidth) used -= glyphs[--end].width;
            while (end > start && glyphs[end - 1].text == " ") --end;
            suffix = ELLIPSIS;
        } else if (!finished) {
            // Do not split a Latin word, but Japanese text may break anywhere.
            const bool insideWord = end > start && glyphs[end].text.size() < 3 &&
                                    glyphs[end].text != " " && glyphs[end - 1].text.size() < 3;
            if (insideWord && breakAt > start) end = breakAt;
            size_t better = end;
            while (better > start && (cannotStartLine(glyphs[better].text) ||
                                      cannotEndLine(glyphs[better - 1].text))) --better;
            if (better > start) end = better;
            if (end == start) ++end;  // Always advance, even past an oversized glyph.
        }
        std::string line;
        for (size_t i = start; i < end; ++i) line += glyphs[i].text;
        while (!line.empty() && line.back() == ' ') line.pop_back();
        lines.push_back(line + suffix);
        start = end;
    }
    return lines;
}
