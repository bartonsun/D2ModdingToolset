#pragma once

#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>

namespace hooks::city_upgrade_text {

inline std::size_t firstParagraphBreak(std::string_view text)
{
    for (std::size_t position = 0; position < text.size(); ++position) {
        if (text[position] == '\r' || text[position] == '\n')
            return position;
        if (text[position] != '\\' || position + 1 >= text.size())
            continue;
        if (text[position + 1] == 'n' || text[position + 1] == 'r')
            return position;
        if (text[position + 1] == '\\' && position + 2 < text.size()
            && (text[position + 2] == 'n' || text[position + 2] == 'r'))
            return position;
    }
    return std::string_view::npos;
}

inline bool decimalTokenAt(std::string_view text,
                           std::size_t position,
                           std::string_view number)
{
    if (number.empty() || position + number.size() > text.size()
        || text.compare(position, number.size(), number) != 0)
        return false;
    const auto before = position == 0 ? '\0' : text[position - 1];
    const auto afterPosition = position + number.size();
    const auto after = afterPosition >= text.size() ? '\0' : text[afterPosition];
    return !std::isdigit(static_cast<unsigned char>(before))
        && !std::isdigit(static_cast<unsigned char>(after));
}

/**
 * Inserts extra resources after the native city price sentence.
 *
 * `insertedText` is inserted verbatim (including any optional colour markup
 * used by a non-city caller).  With `requireGoldPhrase` set, the amount must
 * be followed by the exact Russian "золотых монет" phrase in the first
 * paragraph.  This prevents a benefit number in the following paragraphs
 * from being mistaken for the gold price.
 */
inline bool insertAfterGoldSentence(std::string_view nativeValue,
                                    int gold,
                                    std::string_view insertedText,
                                    bool requireGoldPhrase,
                                    std::string& patchedValue)
{
    patchedValue.clear();
    if (nativeValue.empty() || gold <= 0 || insertedText.empty())
        return false;

    const auto breakPosition = firstParagraphBreak(nativeValue);
    const auto firstParagraphEnd = breakPosition == std::string_view::npos
        ? nativeValue.size()
        : breakPosition;
    const auto goldText = std::to_string(gold);

    static constexpr char goldPhrase[] =
        "\xE7\xEE\xEB\xEE\xF2\xFB\xF5 \xEC\xEE\xED\xE5\xF2";

    const auto searchEnd = requireGoldPhrase ? firstParagraphEnd : nativeValue.size();
    std::size_t goldPosition = std::string_view::npos;
    for (std::size_t position = 0; position + goldText.size() <= searchEnd;
         ++position) {
        if (!decimalTokenAt(nativeValue, position, goldText))
            continue;
        if (requireGoldPhrase) {
            auto labelPosition = position + goldText.size();
            while (labelPosition < firstParagraphEnd
                   && (nativeValue[labelPosition] == ' '
                       || nativeValue[labelPosition] == '\t')) {
                ++labelPosition;
            }
            if (labelPosition + sizeof(goldPhrase) - 1 > firstParagraphEnd
                || nativeValue.compare(labelPosition, sizeof(goldPhrase) - 1,
                                       goldPhrase) != 0) {
                continue;
            }
        }
        goldPosition = position;
        break;
    }
    if (goldPosition == std::string_view::npos
        || nativeValue.find(insertedText) != std::string_view::npos)
        return false;

    patchedValue.assign(nativeValue);
    if (requireGoldPhrase) {
        const auto insertPosition = breakPosition == std::string_view::npos
            ? nativeValue.size()
            : breakPosition;
        auto sentenceEnd = insertPosition;
        while (sentenceEnd > goldPosition
               && (patchedValue[sentenceEnd - 1] == ' '
                   || patchedValue[sentenceEnd - 1] == '\t')) {
            --sentenceEnd;
        }
        if (sentenceEnd > goldPosition && patchedValue[sentenceEnd - 1] == '.') {
            patchedValue.erase(sentenceEnd - 1, 1);
            --sentenceEnd;
        }
        std::string cityText{" \xE8"};
        cityText.append(insertedText.data(), insertedText.size());
        cityText.push_back('.');
        patchedValue.insert(sentenceEnd, cityText.data(), cityText.size());
    } else {
        auto insertPosition = goldPosition + goldText.size();
        auto labelPosition = insertPosition;
        while (labelPosition < patchedValue.size()
               && (patchedValue[labelPosition] == ' '
                   || patchedValue[labelPosition] == '\t')) {
            ++labelPosition;
        }
        if (labelPosition + sizeof(goldPhrase) - 1 <= patchedValue.size()
            && patchedValue.compare(labelPosition, sizeof(goldPhrase) - 1,
                                    goldPhrase) == 0) {
            insertPosition = labelPosition + sizeof(goldPhrase) - 1;
        }
        for (auto position = insertPosition; position < patchedValue.size(); ++position) {
            if (patchedValue[position] == '.') {
                insertPosition = position;
                break;
            }
            if (patchedValue[position] == '\r' || patchedValue[position] == '\n')
                break;
            if (patchedValue[position] == '\\' && position + 1 < patchedValue.size()
                && (patchedValue[position + 1] == 'n'
                    || patchedValue[position + 1] == 'r'))
                break;
        }
        patchedValue.insert(insertPosition, insertedText.data(), insertedText.size());
    }
    return true;
}

} // namespace hooks::city_upgrade_text
