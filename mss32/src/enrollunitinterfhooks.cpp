/*
 * This file is part of the modding toolset for Disciples 2.
 * (https://github.com/VladimirMakeev/D2ModdingToolset)
 * Copyright (C) 2026 Alexey Voskresensky.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "button.h"
#include "defaultresourcecosts.h"
#include "dialoginterf.h"
#include "enrollunitinterf.h"
#include "enrollunitinterfhooks.h"
#include "midgardid.h"
#include "originalfunctions.h"
#include "idvector.h"
#include "image2text.h"
#include "listbox.h"
#include "menubase.h"
#include "pricedisplayhooks.h"
#include "recruitmentpricehooks.h"
#include "recruitmentpricetext.h"
#include "d2string.h"
#include "dynamiccast.h"
#include "unitutils.h"
#include "usunitimpl.h"
#include "ussoldier.h"
#include "ussoldierimpl.h"
#include "utils.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>
#include <spdlog/spdlog.h>

namespace hooks {

namespace {

game::CDialogInterf* g_mercenaryDialog{};
game::CTextBoxInterf* g_mercenaryPrice{};
game::CTextBoxInterf* g_mercenaryDisplay{};
std::vector<game::Bank> g_mercenaryCosts;
std::vector<game::Bank> g_hireLeaderCosts;
std::vector<game::Bank> g_pendingMercenaryCosts;
bool g_hireList{};

int priceGoldFromDetailText(const char* nativeValue)
{
    if (!nativeValue)
        return -1;
    const char* marker = std::strstr(nativeValue, "\xD6\xE5\xED\xE0:");
    if (!marker)
        marker = std::strstr(nativeValue, "Price:");
    if (marker) {
        marker += marker[0] == 'P' ? 6 : 5;
        while (*marker && (*marker < '0' || *marker > '9'))
            ++marker;
        return *marker ? std::atoi(marker) : -1;
    }

    static constexpr char ruGold[] = "\xE7\xEE\xEB\xEE\xF2\xFB\xF5";
    marker = std::strstr(nativeValue, ruGold);
    if (!marker)
        return -1;
    const char* end = marker;
    while (end > nativeValue && (end[-1] == ' ' || end[-1] == '\t'))
        --end;
    const char* begin = end;
    while (begin > nativeValue && begin[-1] >= '0' && begin[-1] <= '9')
        --begin;
    return begin < end ? std::atoi(begin) : -1;
}

bool isMercenaryDialog(const game::CDialogInterf* dialog)
{
    return dialog && dialog->data
           && std::strcmp(dialog->data->dialogName, "DLG_MERCENARIES") == 0;
}

bool isHireLeaderDialog(const game::CDialogInterf* dialog)
{
    if (!dialog || !dialog->data)
        return false;
    if (std::strcmp(dialog->data->dialogName, "DLG_HIRE_LEADER_2") == 0
        || std::strcmp(dialog->data->dialogName, "DLG_HIRE_LEADER") == 0) {
        return true;
    }
    const auto& dialogApi = game::CDialogInterfApi::get();
    if (!dialogApi.findControl || !dialogApi.findListBox
        || !dialogApi.findControl(const_cast<game::CDialogInterf*>(dialog),
                                   "LBOX_LEADER")) {
        return false;
    }
    return dialogApi.findListBox(const_cast<game::CDialogInterf*>(dialog),
                                 "LBOX_LEADER")
           != nullptr;
}

bool isRecruitmentDialog(const game::CDialogInterf* dialog)
{
    return isMercenaryDialog(dialog) || isHireLeaderDialog(dialog);
}

void clearHireLeaderDisplayResources()
{
    g_hireLeaderCosts.clear();
    g_hireList = false;
}

void repaintHireList(game::CDialogInterf* dialog)
{
    const auto& dialogApi = game::CDialogInterfApi::get();
    const auto& listApi = game::CListBoxInterfApi::get();
    if (!dialog || !dialogApi.findControl || !dialogApi.findListBox || !listApi.setSelectedIndex
        || !dialogApi.findControl(dialog, "LBOX_LEADER")) {
        return;
    }
    auto* list = dialogApi.findListBox(dialog, "LBOX_LEADER");
    if (!list || !list->listBoxData)
        return;
    __try {
        int selected = list->listBoxData->selectedElement;
        if (listApi.selectedIndex && listApi.selectedIndex(list) >= 0)
            selected = listApi.selectedIndex(list);
        listApi.setSelectedIndex(list, std::max(selected, 0));
    } __except (1) {
        spdlog::debug("[MERCENARY_COST] hire-list repaint skipped");
    }
}

void expandMercenaryPriceArea(game::CDialogInterf* dialog)
{
    using namespace game;
    if (!dialog || !dialog->data)
        return;

    auto* price = CDialogInterfApi::get().findTextBox(dialog, "TXT_PRICE");
    if (!price || !price->vftable || !price->vftable->getArea
        || !price->vftable->setArea)
        return;
    const auto* current = price->vftable->getArea(price);
    if (!current)
        return;
    auto priceArea = *current;
    constexpr int minHeight = 96;
    if (priceArea.bottom - priceArea.top >= minHeight)
        return;

    priceArea.top = priceArea.bottom - minHeight;
    price->vftable->setArea(price, &priceArea);
}

game::CDialogInterf* parentMercenaryDialog(game::CTextBoxInterf* textBox)
{
    using namespace game;
    if (!textBox || !textBox->interfaceData)
        return nullptr;
    CInterface* current = textBox;
    for (int depth = 0; current && depth < 10; ++depth) {
        if (!current->interfaceData || !current->interfaceData->parent)
            break;
        current = current->interfaceData->parent;
        auto* dialog = reinterpret_cast<CDialogInterf*>(current);
        if (isMercenaryDialog(dialog))
            return dialog;
    }
    return nullptr;
}

} // namespace

bool getCachedMercenaryCostForText(const char* nativeValue, game::Bank& result)
{
    const auto gold = priceGoldFromDetailText(nativeValue);
    if (gold < 0)
        return false;

    const auto findCost = [gold, &result](const std::vector<game::Bank>& costs,
                                          bool preferExtra) {
        if (preferExtra) {
            for (const auto& cost : costs) {
                if (cost.gold == gold
                    && (cost.infernalMana || cost.lifeMana || cost.deathMana
                        || cost.runicMana || cost.groveMana)) {
                    result = cost;
                    return true;
                }
            }
            return false;
        }
        for (const auto& cost : costs) {
            if (cost.gold == gold) {
                result = cost;
                return true;
            }
        }
        return false;
    };

    if (findCost(g_pendingMercenaryCosts, true)
        || findCost(g_mercenaryCosts, true)
        || findCost(g_hireLeaderCosts, true))
        return true;
    if (findCost(g_pendingMercenaryCosts, false)
        || findCost(g_mercenaryCosts, false)
        || findCost(g_hireLeaderCosts, false))
        return true;

    if (!g_mercenaryDialog || !isRecruitmentDialog(g_mercenaryDialog))
        return false;
    if (!lookupUnitEnrollResourceCostByGold(gold, result))
        return false;
    return true;
}

void primePendingMercenaryCosts(const game::IdVector* unitsVector)
{
    g_pendingMercenaryCosts.clear();
    if (!unitsVector || !unitsVector->bgn || !unitsVector->end)
        return;

    for (auto* id = unitsVector->bgn; id && id < unitsVector->end; ++id) {
        auto* impl = getUnitImpl(id);
        if (!impl)
            continue;
        auto* soldier = game::gameFunctions().castUnitImplToSoldier(impl);
        if (!soldier)
            continue;

        game::Bank cost{};
        if (soldier->vftable && soldier->vftable->getEnrollCost) {
            if (const auto* nativeCost = soldier->vftable->getEnrollCost(soldier))
                cost = *nativeCost;
        }
        game::Bank dbfCost{};
        if (lookupUnitResourceCost(idToString(id, true),
                                   ResourceCostKind::Enroll, dbfCost)) {
            cost = dbfCost;
        }
        g_pendingMercenaryCosts.push_back(cost);
    }
}

game::CEnrollUnitInterf* __fastcall enrollUnitInterfCtorHooked(game::CEnrollUnitInterf* thisptr,
                                                               int /*edx*/,
                                                               int a2,
                                                               int functor,
                                                               int a4,
                                                               int vfDelta,
                                                               game::IdVector* unitsVector,
                                                               bool isHireUnit)
{
    using namespace game;

    primePendingMercenaryCosts(unitsVector);
    auto result = getOriginalFunctions().enrollUnitInterfCtor(thisptr, a2, functor, a4, vfDelta,
                                                              unitsVector, isHireUnit);

    if (unitsVector->size() == 0) {
        g_pendingMercenaryCosts.clear();
        clearHireLeaderDisplayResources();
        g_mercenaryDialog = nullptr;
        g_mercenaryPrice = nullptr;
        g_mercenaryDisplay = nullptr;
        g_mercenaryCosts.clear();
        auto dialog = EnrollUnitInterfApi::get().getDialog(thisptr);
        auto button = game::CDialogInterfApi::get().findButton(dialog, "BTN_HIRE_LEADER");
        if (button) {
            button->vftable->setEnabled(button, false);
        }
    } else {
        auto dialog = EnrollUnitInterfApi::get().getDialog(thisptr);
        if (!isHireLeaderDialog(dialog)) {
            clearHireLeaderDisplayResources();
        }
        g_mercenaryDialog = nullptr;
        g_mercenaryPrice = nullptr;
        g_mercenaryDisplay = nullptr;
        g_mercenaryCosts.clear();
        const bool mercenaryDialog = isMercenaryDialog(dialog);
        const bool hireLeaderDialog = isHireLeaderDialog(dialog);
        if ((mercenaryDialog || hireLeaderDialog) && unitsVector->bgn) {
            const auto& dialogApi = CDialogInterfApi::get();
            if (hireLeaderDialog) {
                clearHireLeaderDisplayResources();
            }
            if (mercenaryDialog) {
                g_mercenaryDialog = dialog;
                g_mercenaryPrice = dialogApi.findTextBox(dialog, "TXT_PRICE");
                g_mercenaryDisplay = dialogApi.findTextBox(dialog, "TXT_DISPLAY1");
                expandMercenaryPriceArea(dialog);
            }
            game::Bank firstCost{};
            bool haveFirstCost = false;
            for (auto* id = unitsVector->bgn; id && id < unitsVector->end; ++id) {
                auto* impl = getUnitImpl(id);
                if (!impl) {
                    if (hireLeaderDialog) {
                        g_hireLeaderCosts.emplace_back();
                    }
                    continue;
                }
                auto* soldier = game::gameFunctions().castUnitImplToSoldier(impl);
                if (soldier) {
                    game::Bank cost{};
                    if (soldier->vftable && soldier->vftable->getEnrollCost) {
                        if (const auto* nativeCost = soldier->vftable->getEnrollCost(soldier))
                            cost = *nativeCost;
                    }
                    game::Bank dbfCost{};
                    if (lookupUnitResourceCost(idToString(id, true),
                                               ResourceCostKind::Enroll, dbfCost)) {
                        cost = dbfCost;
                        if (auto* soldierImpl = getSoldierImpl(impl); soldierImpl
                            && soldierImpl->data) {
                            soldierImpl->data->enrollCost = dbfCost;
                        }
                        if (!haveFirstCost) {
                            firstCost = dbfCost;
                            haveFirstCost = true;
                        }
                    }
                    g_mercenaryCosts.push_back(cost);
                    if (hireLeaderDialog) {
                        g_hireLeaderCosts.push_back(cost);
                    }
                } else if (hireLeaderDialog) {
                    g_hireLeaderCosts.emplace_back();
                }
            }
            if (mercenaryDialog && haveFirstCost) {
                setFullBankPrice(dialog, "TXT_PRICE", firstCost);
            }
            if (mercenaryDialog) {
                if (g_mercenaryDisplay && g_mercenaryDisplay->data
                    && g_mercenaryDisplay->data->text.string) {
                    updateMercenaryPriceFromTextBox(
                        g_mercenaryDisplay, g_mercenaryDisplay->data->text.string);
                }
                if (g_mercenaryPrice && g_mercenaryPrice->data
                    && g_mercenaryPrice->data->text.string) {
                    updateMercenaryPriceFromTextBox(
                        g_mercenaryPrice, g_mercenaryPrice->data->text.string);
                }
            }
            if (hireLeaderDialog) {
                g_hireList = true;
                repaintHireList(dialog);
            }
        }
    }

    g_pendingMercenaryCosts.clear();

    return result;
}

namespace {

std::string recruitmentPrice(const game::Bank& cost)
{
    game::Bank gold{};
    gold.gold = cost.gold;
    auto price = formatBankPrice(gold);
    auto extra = formatBankPriceWithoutGold(cost);
    for (std::size_t position = 0; position < extra.size();) {
        if (extra[position] != '\r' && extra[position] != '\n') {
            ++position;
            continue;
        }
        const auto start = position;
        while (position < extra.size()
               && (extra[position] == '\r' || extra[position] == '\n')) {
            ++position;
        }
        extra.replace(start, position - start, " \xE8 ");
        position = start + 3;
    }
    if (!extra.empty()) {
        if (!price.empty())
            price += std::string{" \xE8 "};
        price += extra;
    }
    return price;
}

bool makeRecruitmentPriceText(const char* nativeValue, std::string& result,
                              bool& paragraph)
{
    if (!nativeValue || !*nativeValue)
        return false;
    const auto applyCost = [&](const game::Bank& cost) {
        const auto price = recruitmentPrice(cost);
        paragraph = RecruitmentPriceText::replaceHireSentence(nativeValue, price, result);
        if (paragraph)
            return true;

        paragraph = RecruitmentPriceText::replaceDetailPrice(nativeValue, price, result);
        return paragraph;
    };

    game::Bank cost{};
    if (getCachedMercenaryCostForText(nativeValue, cost) && applyCost(cost))
        return true;

    if (getActiveRecruitmentCost(cost) && applyCost(cost))
        return true;
    return false;
}

void refreshMercenaryDetailForResourceHookImpl(game::CDialogInterf* dialog)
{
    __try {
        if (!dialog || !isRecruitmentDialog(dialog))
            return;
        if (isMercenaryDialog(dialog))
            g_hireList = false;
        const auto& api = game::CDialogInterfApi::get();
        const auto refreshTextControl = [](game::CTextBoxInterf* text) {
            if (!text || !text->data)
                return;
            if (text->data->text.string)
                updateMercenaryPriceFromTextBox(text, text->data->text.string);
            if (text->data->image2Text && text->data->image2Text->text.string)
                tryUpdateMercenaryImageText(text->data->image2Text,
                                            text->data->image2Text->text.string);
        };
        for (const auto* name : {"TXT_PRICE", "TXT_DISPLAY1", "TXT_UNIT_INFO",
                                 "TXT_INFO", "TXT_COST", "TXT_GOLD"}) {
            auto* control = api.findControl(dialog, name);
            if (!control)
                continue;
            refreshTextControl(static_cast<game::CTextBoxInterf*>(control));
        }

        if (dialog->data->childControls.length && dialog->data->childControls.head) {
            const auto& rtti = game::RttiApi::rtti();
            const auto dynamicCast = game::RttiApi::get().dynamicCast;
            for (auto it = dialog->data->childControls.begin();
                 it != dialog->data->childControls.end(); ++it) {
                auto* control = api.findControl(dialog, it->first);
                if (!control || !dynamicCast)
                    continue;
                auto* text = static_cast<game::CTextBoxInterf*>(
                    dynamicCast(control, 0, rtti.CInterfaceType,
                                rtti.CTextBoxInterfType, 0));
                refreshTextControl(text);
            }
        }
    } __except (1) {
        spdlog::debug("[MERCENARY_COST] detail-card refresh skipped after invalid UI state");
    }
}

void updateMercenaryPriceFromTextBoxImpl(game::CTextBoxInterf* textBox,
                                         const char* nativeValue)
{
    if (!textBox || !getOriginalFunctions().textBoxSetString)
        return;
    std::string text;
    bool paragraph{};
    if (!makeRecruitmentPriceText(nativeValue, text, paragraph) || text == nativeValue)
        return;
    if (paragraph) {
        if (auto* dialog = parentMercenaryDialog(textBox))
            expandMercenaryPriceArea(dialog);
    }
    getOriginalFunctions().textBoxSetString(textBox, text.c_str());
}

} // namespace

void refreshMercenaryDetailForResourceHook(game::CDialogInterf* dialog)
{
    refreshMercenaryDetailForResourceHookImpl(dialog);
}

bool tryUpdateMercenaryImageText(game::CImage2Text* image, const char* nativeValue)
{
    if (!image || g_hireList || !getOriginalFunctions().image2TextSetText)
        return false;
    std::string text;
    bool paragraph{};
    if (!makeRecruitmentPriceText(nativeValue, text, paragraph) || text == nativeValue)
        return false;
    getOriginalFunctions().image2TextSetText(image, text.c_str());
    return true;
}

void updateMercenaryPriceFromTextBox(game::CTextBoxInterf* textBox,
                                     const char* nativeValue)
{
    __try {
        updateMercenaryPriceFromTextBoxImpl(textBox, nativeValue);
    } __except (1) {
        spdlog::debug("[MERCENARY_COST] skipped stale dialog refresh");
    }
}

void rememberMercenaryDialogForResourceHook(game::CDialogInterf* dialog)
{
    __try {
        if (dialog && isRecruitmentDialog(dialog)) {
            g_mercenaryDialog = dialog;
            if (isMercenaryDialog(dialog)) {
                g_mercenaryPrice = game::CDialogInterfApi::get().findTextBox(dialog, "TXT_PRICE");
                g_mercenaryDisplay = game::CDialogInterfApi::get().findTextBox(dialog, "TXT_DISPLAY1");
                expandMercenaryPriceArea(dialog);
            }
        } else if (dialog && g_mercenaryDialog && g_mercenaryDialog != dialog) {
            g_mercenaryDialog = nullptr;
        }
    } __except (1) {
        spdlog::debug("[MERCENARY_COST] resource dialog refresh skipped after invalid UI state");
    }
}

} // namespace hooks
