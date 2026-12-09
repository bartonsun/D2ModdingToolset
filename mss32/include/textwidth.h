/*
 * This file is part of the modding toolset for Disciples 2.
 *
 * Text widths in the game's bitmap fonts (Interf\<name>.mft).
 *
 * Some boxes have a fixed number of lines: the merchant's item description
 * (a title, two lines and the offer under them) and a mage tower list entry
 * (four lines of 172 px).  Texts for them are chosen by their width in the font
 * they are drawn with, wrapped at spaces as the game does.  The game's small
 * font is only a few percent narrower than the normal one, so switching fonts
 * alone does not make a long text fit.
 */

#ifndef TEXTWIDTH_H
#define TEXTWIDTH_H

#include <array>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace hooks {

namespace text_width {

/** Advance of every CP1251 character in pixels, 0 for a missing glyph. */
using Font = std::array<std::uint8_t, 256>;

/**
 * .mft layout: "MFT\0", version, name length, name, height and two more
 * numbers, then for each of the 256 codes a presence byte and, for a present
 * glyph, its width, height, bitmap width, bytes per row and the 1-bit bitmap.
 */
inline bool parseFont(std::string_view data, Font& font)
{
    std::size_t at = 4;
    const auto read = [&data, &at](std::uint32_t& value) {
        if (data.size() < at + sizeof(value))
            return false;
        std::memcpy(&value, data.data() + at, sizeof(value));
        at += sizeof(value);
        return true;
    };

    std::uint32_t value{};
    if (data.substr(0, 4) != std::string_view{"MFT\0", 4} || !read(value) || !read(value)
        || data.size() - at < value)
        return false;
    at += value; // name
    for (int i = 0; i < 3; ++i) {
        if (!read(value))
            return false;
    }

    for (auto& advance : font) {
        advance = 0;
        if (at >= data.size())
            return false;
        if (!data[at++])
            continue;
        std::uint32_t width{}, height{}, bitmapWidth{}, rowBytes{};
        if (!read(width) || !read(height) || !read(bitmapWidth) || !read(rowBytes)
            || width > 255 || std::uint64_t{height} * rowBytes > data.size() - at)
            return false;
        at += height * rowBytes;
        advance = static_cast<std::uint8_t>(width);
    }
    return true;
}

inline int width(const Font& font, std::string_view text)
{
    int result = 0;
    for (const auto c : text)
        result += font[static_cast<unsigned char>(c)];
    return result;
}

/** Lines taken and the width of the last one. */
struct Lines
{
    int count{};
    int width{};
};

/**
 * `lines` continued with a plain `text` wrapped at spaces to `maxWidth`, as the
 * game does; a longer word takes a line alone.
 */
inline Lines wrap(const Font& font, std::string_view text, int maxWidth, Lines lines = {})
{
    const int space = font[' '];
    for (std::size_t begin = 0; begin <= text.size();) {
        auto end = text.find(' ', begin);
        if (end == std::string_view::npos)
            end = text.size();
        const int word = width(font, text.substr(begin, end - begin));
        if (lines.count == 0 || lines.width + space + word > maxWidth)
            lines = {lines.count + 1, word};
        else
            lines.width += space + word;
        begin = end + 1;
    }
    return lines;
}

inline int lineCount(const Font& font, std::string_view text, int maxWidth)
{
    return wrap(font, text, maxWidth).count;
}

/** True when `text` takes at most `lines` lines; without the font any text does. */
inline bool fits(const Font* font, std::string_view text, int maxWidth, int lines)
{
    return !font || lineCount(*font, text, maxWidth) <= lines;
}

} // namespace text_width

/** The font Interf\<name>.mft of the game, nullptr when it cannot be read. */
const text_width::Font* interfaceFont(const char* name);

} // namespace hooks

#endif // TEXTWIDTH_H
