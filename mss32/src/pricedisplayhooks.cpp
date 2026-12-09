/*
 * This file is part of the modding toolset for Disciples 2.
 * (https://github.com/VladimirMakeev/D2ModdingToolset)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "pricedisplayhooks.h"
#include "buildstructinterfhooks.h"
#include "currency.h"
#include "dialoginterf.h"
#include "draganddropinterf.h"
#include "enrollunitinterfhooks.h"
#include "gameutils.h"
#include "itemtransferhooks.h"
#include "mainview2.h"
#include "midclient.h"
#include "midclientcore.h"
#include "midgardmsgbox.h"
#include "midgardobjectmap.h"
#include "midplayer.h"
#include "phase.h"
#include "phasegame.h"
#include "popupdialoginterf.h"
#include "textboxinterf.h"
#include "trainingcosthooks.h"
#include "utils.h"

#include <cstdint>
#include <cstring>
#include <fmt/format.h>
#include <initializer_list>
#include <string>

namespace hooks {

namespace {

using namespace game;

CDragAndDropInterfApi::Api::Constructor g_originalDragAndDropCtor{};
CMainView2Api::Api::ShowDialog g_originalMainView2ShowDialog{};
CMidgardMsgBoxApi::Api::Constructor g_originalMidgardMsgBoxCtor{};
CPhaseGame* g_phaseGame{};
CMidgardID g_currentPlayerId = emptyId;

struct CurrencyLabel
{
    const char* textId;
    const char* fallback;
    std::int16_t game::Bank::*value;
};

constexpr CurrencyLabel currencyLabels[] = {
    {"X005TA0055", "Gold: %QTY%", &game::Bank::gold},
    {"X005TA0056", "Runic mana: %QTY%", &game::Bank::runicMana},
    {"X005TA0057", "Death mana: %QTY%", &game::Bank::deathMana},
    {"X005TA0058", "Life mana: %QTY%", &game::Bank::lifeMana},
    {"X005TA0059", "Infernal mana: %QTY%", &game::Bank::infernalMana},
    {"X160TA0001", "Grove mana: %QTY%", &game::Bank::groveMana},
};

void trimLineEnd(std::string& text)
{
    while (!text.empty() && (text.back() == '\r' || text.back() == '\n'))
        text.pop_back();
}

void appendCurrency(std::string& result, const CurrencyLabel& label, int quantity)
{
    if (quantity == 0)
        return;

    auto text = getInterfaceText(label.textId);
    if (text.empty())
        text = label.fallback;
    trimLineEnd(text);

    const auto quantityText = fmt::format("{}", quantity);
    if (!replace(text, "%QTY%", quantityText)) {
        if (!text.empty())
            text += " ";
        text += quantityText;
    }

    if (!result.empty())
        result.push_back('\n');
    result += text;
}

std::string formatBankPriceCompactImpl(const game::Bank& bank)
{
    std::string result;
    for (const auto& label : currencyLabels) {
        const auto quantity = bank.*(label.value);
        if (quantity == 0)
            continue;

        auto text = getInterfaceText(label.textId);
        if (text.empty())
            text = label.fallback;
        trimLineEnd(text);
        const auto quantityText = fmt::format("{}", quantity);
        if (!replace(text, "%QTY%", quantityText)) {
            if (!text.empty())
                text += " ";
            text += quantityText;
        }
        if (!result.empty())
            result += ", ";
        result += text;
    }
    return result;
}

bool isCompactPriceControl(const char* controlName)
{
    if (!controlName)
        return false;
    return std::strcmp(controlName, "TXT_GOLD") == 0
           || std::strcmp(controlName, "TXT_COST") == 0;
}

const Bank* currentPlayerBank(CPhaseGame* phaseGame)
{
    if (phaseGame && phaseGame->data && phaseGame->data->currentPlayerId != emptyId)
        g_currentPlayerId = phaseGame->data->currentPlayerId;
    if (g_currentPlayerId == emptyId)
        return nullptr;

    const auto findBank = [&](const IMidgardObjectMap* objectMap) -> const Bank* {
        if (!objectMap)
            return nullptr;
        const auto* player = getPlayer(objectMap, &g_currentPlayerId);
        return player ? &player->bank : nullptr;
    };
    if (phaseGame && phaseGame->data && phaseGame->data->midClient
        && phaseGame->data->midClient->core.data
        && phaseGame->data->midClient->core.data->dataCache) {
        if (const auto* bank = findBank(phaseGame->data->midClient->core.data->dataCache))
            return bank;
    }
    if (const auto* bank = findBank(getObjectMap()))
        return bank;
    if (const auto* bank = findBank(getServerObjectMap()))
        return bank;
    if (phaseGame && phaseGame->data) {
        if (const auto* bank = findBank(CPhaseApi::get().getDataCache(&phaseGame->phase)))
            return bank;
    }
    return nullptr;
}

game::CMidgardMsgBox* callMidgardMsgBoxCtorWithCityPrice(
    game::CMidgardMsgBox* thisptr,
    const char* message,
    int showYesNoButtons,
    void* buttonHandler,
    void* updateHandler,
    const char* dialogName)
{
    std::string patchedMessage;
    const char* messageForNative = message;
    if (patchCityUpgradeMessage(message, patchedMessage)
        || patchBuildingConfirmationMessage(message, patchedMessage))
        messageForNative = patchedMessage.c_str();
    return g_originalMidgardMsgBoxCtor(
        thisptr, messageForNative, showYesNoButtons,
        reinterpret_cast<game::CMidMsgBoxButtonHandler*>(buttonHandler),
        reinterpret_cast<game::CMidMsgBoxUpdateHandler*>(updateHandler), dialogName);
}

} // namespace

std::string formatBankPrice(const game::Bank& bank)
{
    std::string result;
    for (const auto& label : currencyLabels)
        appendCurrency(result, label, bank.*(label.value));
    return result;
}

std::string formatBankPriceCompact(const game::Bank& bank)
{
    return formatBankPriceCompactImpl(bank);
}

std::string formatBankPriceWithoutGold(const game::Bank& bank)
{
    std::string result;
    for (std::size_t i = 1; i < sizeof(currencyLabels) / sizeof(currencyLabels[0]); ++i)
        appendCurrency(result, currencyLabels[i], bank.*(currencyLabels[i].value));
    return result;
}

void setFullBankPrice(game::CTextBoxInterf* text, const game::Bank& bank)
{
    using namespace game;
    if (!text || !text->data)
        return;

    const auto value = formatBankPrice(bank);
    CTextBoxInterfApi::get().setString(text, value.c_str());
}

void setFullBankPrice(game::CDialogInterf* dialog,
                      const char* controlName,
                      const game::Bank& bank)
{
    using namespace game;
    if (!dialog || !controlName || !dialog->data)
        return;
    const auto& api = CDialogInterfApi::get();
    if (!api.findControl(dialog, controlName))
        return;
    auto* text = api.findTextBox(dialog, controlName);
    if (!text || !text->data)
        return;
    if (isCompactPriceControl(controlName)) {
        const auto value = formatBankPriceCompact(bank);
        CTextBoxInterfApi::get().setString(text, value.c_str());
    } else {
        setFullBankPrice(text, bank);
    }
}

void setFullBankPrice(game::CDialogInterf* dialog,
                      const game::Bank& bank,
                      std::initializer_list<const char*> controlNames)
{
    using namespace game;
    if (!dialog || !dialog->data)
        return;

    const auto& api = CDialogInterfApi::get();
    for (const auto* controlName : controlNames) {
        if (!controlName || !api.findControl(dialog, controlName))
            continue;
        auto* text = api.findTextBox(dialog, controlName);
        if (!text)
            continue;
        if (isCompactPriceControl(controlName)) {
            const auto value = formatBankPriceCompact(bank);
            CTextBoxInterfApi::get().setString(text, value.c_str());
        } else {
            setFullBankPrice(text, bank);
        }
        return;
    }
}

void rememberPricePhase(game::CPhaseGame* phaseGame)
{
    if (phaseGame) {
        g_phaseGame = phaseGame;
        if (phaseGame->data && phaseGame->data->currentPlayerId != game::emptyId)
            g_currentPlayerId = phaseGame->data->currentPlayerId;
    }
}

int currentPlayerGold()
{
    __try {
        const auto* bank = currentPlayerBank(g_phaseGame);
        return bank ? bank->gold : -1;
    } __except (1) {
        return -1;
    }
}

void** priceDragAndDropOriginalSlot()
{
    return reinterpret_cast<void**>(&g_originalDragAndDropCtor);
}

void** priceMainViewShowDialogOriginalSlot()
{
    return reinterpret_cast<void**>(&g_originalMainView2ShowDialog);
}

void** priceMidgardMsgBoxOriginalSlot()
{
    return reinterpret_cast<void**>(&g_originalMidgardMsgBoxCtor);
}

game::CDragAndDropInterf* __fastcall priceDragAndDropCtorHooked(
    game::CDragAndDropInterf* thisptr,
    int /*%edx*/,
    const char* dialogName,
    void* task,
    bool a8)
{
    using namespace game;
    if (!g_originalDragAndDropCtor)
        return thisptr;
    auto* result = g_originalDragAndDropCtor(thisptr, dialogName, static_cast<ITask*>(task), a8);
    if (result && result->dragAndDropInterfData) {
        rememberMercenaryDialogForResourceHook(result->dragAndDropInterfData->dialogInterf);
    }
    return result;
}

void __fastcall mainView2ShowDialogPriceHooked(game::CMainView2* thisptr,
                                               int /*%edx*/,
                                               const char* dialogName)
{
    using namespace game;
    if (!g_originalMainView2ShowDialog)
        return;

    g_originalMainView2ShowDialog(thisptr, dialogName);
    if (!thisptr)
        return;

    rememberPricePhase(thisptr->phaseGame);

    const char* actualDialogName = dialogName;
    if ((!actualDialogName || !*actualDialogName) && thisptr->dialogInterf
        && thisptr->dialogInterf->data) {
        actualDialogName = thisptr->dialogInterf->data->dialogName;
    }
    if ((!actualDialogName || !*actualDialogName) && thisptr->resourcePopup
        && thisptr->resourcePopup->data) {
        actualDialogName = thisptr->resourcePopup->data->dialogName;
    }
    if (!actualDialogName || !*actualDialogName)
        return;

    auto refreshConfirmation = [](game::CDialogInterf* candidate) {
        if (!candidate)
            return;
        __try {
            if (!candidate->data)
                return;
            const char* name = candidate->data->dialogName;
            if (std::strcmp(name, "DLG_MESSAGE_BOX") == 0
                || std::strcmp(name, "DLG_MESSAGEBOX") == 0
                || std::strcmp(name, "DLG_TRAINING_CONFIRM") == 0) {
                applyCityUpgradeConfirmationToDialog(candidate);
                applyTrainingConfirmationToDialog(candidate);
            }
        } __except (1) {
        }
    };

    refreshConfirmation(thisptr->dialogInterf);
    refreshConfirmation(thisptr->resourcePopup);
    if (thisptr->popupDialog) {
        __try {
            auto* popup = reinterpret_cast<game::CPopupDialogInterf*>(thisptr->popupDialog);
            refreshConfirmation(popup->dialog ? *popup->dialog : nullptr);
        } __except (1) {
        }
    }

    rememberMercenaryDialogForResourceHook(thisptr->dialogInterf);
    refreshMercenaryDetailForResourceHook(thisptr->dialogInterf);

    if (isMerchantItemDialogName(actualDialogName)
        || std::strcmp(actualDialogName, "DLG_MERCHANT") == 0) {
        refreshMerchantItemPopup(thisptr->dialogInterf);
        if (thisptr->resourcePopup && thisptr->resourcePopup != thisptr->dialogInterf)
            refreshMerchantItemPopup(thisptr->resourcePopup);
        if (thisptr->popupDialog
            && thisptr->popupDialog != reinterpret_cast<CInterface*>(thisptr->dialogInterf)) {
            __try {
                auto* popup = reinterpret_cast<CPopupDialogInterf*>(thisptr->popupDialog);
                refreshMerchantItemPopup(popup->dialog ? *popup->dialog : nullptr);
            } __except (1) {
            }
        }
    }
}

game::CMidgardMsgBox* __fastcall midgardMsgBoxCtorPriceHooked(
    game::CMidgardMsgBox* thisptr,
    int /*%edx*/,
    const char* message,
    int showYesNoButtons,
    void* buttonHandler,
    void* updateHandler,
    const char* dialogName)
{
    if (!g_originalMidgardMsgBoxCtor)
        return thisptr;
    auto* result = callMidgardMsgBoxCtorWithCityPrice(
        thisptr, message, showYesNoButtons, buttonHandler, updateHandler, dialogName);
    __try {
        if (result && result->data && result->data->dialogInterf) {
            applyCityUpgradeConfirmationToDialog(result->data->dialogInterf);
            applyTrainingConfirmationToDialog(result->data->dialogInterf);
            auto* info = game::CDialogInterfApi::get().findTextBox(
                result->data->dialogInterf, "TXT_INFO");
            if (info && info->data && info->data->text.string)
                updateBuildingConfirmationFromTextBox(info, info->data->text.string);
        }
    } __except (1) {
    }
    return result;
}

} // namespace hooks
