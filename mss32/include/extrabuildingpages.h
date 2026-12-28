#ifndef EXTRABUILDINGPAGES_H
#define EXTRABUILDINGPAGES_H

#include <algorithm>
#include <charconv>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace game {
struct CBuildStructInterf;
}

namespace hooks::extraBuildingPages {

void update(game::CBuildStructInterf* owner);

// Remember only the native selection displaced by our buttons. Navigating the
// original tree must always take precedence over restoring a previous choice.
class Selection
{
public:
    void observe(int current)
    {
        if (current != selected) {
            previous.reset();
        }
    }

    void choose(int current, int next)
    {
        observe(current);
        if (!previous) {
            previous = current;
        }
        selected = next;
    }

    std::optional<int> close(int current)
    {
        observe(current);
        return std::exchange(previous, std::nullopt);
    }

private:
    int selected{};
    std::optional<int> previous;
};

struct Control
{
    int page;
    int index; // Zero denotes the page button.
};

struct Building
{
    int index; // Hexadecimal type index used by IMG_* and TXT_*.
    int id;    // Full building ID.
};

struct Entry
{
    std::string name;
    int index;
    int id;
};

struct Page
{
    int number;
    std::string button;
    std::vector<Entry> entries;
};

inline std::optional<Control> parseControl(std::string_view name)
{
    constexpr std::string_view prefix = "BTN_MSS_";
    if (name.substr(0, prefix.size()) != prefix) {
        return std::nullopt;
    }

    name.remove_prefix(prefix.size());
    if (name == "PAGE6" || name == "PAGE7") {
        return Control{name.back() - '0', 0};
    }

    if (name.size() < 3 || name.size() > 6 || (name[0] != '6' && name[0] != '7') || name[1] != '_') {
        return std::nullopt;
    }

    int index{};
    const auto end = name.data() + name.size();
    const auto result = std::from_chars(name.data() + 2, end, index, 16);
    if (result.ec != std::errc{} || result.ptr != end || index <= 0) {
        return std::nullopt;
    }

    return Control{name[0] - '0', index};
}

// Supply BUTTON names from the dialog and only buildings allowed by the current lord.
inline std::vector<Page> selectPages(const std::vector<std::string>& buttons,
                                     const std::vector<Building>& buildings)
{
    // Distinct full IDs can share the same suffix. Repeated grants of one ID are harmless.
    std::map<int, std::optional<int>> ids;
    for (const auto& building : buildings) {
        auto [it, inserted] = ids.emplace(building.index, building.id);
        if (!inserted && it->second != building.id) {
            it->second.reset();
        }
    }

    std::vector<Page> pages;
    for (const int number : {6, 7}) {
        Page page{number, {}, {}};
        std::map<int, int> counts;
        for (const auto& name : buttons) {
            const auto control = parseControl(name);
            if (!control || control->page != number) {
                continue;
            }

            const int index = control->index;
            ++counts[index];
            if (!index) {
                page.button = name;
                continue;
            }

            const auto it = ids.find(index);
            if (it != ids.end() && it->second) {
                page.entries.push_back({name, index, *it->second});
            }
        }

        if (counts[0] != 1) {
            continue;
        }

        // Preserve dialog order while dropping every alias of a duplicated index on this page.
        auto& entries = page.entries;
        entries.erase(std::remove_if(entries.begin(), entries.end(),
                                     [&](const Entry& entry) { return counts[entry.index] != 1; }),
                      entries.end());
        if (!entries.empty()) {
            pages.push_back(std::move(page));
        }
    }
    return pages;
}

} // namespace hooks::extraBuildingPages

#endif // EXTRABUILDINGPAGES_H
