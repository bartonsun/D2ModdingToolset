/*
 * Pure text helpers used to merge DBF resources into the spell price controls.
 *
 * The retail spell book builds TXT_COST from the TApp strings, so line breaks
 * are the two literal bytes "\n" (not an actual newline) and every amount line
 * uses the native tab-stop markup:
 *
 *     \s60;\t50 \s90;\tMana name\n
 *
 * Generated lines must use exactly the same markup, otherwise the amount and
 * its name drift away from the native columns.  Nothing here depends on the
 * game, which keeps the layout rules unit-testable.
 */
#ifndef SPELLPRICETEXT_H
#define SPELLPRICETEXT_H

#include "textwidth.h"

#include <cctype>
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace hooks::spell_price_text {

struct Columns
{
    int amount{60};
    int name{90};
};

struct Component
{
    std::string quantity; // "75"
    std::string label;    // "gold" in the game's own language
    /** Receives the visible text of the target section, true if already shown. */
    std::function<bool(const std::string&)> alreadyShown;
};

struct MergeOptions
{
    /** Caption variants that start the target section. */
    std::vector<std::string> captions;
    /** Caption variants of the other sections; they end the target section. */
    std::vector<std::string> otherCaptions;
    /** Receives the visible text of one line, true for a gold amount line. */
    std::function<bool(const std::string&)> isGoldLine;
    /** Remove existing gold lines of the section before inserting the new one. */
    bool dropGoldLines{};
};

inline bool isLiteralBreak(std::string_view text, std::size_t position)
{
    return text[position] == '\\' && position + 1 < text.size()
        && (text[position + 1] == 'n' || text[position + 1] == 'r');
}

/** Splits on literal "\n" and on real CR/LF.  `literal` tells how to join back. */
inline std::vector<std::string> splitLines(const std::string& text, bool& literal)
{
    literal = true;
    bool haveLiteral = false;
    bool haveReal = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (isLiteralBreak(text, i))
            haveLiteral = true;
        else if (text[i] == '\r' || text[i] == '\n')
            haveReal = true;
    }
    literal = haveLiteral || !haveReal;

    std::vector<std::string> lines;
    std::string current;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (isLiteralBreak(text, i)) {
            lines.push_back(std::move(current));
            current.clear();
            ++i;
        } else if (text[i] == '\r' || text[i] == '\n') {
            if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n')
                ++i;
            lines.push_back(std::move(current));
            current.clear();
        } else {
            current.push_back(text[i]);
        }
    }
    lines.push_back(std::move(current));
    return lines;
}

inline std::string joinLines(const std::vector<std::string>& lines, bool literal)
{
    const char* separator = literal ? "\\n" : "\n";
    std::string result;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (i)
            result += separator;
        result += lines[i];
    }
    return result;
}

inline std::string trimmed(std::string_view text)
{
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])))
        ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])))
        --end;
    return std::string{text.substr(begin, end - begin)};
}

/** Text a player can see: control codes removed, tabs replaced by a space. */
inline std::string visibleText(std::string_view line)
{
    std::string result;
    const auto size = line.size();
    for (std::size_t i = 0; i < size;) {
        if (line[i] != '\\' || i + 1 >= size) {
            result.push_back(line[i++]);
            continue;
        }

        const char code = line[i + 1];
        if (code == 't' || code == 'n' || code == 'r') {
            result.push_back(' ');
            i += 2;
            continue;
        }
        if (!std::isalpha(static_cast<unsigned char>(code))) {
            result.push_back(line[i++]);
            continue;
        }

        auto end = i + 2;
        while (end < size && line[end] != ';' && line[end] != '\\'
               && !std::isspace(static_cast<unsigned char>(line[end]))) {
            ++end;
        }
        if (end >= size || line[end] != ';') {
            result.push_back(line[i++]);
            continue;
        }
        ++end;
        if (code == 'c') {
            for (int group = 0; group < 2; ++group) {
                auto digits = end;
                while (digits < size && std::isdigit(static_cast<unsigned char>(line[digits])))
                    ++digits;
                if (digits == end || digits >= size || line[digits] != ';')
                    break;
                end = digits + 1;
            }
        }
        i = end;
    }
    return trimmed(result);
}

inline bool containsAny(std::string_view text, const std::vector<std::string>& needles)
{
    for (const auto& needle : needles) {
        if (!needle.empty() && text.find(needle) != std::string_view::npos)
            return true;
    }
    return false;
}

/** Reads the tab stops of an existing native amount line, if there is one. */
inline Columns detectColumns(const std::vector<std::string>& lines)
{
    Columns columns;
    for (const auto& line : lines) {
        int values[2]{};
        int found = 0;
        std::size_t position = 0;
        while (found < 2 && (position = line.find("\\s", position)) != std::string::npos) {
            position += 2;
            int value = 0;
            std::size_t digits = 0;
            while (position + digits < line.size()
                   && std::isdigit(static_cast<unsigned char>(line[position + digits]))) {
                value = value * 10 + (line[position + digits] - '0');
                ++digits;
            }
            if (digits == 0 || position + digits >= line.size() || line[position + digits] != ';')
                continue;
            position += digits + 1;
            if (line.compare(position, 2, "\\t") != 0)
                continue;
            values[found++] = value;
        }
        if (found == 2 && values[0] > 0 && values[1] > values[0]) {
            columns.amount = values[0];
            columns.name = values[1];
            break;
        }
    }
    return columns;
}

/**
 * Gold is listed only when it is part of the price: zero amounts are never
 * shown (client, 2026-10-23), a free research included.
 */
inline bool shouldListGold(int gold)
{
    return gold > 0;
}

inline std::string formatColumnLine(const Columns& columns,
                                    std::string_view quantity,
                                    std::string_view label)
{
    std::string line = "\\s" + std::to_string(columns.amount) + ";\\t";
    line += quantity;
    line += " \\s" + std::to_string(columns.name) + ";\\t";
    line += label;
    return line;
}

/**
 * Inserts the components that are not shown yet at the end of the target
 * section, one native-looking column line each.  Only a text that already has
 * the section caption is changed: an empty control (a spell-book level without
 * known spells), a description or a one-line card price is returned as it is.
 */
inline std::string mergeComponents(const std::string& text,
                                   const std::vector<Component>& components,
                                   const MergeOptions& options)
{
    if (components.empty() && !options.dropGoldLines)
        return text;

    bool literal = true;
    auto lines = splitLines(text, literal);

    std::size_t captionIndex = lines.size();
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (containsAny(lines[i], options.captions)) {
            captionIndex = i;
            break;
        }
    }
    if (captionIndex == lines.size())
        return text;

    const std::size_t start = captionIndex + 1;
    std::size_t end = lines.size();
    for (std::size_t i = start; i < lines.size(); ++i) {
        if (containsAny(lines[i], options.otherCaptions)) {
            end = i;
            break;
        }
    }

    const auto columns = detectColumns(
        std::vector<std::string>(lines.begin() + static_cast<std::ptrdiff_t>(start),
                                 lines.begin() + static_cast<std::ptrdiff_t>(end)));

    bool changed = false;
    if (options.dropGoldLines && options.isGoldLine) {
        for (std::size_t i = start; i < end;) {
            if (options.isGoldLine(visibleText(lines[i]))) {
                lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(i));
                --end;
                changed = true;
            } else {
                ++i;
            }
        }
    }

    std::string regionText;
    for (std::size_t i = start; i < end; ++i) {
        if (!regionText.empty())
            regionText.push_back('\n');
        regionText += visibleText(lines[i]);
    }

    auto insertAt = start;
    for (std::size_t i = start; i < end; ++i) {
        if (!visibleText(lines[i]).empty())
            insertAt = i + 1;
    }

    std::vector<std::string> generated;
    for (const auto& component : components) {
        if (component.alreadyShown && component.alreadyShown(regionText))
            continue;
        generated.push_back(formatColumnLine(columns, component.quantity, component.label));
    }
    if (!generated.empty()) {
        lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(insertAt), generated.begin(),
                     generated.end());
        changed = true;
    }

    return changed ? joinLines(lines, literal) : text;
}

/**
 * The spell card has a one-line usage price ("\fMedBold;Caption:") and shows
 * mana with crystals, so its gold goes on that line: "Caption: 75 Gold".
 * Anything that is not one visible line is returned as it is.
 */
inline std::string appendInlineAmount(const std::string& text,
                                      std::string_view quantity,
                                      std::string_view label)
{
    std::string suffix = "\\fNormal;";
    suffix += quantity;
    suffix += ' ';
    suffix += label;

    bool literal = true;
    if (visibleText(text).empty() || splitLines(text, literal).size() != 1
        || text.find(suffix) != std::string::npos) {
        return text;
    }

    auto result = text;
    while (!result.empty() && result.back() == ' ')
        result.pop_back();
    return result + ' ' + suffix;
}

/**
 * The mage tower list entry "\vC;Name\nЦена: 550 золотых монет\n<right-click
 * hint>" is a 172x80 picture: its lines are separated by newlines, real ones or
 * the "\n" markup.  Position of the next separator at or after `from`, npos if
 * none, and its length.
 */
inline std::size_t entrySeparator(std::string_view entry, std::size_t from, std::size_t& length)
{
    const auto real = entry.find('\n', from);
    const auto markup = entry.find("\\n", from);
    length = markup != std::string_view::npos && (real == std::string_view::npos || markup < real)
                 ? 2
                 : 1;
    return length == 2 ? markup : real;
}

/** The entry with its second line, the price, replaced; unchanged without one. */
inline std::string replacePriceLine(std::string_view entry, std::string_view price)
{
    std::size_t length{};
    const auto first = entrySeparator(entry, 0, length);
    if (first == std::string_view::npos)
        return std::string{entry};
    const auto begin = first + length;
    auto end = entrySeparator(entry, begin, length);
    if (end == std::string_view::npos)
        end = entry.size();
    std::string result{entry.substr(0, begin)};
    result.append(price);
    result.append(entry.substr(end));
    return result;
}

/** Lines left for the price in an entry of `lines` lines: all but the name's and the hint's. */
inline int priceLineRoom(std::string_view entry,
                         const text_width::Font& font,
                         int width,
                         int lines)
{
    constexpr std::string_view centered = "\\vC;";
    if (entry.substr(0, centered.size()) == centered)
        entry.remove_prefix(centered.size());
    int index = 0;
    for (std::size_t begin = 0; begin < entry.size() || index == 0; ++index) {
        std::size_t length{};
        auto end = entrySeparator(entry, begin, length);
        if (end == std::string_view::npos)
            end = entry.size();
        if (index != 1)
            lines -= text_width::lineCount(font, entry.substr(begin, end - begin), width);
        if (end == entry.size())
            break;
        begin = end + length;
    }
    return lines;
}

/** First letter in upper case (ASCII and CP1251 Cyrillic): "золота" -> "Золота". */
inline std::string capitalized(std::string text)
{
    if (!text.empty()) {
        auto c = static_cast<unsigned char>(text.front());
        if (c >= 'a' && c <= 'z')
            c = static_cast<unsigned char>(c - 32);
        else if (c >= 0xE0) // CP1251 а..я
            c = static_cast<unsigned char>(c - 32);
        else if (c == 0xB8) // ё
            c = 0xA8;
        text.front() = static_cast<char>(c);
    }
    return text;
}

/**
 * Comparable form of a displayed name: markup removed, runs of spaces collapsed,
 * ASCII and CP1251 Cyrillic letters lower-cased.
 */
inline std::string normalizedName(std::string_view text)
{
    const auto visible = visibleText(text);
    std::string result;
    result.reserve(visible.size());
    bool space = false;
    for (const char ch : visible) {
        auto c = static_cast<unsigned char>(ch);
        if (std::isspace(c) || c == 0xA0) {
            space = !result.empty();
            continue;
        }
        if (space) {
            result.push_back(' ');
            space = false;
        }
        if (c >= 'A' && c <= 'Z')
            c = static_cast<unsigned char>(c + 32);
        else if (c >= 0xC0 && c <= 0xDF) // CP1251 А..Я
            c = static_cast<unsigned char>(c + 32);
        else if (c == 0xA8) // Ё
            c = 0xB8;
        result.push_back(static_cast<char>(c));
    }
    return result;
}

/** "\fMedBold;Name\fNormal;" is how the spell book writes the spell title. */
inline std::string extractSpellTitle(std::string_view text)
{
    constexpr std::string_view prefix = "\\fMedBold;";
    constexpr std::string_view suffix = "\\fNormal;";
    if (text.size() <= prefix.size() + suffix.size() || text.substr(0, prefix.size()) != prefix
        || text.substr(text.size() - suffix.size()) != suffix) {
        return {};
    }
    return trimmed(text.substr(prefix.size(), text.size() - prefix.size() - suffix.size()));
}

} // namespace hooks::spell_price_text

#endif // SPELLPRICETEXT_H
