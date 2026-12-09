/*
 * Merchant texts with the item's extra resources.
 *
 * The offer of DLG_MERCHANT (TXT_DDFEEDBACK) shares its four lines with the item
 * description, which takes three of them.  The native offer "Я могу уступить
 * вам эту вещь за 700 золотых монет." already fills its line, so with extra
 * resources it becomes the price line of the item card:
 *   "Цена: 700 золота, 50 маны Жизни"
 * The purchase confirmation names the extra resources next to the gold:
 *   "Этот предмет (Рунный камень (Артефакт)) стоит 300 золота и 50 маны Жизни. ..."
 * No game types here, so the rules are unit-tested on those strings.
 */
#ifndef MERCHANTOFFERTEXT_H
#define MERCHANTOFFERTEXT_H

#include "textwidth.h"
#include "trainingpricetext.h"

#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

namespace hooks::merchant_offer_text {

inline constexpr char kAnd[] = "\xE8"; // "и"

/** "50 маны Жизни\n25 маны Рун" (one resource per line) -> "50 маны Жизни, 25 маны Рун". */
inline std::string joinedResources(std::string_view extra)
{
    std::string result;
    std::size_t begin = 0;
    while (begin <= extra.size()) {
        auto end = extra.find('\n', begin);
        if (end == std::string_view::npos)
            end = extra.size();
        auto part = extra.substr(begin, end - begin);
        while (!part.empty() && (training_price_text::isSpaceByte(part.front()) || part.front() == '\r'))
            part.remove_prefix(1);
        while (!part.empty() && (training_price_text::isSpaceByte(part.back()) || part.back() == '\r'))
            part.remove_suffix(1);
        if (!part.empty()) {
            if (!result.empty())
                result += ", ";
            result.append(part.data(), part.size());
        }
        begin = end + 1;
    }
    return result;
}

/** Replaces the first `key` of a localized template; empty when it has none. */
inline std::string fillTemplate(std::string_view text, std::string_view key, std::string_view value)
{
    const auto at = text.find(key);
    if (at == std::string_view::npos)
        return {};
    std::string result{text.substr(0, at)};
    result.append(value.data(), value.size());
    result.append(text.substr(at + key.size()));
    while (!result.empty() && (result.back() == '\n' || result.back() == '\r' || result.back() == ' '))
        result.pop_back();
    return result;
}

/** Position of the number of "<number> золотых"; false when there is none. */
inline bool findGoldAmount(std::string_view text, std::size_t& begin, std::size_t& end)
{
    const std::size_t wordLength = std::strlen(training_price_text::kGoldWord);
    for (auto word = text.find(training_price_text::kGoldWord); word != std::string_view::npos;
         word = text.find(training_price_text::kGoldWord, word + wordLength)) {
        end = word;
        while (end > 0 && training_price_text::isSpaceByte(text[end - 1]))
            --end;
        begin = end;
        while (begin > 0 && text[begin - 1] >= '0' && text[begin - 1] <= '9')
            --begin;
        if (begin < end)
            return true;
    }
    return false;
}

/**
 * The offer for an item with extra resources: "Цена: 700 золота, 50 маны Жизни",
 * from `priceTemplate` ("Цена: %PRICE%") and `goldTemplate` ("%QTY% золота").
 * The gold amount is the merchant's one from the native sentence.
 */
inline std::string offerText(std::string_view native,
                             std::string_view extra,
                             std::string_view priceTemplate,
                             std::string_view goldTemplate)
{
    const auto resources = joinedResources(extra);
    std::size_t begin{};
    std::size_t end{};
    if (resources.empty() || !findGoldAmount(native, begin, end))
        return std::string{native};

    const auto gold = fillTemplate(goldTemplate, "%QTY%", native.substr(begin, end - begin));
    const auto price = gold.empty() ? std::string{}
                                    : fillTemplate(priceTemplate, "%PRICE%", gold + ", " + resources);
    return price.empty() ? std::string{native} : price;
}

/** "50 маны Рун\n25 маны Жизни" -> "50 Рун\n25 Жизни". */
inline std::string withoutManaWord(std::string resources)
{
    constexpr std::string_view mana = "\xEC\xE0\xED\xFB "; // "маны "
    for (auto at = resources.find(mana); at != std::string::npos; at = resources.find(mana, at))
        resources.erase(at, mana.size());
    return resources;
}

/** withoutManaWord with the longest names shortened: "Преисп.", "Леса". */
inline std::string shortResourceNames(std::string resources)
{
    constexpr std::string_view names[][2] = {
        {"\xCF\xF0\xE5\xE8\xF1\xEF\xEE\xE4\xED\xE5\xE9", "\xCF\xF0\xE5\xE8\xF1\xEF."},
        {"\xCB\xE5\xF1\xED\xEE\xE3\xEE \xFD\xEB\xE8\xEA\xF1\xE8\xF0\xE0", "\xCB\xE5\xF1\xE0"},
    };
    for (const auto& [name, shortName] : names) {
        for (auto at = resources.find(name); at != std::string::npos;
             at = resources.find(name, at + shortName.size()))
            resources.replace(at, name.size(), shortName);
    }
    return withoutManaWord(std::move(resources));
}

/** Fonts of the merchant's item description. */
struct DescriptionFonts
{
    const text_width::Font* title{};
    const text_width::Font* normal{};
    const text_width::Font* small{};
};

/**
 * The merchant's item description "\fMedium;Name\n\fNormal;<text>" has three
 * lines above the offer.  The text goes under the name in the normal or the
 * small font.  If it needs more lines, it follows the name on its line, as the
 * game's own headings "\fMedBold;Тренируется:\fNormal; ..." do; a text longer
 * than that is cut after a word with "…" (the item card shows it in full).
 * A text with its own markup stays as written.
 */
inline std::string fittedDescription(std::string_view text, const DescriptionFonts& fonts, int width)
{
    constexpr int lines = 3;
    constexpr std::string_view title = "\\fMedium;";
    constexpr std::string_view normal = "\\n\\fNormal;";
    const auto at = text.find(normal);
    if (!fonts.title || !fonts.normal || !fonts.small || text.substr(0, title.size()) != title
        || at == std::string_view::npos)
        return std::string{text};

    const auto name = text.substr(title.size(), at - title.size());
    const std::string body{text.substr(at + normal.size())};
    if (name.find('\\') != std::string_view::npos || body.find('\\') != std::string::npos)
        return std::string{text};

    std::string head{text.substr(0, at)};
    const int nameLines = text_width::lineCount(*fonts.title, name, width);
    if (nameLines + text_width::lineCount(*fonts.normal, body, width) <= lines)
        return std::string{text};
    if (nameLines + text_width::lineCount(*fonts.small, body, width) <= lines)
        return head + "\\n\\fSmall;" + body;

    head += ':';
    const auto heading = text_width::wrap(*fonts.title, head.substr(title.size()), width);
    if (text_width::wrap(*fonts.normal, body, width, heading).count <= lines)
        return head + "\\fNormal; " + body;
    if (text_width::wrap(*fonts.small, body, width, heading).count <= lines)
        return head + "\\fSmall; " + body;

    std::string cut;
    for (auto end = body.find(' '); end != std::string::npos; end = body.find(' ', end + 1)) {
        auto start = body.substr(0, end);
        while (!start.empty() && std::strchr(",.;:", start.back()))
            start.pop_back();
        start += "\x85"; // "…"
        if (text_width::wrap(*fonts.small, start, width, heading).count > lines)
            break;
        cut = std::move(start);
    }
    return cut.empty() ? std::string{text} : head + "\\fSmall; " + cut;
}

/** First line of a fitted description without the text after the name. */
inline std::string_view descriptionName(std::string_view line)
{
    return line.substr(0, line.find(":\\f"));
}

/**
 * Item name of the purchase confirmation with the category parentheses kept:
 * "Этот предмет (Рунный камень (Артефакт)) стоит 300." -> "Рунный камень
 * (Артефакт)".  Empty when the parentheses are not balanced.
 */
inline std::string parenthesizedName(std::string_view text)
{
    const auto open = text.find('(');
    if (open == std::string_view::npos)
        return {};
    int depth = 0;
    for (auto i = open; i < text.size(); ++i) {
        if (text[i] == '(') {
            ++depth;
        } else if (text[i] == ')' && --depth == 0) {
            return i == open + 1 ? std::string{} : std::string{text.substr(open + 1, i - open - 1)};
        }
    }
    return {};
}

/** "Рунный камень (Артефакт)" -> "Рунный камень"; a name without a category stays. */
inline std::string withoutCategory(std::string_view name)
{
    const auto open = name.rfind(" (");
    if (open != std::string_view::npos && !name.empty() && name.back() == ')')
        return std::string{name.substr(0, open)};
    return std::string{name};
}

/**
 * "... (Имя) стоит 300. Вы хотите его купить?" -> "... стоит 300 золота и 50 маны
 * Жизни. Вы хотите его купить?": the price is the first number after the name.
 */
inline std::string confirmationText(std::string_view native,
                                    std::string_view extra,
                                    std::string_view goldTemplate)
{
    const auto resources = joinedResources(extra);
    if (resources.empty() || native.find(resources) != std::string_view::npos)
        return std::string{native};

    std::size_t begin = 0;
    const auto name = parenthesizedName(native);
    if (!name.empty())
        begin = native.find(name) + name.size() + 1;
    while (begin < native.size() && (native[begin] < '0' || native[begin] > '9'))
        ++begin;
    auto end = begin;
    while (end < native.size() && native[end] >= '0' && native[end] <= '9')
        ++end;

    const auto gold = begin < end ? fillTemplate(goldTemplate, "%QTY%",
                                                 native.substr(begin, end - begin))
                                  : std::string{};
    if (gold.empty())
        return std::string{native} + "\\n" + resources;

    std::string result{native.substr(0, begin)};
    result += gold;
    result += ' ';
    result += kAnd;
    result += ' ';
    result += resources;
    result.append(native.substr(end));
    return result;
}

/**
 * True when `text` is the sentence of `templ` with `key` filled in: it holds
 * the template's words before the key ("Я куплю у вас эту вещь за ").
 */
inline bool madeFromTemplate(std::string_view text, std::string_view templ, std::string_view key)
{
    const auto at = templ.find(key);
    if (at == std::string_view::npos)
        return false;
    auto before = templ.substr(0, at);
    if (const auto other = before.rfind('%'); other != std::string_view::npos)
        before.remove_prefix(other + 1);
    return !before.empty() && text.find(before) != std::string_view::npos;
}

/**
 * Item name of the sale confirmation made from `templ` ("Продадите %NAME% за
 * %GOLD% золотых монет?").  The words after the name are the last ones followed
 * by the gold amount, so a name with the same words stays whole.  Empty when
 * `text` is not made from the template.
 */
inline std::string saleConfirmationName(std::string_view text, std::string_view templ)
{
    constexpr std::string_view name = "%NAME%";
    constexpr std::string_view gold = "%GOLD%";
    const auto nameAt = templ.find(name);
    const auto goldAt = templ.find(gold);
    if (nameAt == std::string_view::npos || goldAt == std::string_view::npos
        || goldAt <= nameAt + name.size())
        return {};
    const auto before = templ.substr(0, nameAt);
    const auto between = templ.substr(nameAt + name.size(), goldAt - nameAt - name.size());
    if (before.find('%') != std::string_view::npos || between.find('%') != std::string_view::npos)
        return {};

    std::size_t begin = 0;
    if (!before.empty()) {
        begin = text.find(before);
        if (begin == std::string_view::npos)
            return {};
        begin += before.size();
    }
    std::size_t end = std::string_view::npos;
    for (auto at = text.find(between, begin); at != std::string_view::npos;
         at = text.find(between, at + 1)) {
        const auto next = at + between.size();
        if (next < text.size() && text[next] >= '0' && text[next] <= '9')
            end = at;
    }
    if (end == std::string_view::npos || end <= begin)
        return {};
    return std::string{text.substr(begin, end - begin)};
}

/**
 * "Продадите Кольцо за 300 золотых монет?" -> "Продадите Кольцо за 300 золотых
 * монет и 50 маны Жизни?": the resources follow the gold words, before the end
 * of the sentence.
 */
inline std::string withResourcesAfterGold(std::string_view native, std::string_view extra)
{
    const auto resources = joinedResources(extra);
    std::size_t begin{};
    std::size_t end{};
    if (resources.empty() || native.find(resources) != std::string_view::npos
        || !findGoldAmount(native, begin, end))
        return std::string{native};

    auto at = native.find_first_of(".?!\\\n", end);
    if (at == std::string_view::npos)
        at = native.size();
    while (at > end && training_price_text::isSpaceByte(native[at - 1]))
        --at;
    std::string result{native.substr(0, at)};
    result += ' ';
    result += kAnd;
    result += ' ';
    result += resources;
    result.append(native.substr(at));
    return result;
}

} // namespace hooks::merchant_offer_text

#endif // MERCHANTOFFERTEXT_H
