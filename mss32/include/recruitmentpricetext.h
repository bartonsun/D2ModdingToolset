#ifndef RECRUITMENTPRICETEXT_H
#define RECRUITMENTPRICETEXT_H

#include <string>
#include <string_view>

namespace hooks::RecruitmentPriceText {

inline constexpr char hireStart[] = "\xC2\xFB \xEC\xEE\xE6\xE5\xF2\xE5 \xED\xE0\xED\xFF\xF2\xFC";
inline constexpr char hirePrefix[] =
    "\xC2\xFB \xEC\xEE\xE6\xE5\xF2\xE5 \xED\xE0\xED\xFF\xF2\xFC "
    "\xFD\xF2\xEE\xF2 \xEE\xF2\xF0\xFF\xE4 \xE7\xE0 ";
inline constexpr char priceLabel[] = "\xD6\xE5\xED\xE0:";

inline bool replaceHireSentence(const std::string& native, const std::string& price,
                                std::string& result)
{
    if (price.empty())
        return false;
    auto start = native.find(hireStart);
    const char* prefix = hirePrefix;
    if (start == std::string::npos) {
        start = native.find("You can hire");
        prefix = "You can hire this unit for ";
    }
    if (start == std::string::npos)
        return false;
    const auto end = native.find('.', start);
    if (end == std::string::npos)
        return false;
    result = native.substr(0, start) + prefix + price + native.substr(end);
    return true;
}

inline bool replaceDetailPrice(const std::string& native, const std::string& price,
                               std::string& result)
{
    if (price.empty())
        return false;
    std::string_view label = priceLabel;
    auto start = native.find(label);
    if (start == std::string::npos) {
        label = "Price:";
        start = native.find(label);
    }
    if (start == std::string::npos)
        return false;
    const auto end = native.find_first_of("\r\n", start + label.size());
    result = native.substr(0, start + label.size()) + " " + price;
    if (end != std::string::npos)
        result += native.substr(end);
    return true;
}

} // namespace hooks::RecruitmentPriceText

#endif
