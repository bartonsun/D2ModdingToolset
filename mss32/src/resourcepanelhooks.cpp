/*
 * This file is part of the modding toolset for Disciples 2.
 * (https://github.com/VladimirMakeev/D2ModdingToolset)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "resourcepanelhooks.h"
#include "dialoginterf.h"
#include "draganddropinterf.h"
#include "dynamiccast.h"
#include "gameutils.h"
#include "image2text.h"
#include "interface.h"
#include "mainview2.h"
#include "midclient.h"
#include "midclientcore.h"
#include "middragdropinterf.h"
#include "midgardobjectmap.h"
#include "midplayer.h"
#include "phase.h"
#include "phasegame.h"
#include "pictureinterf.h"
#include "popupdialoginterf.h"
#include "settings.h"
#include "textboxinterf.h"
#include "widgetinterf.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>

namespace hooks {

namespace {

using namespace game;

CDragAndDropInterfApi::Api::Constructor g_originalDragAndDropInterfCtor{};
CMainView2Api::Api::ShowDialog g_originalMainView2ShowDialog{};
CPhaseGame* g_phaseGame{};
CMidgardID g_currentPlayerId = emptyId;

struct ResourceDialogState
{
    RttiInfo<CInterfaceVftable> patched{};
    CInterfaceVftable* original{};
    CPhaseGame* phaseGame{};
};

std::map<CDialogInterf*, ResourceDialogState> resourceDialogs;

bool isResourceInterface(const char* dialogName)
{
    if (!dialogName || !gameSettings().showResourcePanel)
        return false;

    static constexpr std::array<const char*, 9> names{
        "DLG_CAPITAL", "DLG_CITY_STACK", "DLG_MERCHANT", "DLG_MERCENARIES", "DLG_MAGE",
        "DLG_TRAINING_CAMP", "DLG_RESOURCE_MARKET", "DLG_SITE_RESOURCE_MARKET",
        "DLG_BUILD_STRUCTURE",
    };
    for (const auto* name : names) {
        if (std::strcmp(dialogName, name) == 0)
            return true;
    }
    return false;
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

bool resourceImageDetached(CTextBoxInterf* text)
{
    if (!text || !text->data || !text->data->image2Text)
        return true;
    if (!text->interfaceData || !text->vftable || !text->vftable->getChild)
        return false;
    __try {
        auto* widget = static_cast<CWidgetInterf*>(
            text->vftable->getChild(text, &text->data->widgetChildIndex));
        return !widget || !widget->data || widget->data->images.length == 0;
    } __except (1) {
        return true;
    }
}

bool resourceImageTooSmall(CTextBoxInterf* text)
{
    if (!text || !text->data || !text->data->image2Text)
        return true;
    __try {
        const auto& area = text->data->image2Text->textArea;
        return area.right - area.left < 24 || area.bottom - area.top < 12;
    } __except (1) {
        return true;
    }
}

void setResourceText(CDialogInterf* dialog, const char* name, int value)
{
    if (!dialog || !name)
        return;

    const auto& dialogApi = CDialogInterfApi::get();
    if (dialogApi.showControl && dialog->data)
        dialogApi.showControl(dialog, dialog->data->dialogName, name);

    auto* control = dialogApi.findControl(dialog, name);
    auto* text = control ? static_cast<CTextBoxInterf*>(control) : nullptr;
    if (!text || !text->data)
        return;

    const auto valueText = std::to_string(value);
    const auto* current = text->data->text.string;
    const bool imageDetached = resourceImageDetached(text);
    const bool imageTooSmall = resourceImageTooSmall(text);
    if (current && std::strcmp(current, valueText.c_str()) == 0
        && text->data->image2Text && !imageDetached && !imageTooSmall)
        return;

    if (!imageDetached && !imageTooSmall && text->data->image2Text) {
        CImage2TextApi::get().setText(text->data->image2Text, valueText.c_str());
        StringApi::get().free(&text->data->text);
        StringApi::get().initFromString(&text->data->text, valueText.c_str());
    } else {
        CTextBoxInterfApi::get().setString(text, valueText.c_str());
    }
    if (text->vftable && text->vftable->onVisibilityChanged)
        text->vftable->onVisibilityChanged(text, 1, 1);
}

void refreshResourceTexts(CDialogInterf* dialog, CPhaseGame* phaseGame)
{
    if (!dialog)
        return;
    const auto* bank = currentPlayerBank(phaseGame ? phaseGame : g_phaseGame);
    if (!bank)
        return;

    setResourceText(dialog, "TXT_RESBAR_GOLD", bank->gold);
    setResourceText(dialog, "TXT_RESBAR_INFERNAL", bank->infernalMana);
    setResourceText(dialog, "TXT_RESBAR_LIFE", bank->lifeMana);
    setResourceText(dialog, "TXT_RESBAR_DEATH", bank->deathMana);
    setResourceText(dialog, "TXT_RESBAR_RUNIC", bank->runicMana);
    setResourceText(dialog, "TXT_RESBAR_GROVE", bank->groveMana);
}

void drawResourceTextWidgets(CDialogInterf* dialog, IMqRenderer2* renderer)
{
    if (!dialog || !dialog->data)
        return;

    const auto& api = CDialogInterfApi::get();
    for (const auto* name : {"TXT_RESBAR_GOLD", "TXT_RESBAR_INFERNAL", "TXT_RESBAR_LIFE",
                             "TXT_RESBAR_DEATH", "TXT_RESBAR_RUNIC", "TXT_RESBAR_GROVE"}) {
        auto* control = api.findControl(dialog, name);
        auto* text = control ? static_cast<CTextBoxInterf*>(control) : nullptr;
        if (!text || !text->data || !text->vftable || !text->vftable->getChild)
            continue;
        __try {
            auto* child = static_cast<CWidgetInterf*>(
                text->vftable->getChild(text, &text->data->widgetChildIndex));
            if (!child || !child->vftable)
                continue;
            if (child->vftable->onVisibilityChanged)
                child->vftable->onVisibilityChanged(child, 1, 1);
            if (child->vftable->draw)
                child->vftable->draw(child, renderer);
        } __except (1) {
        }
    }
}

void drawResourceImageWidgets(CDialogInterf* dialog, IMqRenderer2* renderer)
{
    if (!dialog || !dialog->data)
        return;
    const char* name = dialog->data->dialogName;
    if (!name || (std::strcmp(name, "DLG_CAPITAL") != 0
                  && std::strcmp(name, "DLG_BUILD_STRUCTURE") != 0))
        return;

    const auto& api = CDialogInterfApi::get();
    const char* const controls[] = {
        "RESBAR_ICON_DEATH", "RESBAR_ICON_RUNIC", "RESBAR_ICON_LIFE",
        "RESBAR_ICON_INFERNAL", "RESBAR_ICON_GROVE", "RESBAR_ICON_GOLD",
    };
    for (const auto* controlName : controls) {
        __try {
            if (api.showControl && dialog->data)
                api.showControl(dialog, dialog->data->dialogName, controlName);
            auto* control = api.findControl(dialog, controlName);
            if (!control || !control->vftable || !control->vftable->draw)
                continue;
            if (control->vftable->onVisibilityChanged)
                control->vftable->onVisibilityChanged(control, 1, 1);

            auto* picture = static_cast<CPictureInterf*>(control);
            auto* child = picture->data && control->vftable->getChild
                              ? control->vftable->getChild(
                                    control, &picture->data->widgetChildIndex)
                              : nullptr;
            if (child && child->vftable && child->vftable->draw) {
                if (child->vftable->onVisibilityChanged)
                    child->vftable->onVisibilityChanged(child, 1, 1);
                child->vftable->draw(child, renderer);
            } else {
                control->vftable->draw(control, renderer);
            }
        } __except (1) {
        }
    }
}

void __stdcall resourceDialogDraw(CInterface* base, IMqRenderer2* renderer)
{
    auto* dialog = static_cast<CDialogInterf*>(base);
    const auto found = resourceDialogs.find(dialog);
    if (found == resourceDialogs.end())
        return;
    auto& state = found->second;
    __try {
        refreshResourceTexts(dialog, state.phaseGame);
    } __except (1) {
    }
    state.original->draw(base, renderer);
    __try {
        drawResourceImageWidgets(dialog, renderer);
        drawResourceTextWidgets(dialog, renderer);
    } __except (1) {
    }
}

void __fastcall resourceDialogDtor(CInterface* base, int, char flags)
{
    const auto found = resourceDialogs.find(static_cast<CDialogInterf*>(base));
    if (found == resourceDialogs.end())
        return;
    auto* original = found->second.original;
    base->vftable = original;
    resourceDialogs.erase(found);
    original->destructor(base, flags);
}

void initializeResourceDialog(CDialogInterf* dialog, CPhaseGame* phaseGame)
{
    if (!gameSettings().showResourcePanel)
        return;
    __try {
        if (!dialog || !dialog->data || !dialog->vftable)
            return;
        if (!CDialogInterfApi::get().findControl(dialog, "TXT_RESBAR_GOLD"))
            return;

        auto result = resourceDialogs.try_emplace(dialog);
        if (!result.second) {
            if (phaseGame)
                result.first->second.phaseGame = phaseGame;
            refreshResourceTexts(dialog, phaseGame);
            return;
        }

        auto& state = result.first->second;
        state.original = dialog->vftable;
        state.phaseGame = phaseGame ? phaseGame : g_phaseGame;
        state.patched.locator =
            reinterpret_cast<const CompleteObjectLocator* const*>(state.original)[-1];
        state.patched.vftable = *state.original;
        state.patched.vftable.draw = resourceDialogDraw;
        state.patched.vftable.destructor =
            reinterpret_cast<CInterfaceVftable::Destructor>(resourceDialogDtor);
        dialog->vftable = &state.patched.vftable;
        refreshResourceTexts(dialog, state.phaseGame);
    } __except (1) {
    }
}

} // namespace

void drawResourcePanelOverlay(game::CDialogInterf* dialog, game::IMqRenderer2* renderer)
{
    if (!dialog || !gameSettings().showResourcePanel)
        return;
    const auto found = resourceDialogs.find(dialog);
    if (found == resourceDialogs.end())
        return;
    auto& state = found->second;
    __try {
        refreshResourceTexts(dialog, state.phaseGame);
        drawResourceImageWidgets(dialog, renderer);
        drawResourceTextWidgets(dialog, renderer);
    } __except (1) {
    }
}

void** resourcePanelDragAndDropOriginalSlot()
{
    return reinterpret_cast<void**>(&g_originalDragAndDropInterfCtor);
}

void** resourcePanelMainViewShowDialogOriginalSlot()
{
    return reinterpret_cast<void**>(&g_originalMainView2ShowDialog);
}

void rememberResourcePanelPhase(game::CPhaseGame* phaseGame)
{
    if (phaseGame) {
        g_phaseGame = phaseGame;
        if (phaseGame->data && phaseGame->data->currentPlayerId != game::emptyId)
            g_currentPlayerId = phaseGame->data->currentPlayerId;
    }
}

void attachResourcePanelToDialog(game::CDialogInterf* dialog)
{
    initializeResourceDialog(dialog, g_phaseGame);
}

game::CDragAndDropInterf* __fastcall dragAndDropInterfCtorHooked(
    game::CDragAndDropInterf* thisptr,
    int /*%edx*/,
    const char* dialogName,
    void* task,
    bool a8)
{
    using namespace game;
    if (!g_originalDragAndDropInterfCtor)
        return thisptr;

    auto* result = g_originalDragAndDropInterfCtor(thisptr, dialogName, static_cast<ITask*>(task), a8);
    if (!result)
        return result;

    auto* dialog = result->dragAndDropInterfData
                       ? result->dragAndDropInterfData->dialogInterf
                       : nullptr;
    const char* actualDialogName = dialogName;
    if (dialog && dialog->data && dialog->data->dialogName[0] != '\0')
        actualDialogName = dialog->data->dialogName;

    if (isResourceInterface(actualDialogName))
        initializeResourceDialog(dialog, g_phaseGame);

    return result;
}

void __fastcall mainView2ShowDialogResourceHooked(game::CMainView2* thisptr,
                                                  int /*%edx*/,
                                                  const char* dialogName)
{
    using namespace game;
    if (!g_originalMainView2ShowDialog)
        return;

    g_originalMainView2ShowDialog(thisptr, dialogName);
    if (!thisptr)
        return;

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

    rememberResourcePanelPhase(thisptr->phaseGame);
    if (isResourceInterface(actualDialogName)) {
        initializeResourceDialog(thisptr->dialogInterf, thisptr->phaseGame);
        if (thisptr->resourcePopup && thisptr->resourcePopup != thisptr->dialogInterf)
            initializeResourceDialog(thisptr->resourcePopup, thisptr->phaseGame);
    }
}

} // namespace hooks
