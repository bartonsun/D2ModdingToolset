#include "extrabuildingpages.h"
#include <cassert>
#include <iostream>

void checkFourTrees()
{
    using namespace hooks::extraBuildingPages;
    assert(!pageSpec(5) && !pageSpec(10));
    for (int n = 6; n <= 9; ++n) {
        const auto spec = pageSpec(n);
        const auto suffix = "PAGE" + std::to_string(n);
        assert(spec && spec->button == "BTN_MSS_" + suffix);
        assert(spec->category == "L_MSS_" + suffix && spec->caption == "TXT_MSS_" + suffix);
        assert(spec->selected == std::string("[") + spec->label + "]");
        for (const int race : {0, 1, 2, 3, 5}) {
            const auto dialog = treeName(race, n);
            assert(isTreeDialog(dialog) && dialog.substr(6) == suffix);
        }
    }
    for (const char* invalid : {"DLG_X_PAGE9", "DLG_H_PAGE5", "DLG_H_PAGE10", "DLG_H_PAGE09",
                                "DLG_H_PAGE8_", "DLG_H_FIGHTER", "DLG_E_PAGEX", "DLG_H_PAGE"}) {
        assert(!isTreeDialog(invalid));
    }
    assert(treeName(0, 8) == "DLG_H_PAGE8" && treeName(0, 9) == "DLG_H_PAGE9");
    assert(std::string_view(pageSpec(8)->label) == "VIII");
    assert(std::string_view(pageSpec(9)->label) == "IX");
    assert(!isTreeDialog("DLG_-_PAGE6"));
    char fullKey[48];
    std::fill_n(fullKey, sizeof(fullKey), 'A');
    assert(dialogId(fullKey).size() == sizeof(fullKey));
    assert(dialogId("DLG_H_PAGE9\0suffix") == "DLG_H_PAGE9");

    // A missing lower page, a different race or a change of lord cannot grant a tree.
    const std::set<std::string> dialogs{"DLG_H_PAGE7", "DLG_H_PAGE9", "DLG_F_PAGE6"};
    assert(treeAvailable(0, 9, {9}, {"DLG_H_PAGE9"}));
    assert(treeAvailable(0, 7, {7, 9}, dialogs));
    assert(!treeAvailable(0, 7, {9}, dialogs));
    assert(!treeAvailable(0, 6, {6}, dialogs));
    assert(!treeAvailable(0, 8, {8}, dialogs));
    assert(!treeAvailable(5, 9, {9}, dialogs));
    assert(!treeAvailable(0, 9, {}, dialogs));
    assert(!treeAvailable(0, 9, {9}, {}));
}

void checkPageConflicts()
{
    using namespace hooks::extraBuildingPages;
    for (int page = 6; page <= 9; ++page) {
        const int id = 0x201 + (page - 6) * 2;
        const int branch = page - 6;
        const UpgradeSlot first{page, id, branch, 2};
        const UpgradeSlot next{page, id + 1, branch, 3};
        // Insert a middle stage and move the old endpoint from level 3 to level 4.
        const UpgradeSlot last{page, id + 2, branch, 4};
        assert(pageBuildingConflict(last, first) == false);
        assert(pageBuildingConflict(next, last) == false);
        assert(pageBuildingConflict(last, next) == false);
        assert(pageBuildingConflict(first, next) == false);
        assert(pageBuildingConflict(next, first) == false);
        assert(pageBuildingConflict(first, first) == false);
        assert(pageBuildingConflict(first, {page, id + 2, branch, 2}) == true);
        assert(pageBuildingConflict(first, {page, id + 2, branch + 1, 2}) == false);
        assert(!pageBuildingConflict(first, {page == 9 ? 6 : page + 1, id + 2, branch, 2}).has_value());
        assert(!pageBuildingConflict(first, {0, id + 2, branch, 2}).has_value());
    }
    // Existing and unrecognised categories keep all native semantics, including
    // the one-building-per-category rule for guilds, magic and healing.
    for (int page : {0, 1, 2, 3, 4, 5, 10}) {
        assert(!pageBuildingConflict({page, 1, 1, 2}, {page, 2, 1, 3}).has_value());
        assert(!pageBuildingConflict({page, 1, 1, 2}, {page, 2, 1, 2}).has_value());
    }
}

int main()
{
    using hooks::extraBuildingPages::treeName;
    assert(treeName(0, 6) == "DLG_H_PAGE6");
    assert(treeName(1, 7) == "DLG_U_PAGE7");
    assert(treeName(2, 6) == "DLG_E_PAGE6");
    assert(treeName(3, 7) == "DLG_M_PAGE7");
    assert(treeName(5, 6) == "DLG_F_PAGE6");
    assert(treeName(4, 6).empty() && treeName(5, 10).empty());
    assert(treeName(-1, 6).empty() && treeName(6, 7).empty());
    checkFourTrees();
    checkPageConflicts();
    std::cout << "Extra building page tests passed\n";
    return 0;
}
