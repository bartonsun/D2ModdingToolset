/*
 * Placement of the additional training resources inside the native trainer
 * confirmation sentence.
 *
 * The client's task sheet wants the extra resources right after the gold price
 * ("142 золотых монет и 142 маны рун"), in both camp sentences:
 *   full:    "Обучение этого отряда будет стоить 142 золотых монет."
 *   partial: "За 393 золотых монет этот отряд получит 393 очков опыта."
 * Appending them after the whole paragraph put "и 25 маны Жизни" below the
 * question.  No game types here, so the rule is unit-tested on those strings.
 */
#ifndef TRAININGPRICETEXT_H
#define TRAININGPRICETEXT_H

#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>

namespace hooks::training_price_text {

inline constexpr char kGoldWord[] = "\xE7\xEE\xEB\xEE\xF2\xFB\xF5"; // "золотых"
inline constexpr char kCoinsWord[] = "\xEC\xEE\xED\xE5\xF2";        // "монет"

inline bool isSpaceByte(char c)
{
    return c == ' ' || c == '\t' || static_cast<unsigned char>(c) == 0xA0;
}

inline bool isLetterByte(char c)
{
    const auto byte = static_cast<unsigned char>(c);
    return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || byte >= 0xC0
        || byte == 0xA8 || byte == 0xB8;
}

/**
 * Inserts " <extra>" right after "<number> золотых [монет]".  Returns false and
 * leaves `patched` empty when the text has no such price or already contains
 * `extra`.
 */
inline bool insertAfterGoldAmount(std::string_view native,
                                  std::string_view extra,
                                  std::string& patched)
{
    patched.clear();
    if (native.empty() || extra.empty() || native.find(extra) != std::string_view::npos)
        return false;

    const std::size_t goldLength = std::strlen(kGoldWord);
    const std::size_t coinsLength = std::strlen(kCoinsWord);
    for (auto position = native.find(kGoldWord); position != std::string_view::npos;
         position = native.find(kGoldWord, position + 1)) {
        auto start = position;
        while (start > 0 && isSpaceByte(native[start - 1]))
            --start;
        const auto digitsEnd = start;
        while (start > 0 && native[start - 1] >= '0' && native[start - 1] <= '9')
            --start;
        if (start == digitsEnd)
            continue;

        auto insertAt = position + goldLength;
        auto coins = insertAt;
        while (coins < native.size() && isSpaceByte(native[coins]))
            ++coins;
        if (native.compare(coins, coinsLength, kCoinsWord) == 0) {
            insertAt = coins + coinsLength;
            while (insertAt < native.size() && isLetterByte(native[insertAt]))
                ++insertAt;
        }

        patched.assign(native.data(), native.size());
        std::string insertion{" "};
        insertion.append(extra.data(), extra.size());
        patched.insert(insertAt, insertion);
        return true;
    }
    return false;
}

/**
 * The trainer refuses with "Для обучения этого отряда недостаточно золота."
 * (TApp X005TA0678, `message`) when any resource is short; it becomes "...
 * недостаточно ресурсов.".  Empty when `text` is not that message or the
 * message names no gold (the client's own wording is kept).
 */
inline std::string shortageText(std::string_view text, std::string_view message)
{
    constexpr std::string_view gold = "\xE7\xEE\xEB\xEE\xF2\xE0";                 // "золота"
    constexpr std::string_view resources = "\xF0\xE5\xF1\xF3\xF0\xF1\xEE\xE2";   // "ресурсов"
    while (!message.empty() && (isSpaceByte(message.back()) || message.back() == '\n'
                                || message.back() == '\r'))
        message.remove_suffix(1);
    const auto at = message.empty() ? std::string_view::npos : text.find(message);
    const auto word = message.find(gold);
    if (at == std::string_view::npos || word == std::string_view::npos)
        return {};
    std::string result{text};
    result.replace(at + word, gold.size(), resources);
    return result;
}

} // namespace hooks::training_price_text

#endif // TRAININGPRICETEXT_H
