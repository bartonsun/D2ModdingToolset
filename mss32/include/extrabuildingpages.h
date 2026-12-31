#ifndef EXTRABUILDINGPAGES_H
#define EXTRABUILDINGPAGES_H

#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace game {
struct CBuildStructInterf;
struct CBuildingBranch;
struct CAutoDialog;
}

namespace hooks::extraBuildingPages {

void update(game::CBuildStructInterf* owner);
void registerDialogs(game::CAutoDialog* dialogs);
using CreateName = char*(__thiscall*)(game::CBuildingBranch*);
extern CreateName originalName;
char* __fastcall createName(game::CBuildingBranch* branch, int);

// These numbers are loader keys only. The game's native branch vector always has five entries.
struct PageSpec
{
    int number;
    const char* category;
    const char* button;
    const char* caption;
    const char* label;
    const char* selected;
};

inline constexpr PageSpec specs[] = {
    {6, "L_MSS_PAGE6", "BTN_MSS_PAGE6", "TXT_MSS_PAGE6", "VI", "[VI]"},
    {7, "L_MSS_PAGE7", "BTN_MSS_PAGE7", "TXT_MSS_PAGE7", "VII", "[VII]"},
    {8, "L_MSS_PAGE8", "BTN_MSS_PAGE8", "TXT_MSS_PAGE8", "VIII", "[VIII]"},
    {9, "L_MSS_PAGE9", "BTN_MSS_PAGE9", "TXT_MSS_PAGE9", "IX", "[IX]"},
};

inline constexpr const PageSpec* pageSpec(int number)
{
    for (const auto& spec : specs) {
        if (number == spec.number) {
            return &spec;
        }
    }
    return nullptr;
}

struct UpgradeSlot
{
    int page; // Resolved from L_MSS_PAGE*, never the numeric LBuild ID.
    int id;
    int branch;
    int level;
};

// Leave other pages and native categories to the original comparator. Distinct
// choices compete for a slot, while consecutive levels can coexist in a save.
inline std::optional<bool> pageBuildingConflict(const UpgradeSlot& a, const UpgradeSlot& b)
{
    if (a.page != b.page || !pageSpec(a.page)) {
        return std::nullopt;
    }
    return a.id != b.id && a.branch == b.branch && a.level == b.level;
}

// AutoDialog keys are fixed-size buffers, not necessarily NUL-terminated.
template <std::size_t N>
std::string_view dialogId(const char (&name)[N])
{
    return {name, static_cast<std::size_t>(std::find(name, name + N, '\0') - name)};
}

// Client RaceId order. Neutral has no construction tree.
inline constexpr std::string_view raceCodes = "HUEM-F";

inline bool isTreeDialog(std::string_view name)
{
    return name.size() == 11 && name.substr(0, 4) == "DLG_"
        && name[4] != '-' && raceCodes.find(name[4]) != std::string_view::npos
        && name.substr(5, 5) == "_PAGE" && pageSpec(name.back() - '0');
}

inline std::string treeName(int race, int page)
{
    if (!pageSpec(page) || static_cast<std::size_t>(race) >= raceCodes.size()
        || raceCodes[race] == '-') {
        return {};
    }
    return std::string("DLG_") + raceCodes[race] + "_PAGE" + char('0' + page);
}

inline bool treeAvailable(int race,
                          int page,
                          const std::set<int>& grants,
                          const std::set<std::string>& dialogs)
{
    return grants.count(page) && dialogs.count(treeName(race, page));
}

} // namespace hooks::extraBuildingPages

#endif // EXTRABUILDINGPAGES_H
