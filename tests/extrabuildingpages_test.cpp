#include "extrabuildingpages.h"
#include <cassert>
#include <iostream>

using hooks::extraBuildingPages::Building;
using hooks::extraBuildingPages::parseControl;
using hooks::extraBuildingPages::selectPages;

void checkNames()
{
    const auto selector = parseControl("BTN_MSS_PAGE6");
    assert(selector && selector->page == 6 && selector->index == 0);
    const auto building = parseControl("BTN_MSS_7_1aF0");
    assert(building && building->page == 7 && building->index == 0x1af0);
    assert(parseControl("BTN_MSS_6_10")->index == 0x10);
    assert(parseControl("BTN_MSS_6_FFFF")->index == 0xffff);
    assert(parseControl("BTN_MSS_7_1")->index == 1);

    for (const char* invalid : {"", "BTN_BUILD", "BTN_CLOSE", "TOG_SPECIAL", "RAD_BUILDING_TYPE",
                               "IMG_1", "TXT_1", "BTN_MSS_PAGE5", "BTN_MSS_PAGE07", "BTN_MSS_PAGE7_",
                               "BTN_MSS_8_A", "btn_mss_6_A", "BTN_MSS_6_", "BTN_MSS_6_0",
                               "BTN_MSS_7_0000", "BTN_MSS_7_00001", "BTN_MSS_6_0xA", "BTN_MSS_6_-1",
                               "BTN_MSS_7_+1", "BTN_MSS_6_ 1", "BTN_MSS_7_A ", "BTN_MSS_7_AX"}) {
        assert(!parseControl(invalid));
    }
}

void checkLordAccess()
{
    const std::vector<std::string> buttons{
        "BTN_BUILD", "BTN_MSS_PAGE7", "BTN_MSS_7_1", "BTN_MSS_6_1AF0", "BTN_MSS_6_1",
        "BTN_MSS_6_10", "BTN_MSS_PAGE6", "BTN_CLOSE"};
    assert(selectPages(buttons, {}).empty());
    assert(selectPages({"BTN_MSS_6_1"}, {{1, 101}}).empty());
    assert(selectPages({"BTN_MSS_PAGE7", "BTN_MSS_6_1"}, {{1, 101}}).empty());

    const auto pages = selectPages(buttons, {{1, 101}, {1, 101}, {0x1af0, 102}});
    assert(pages.size() == 2);
    assert(pages[0].number == 6 && pages[0].button == "BTN_MSS_PAGE6");
    assert(pages[1].number == 7 && pages[1].button == "BTN_MSS_PAGE7");
    const auto& entries = pages[0].entries;
    assert(entries.size() == 2);
    assert(entries[0].name == "BTN_MSS_6_1AF0" && entries[0].index == 0x1af0 && entries[0].id == 102);
    assert(entries[1].name == "BTN_MSS_6_1" && entries[1].id == 101);
    assert(pages[1].entries.size() == 1 && pages[1].entries[0].id == 101);

    const auto anotherLord = selectPages(buttons, {{0x10, 103}});
    assert(anotherLord.size() == 1 && anotherLord[0].number == 6);
    assert(anotherLord[0].entries.size() == 1 && anotherLord[0].entries[0].id == 103);
}

void checkAmbiguity()
{
    const std::vector<Building> allowed{{1, 101}, {10, 110}, {2, 102}};
    const auto duplicate = selectPages({"BTN_MSS_PAGE6", "BTN_MSS_6_2", "BTN_MSS_PAGE6",
                                        "BTN_MSS_PAGE7", "BTN_MSS_7_2"}, allowed);
    assert(duplicate.size() == 1 && duplicate[0].number == 7);

    const auto aliases = selectPages({"BTN_MSS_PAGE6", "BTN_MSS_6_A", "BTN_MSS_6_000a",
                                      "BTN_MSS_6_1", "BTN_MSS_6_1", "BTN_MSS_6_2",
                                      "BTN_MSS_PAGE7", "BTN_MSS_7_000A"}, allowed);
    assert(aliases.size() == 2);
    assert(aliases[0].entries.size() == 1 && aliases[0].entries[0].id == 102);
    assert(aliases[1].entries.size() == 1 && aliases[1].entries[0].id == 110);

    // A third occurrence must not make a conflicted type index usable again.
    const auto conflict = selectPages({"BTN_MSS_PAGE6", "BTN_MSS_6_1", "BTN_MSS_6_2",
                                       "BTN_MSS_PAGE7", "BTN_MSS_7_1"},
                                      {{1, 101}, {1, 201}, {1, 101}, {2, 102}});
    assert(conflict.size() == 1 && conflict[0].number == 6);
    assert(conflict[0].entries.size() == 1 && conflict[0].entries[0].id == 102);
}

void checkSelection()
{
    hooks::extraBuildingPages::Selection selection;
    assert(!selection.close(1));
    selection.choose(1, 11);
    selection.choose(11, 12);
    assert(selection.close(12) == 1);
    assert(!selection.close(12));

    selection.choose(0, 11);
    assert(selection.close(11) == 0);
    selection.choose(1, 11);
    assert(!selection.close(2));
    selection.choose(1, 11);
    selection.observe(2);
    selection.choose(2, 12);
    assert(selection.close(12) == 2);
}

int main()
{
    checkSelection();
    checkNames();
    checkLordAccess();
    checkAmbiguity();
    std::cout << "Extra building page tests passed\n";
    return 0;
}
