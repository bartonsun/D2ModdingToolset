/*
 * This file is part of the modding toolset for Disciples 2.
 * (https://github.com/VladimirMakeev/D2ModdingToolset)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "battleroundhooks.h"
#include "battleviewerinterf.h"
#include "dialoginterf.h"
#include "draganddropinterf.h"
#include "dynamiccast.h"
#include "image2text.h"
#include "mqrect.h"
#include "settings.h"
#include "textboxinterf.h"
#include "widgetinterf.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>

namespace hooks {
namespace {

using namespace game;
constexpr char roundControl[] = "TXT_BATTLE_ROUND";

struct RoundDialogState
{
    RttiInfo<CInterfaceVftable> patched{};
    CInterfaceVftable* original{};
    int round{1};
};

std::map<CDialogInterf*, RoundDialogState> roundDialogs;
bool roundLayoutValid{};
BattleRoundLayout roundLayout{};
CDragAndDropInterfApi::Api::Constructor g_originalDragAndDropCtor{};

bool placeRoundControl(CDialogInterf* dialog, CTextBoxInterf* text)
{
    if (!roundLayoutValid || !dialog->data || !text->vftable || !text->vftable->getArea
        || !text->vftable->setArea
        || std::strcmp(dialog->data->dialogName, "DLG_BATTLE_A") == 0)
        return false;

    const int* counter = roundLayout.counter;
    const int centerX = (counter[0] + counter[2]) / 2;
    const char* anchorName = "TOG_AUTOBATTLE";
    const int* anchorA = roundLayout.autoBattle;
    if (centerX < roundLayout.leftGroup[2]) {
        anchorName = "IMG_LUNITGROUPBG";
        anchorA = roundLayout.leftGroup;
    } else if (centerX >= roundLayout.rightGroup[0]) {
        anchorName = "IMG_RUNITGROUPBG";
        anchorA = roundLayout.rightGroup;
    }

    auto* anchor = CDialogInterfApi::get().findControl(dialog, anchorName);
    if (!anchor || !anchor->vftable || !anchor->vftable->getArea)
        return false;
    const auto* anchorArea = anchor->vftable->getArea(anchor);
    const auto* current = text->vftable->getArea(text);
    if (!anchorArea || !current)
        return false;

    const int dx = anchorArea->left - anchorA[0];
    const int dy = anchorArea->top - anchorA[1];
    const CMqRect target{counter[0] + dx, counter[1] + dy, counter[2] + dx, counter[3] + dy};
    if (current->left == target.left && current->top == target.top
        && current->right == target.right && current->bottom == target.bottom)
        return false;

    text->vftable->setArea(text, &target);
    return true;
}

bool roundImageDetached(CTextBoxInterf* text)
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

CTextBoxInterf* refreshRoundText(CDialogInterf* dialog, int round)
{
    const auto& api = CDialogInterfApi::get();
    if (api.showControl && dialog->data)
        api.showControl(dialog, dialog->data->dialogName, roundControl);

    auto* control = api.findControl(dialog, roundControl);
    if (!control)
        return nullptr;

    auto* text = static_cast<CTextBoxInterf*>(control);
    if (!text->data)
        return nullptr;

    const auto value = std::to_string(round);
    const auto* current = text->data->text.string;
    const bool imageDetached = roundImageDetached(text);
    const bool moved = placeRoundControl(dialog, text);

    if (moved || !current || std::strcmp(current, value.c_str()) != 0 || imageDetached) {
        if (!moved && !imageDetached && text->data->image2Text) {
            CImage2TextApi::get().setText(text->data->image2Text, value.c_str());
            StringApi::get().free(&text->data->text);
            StringApi::get().initFromString(&text->data->text, value.c_str());
        } else {
            CTextBoxInterfApi::get().setString(text, value.c_str());
        }
    }
    return text;
}

void refreshRoundTextSafely(CDialogInterf* dialog, int round, CTextBoxInterf** result)
{
    *result = nullptr;
    __try {
        *result = refreshRoundText(dialog, round);
    } __except (1) {
    }
}

void restoreRoundVisibility(CTextBoxInterf* text)
{
    if (!text || !text->vftable || !text->vftable->onVisibilityChanged)
        return;
    __try {
        text->vftable->onVisibilityChanged(text, 1, 1);
    } __except (1) {
    }
}

void drawRoundWidget(CTextBoxInterf* text, IMqRenderer2* renderer)
{
    if (!text || !text->data || !text->interfaceData || !text->vftable)
        return;
    __try {
        auto* getChild = text->vftable->getChild;
        auto* child = getChild ? getChild(text, &text->data->widgetChildIndex) : nullptr;
        if (!child || !child->vftable)
            return;
        if (child->vftable->onVisibilityChanged)
            child->vftable->onVisibilityChanged(child, 1, 1);
        if (child->vftable->draw)
            child->vftable->draw(child, renderer);
    } __except (1) {
    }
}

void __stdcall battleDialogDraw(CInterface* base, IMqRenderer2* renderer)
{
    auto* dialog = static_cast<CDialogInterf*>(base);
    const auto found = roundDialogs.find(dialog);
    if (found == roundDialogs.end())
        return;

    const auto originalDraw = found->second.original->draw;
    CTextBoxInterf* text = nullptr;
    refreshRoundTextSafely(dialog, found->second.round, &text);
    restoreRoundVisibility(text);

    originalDraw(base, renderer);

    __try {
        if (roundDialogs.find(dialog) == roundDialogs.end())
            return;
        auto* control = CDialogInterfApi::get().findControl(dialog, roundControl);
        drawRoundWidget(static_cast<CTextBoxInterf*>(control), renderer);
    } __except (1) {
    }
}

void __fastcall battleDialogDtor(CInterface* base, int, char flags)
{
    const auto found = roundDialogs.find(static_cast<CDialogInterf*>(base));
    if (found == roundDialogs.end())
        return;
    auto* original = found->second.original;
    base->vftable = original;
    roundDialogs.erase(found);
    original->destructor(base, flags);
}

} // namespace

void setBattleRoundLayout(const BattleRoundLayout* layout)
{
    roundLayoutValid = layout != nullptr;
    roundLayout = layout ? *layout : BattleRoundLayout{};
}

void initializeBattleRoundDialog(game::CDialogInterf* dialog)
{
    if (!gameSettings().showBattleRound)
        return;
    __try {
        if (!dialog || !dialog->data || !dialog->vftable)
            return;
        const auto* name = dialog->data->dialogName;
        bool battleDialog = std::strcmp(name, "DLG_BATTLE_A") == 0
                            || std::strcmp(name, "DLG_BATTLE_B") == 0;
        if (!battleDialog && std::strstr(name, "BATTLE") != nullptr
            && CDialogInterfApi::get().findControl) {
            __try {
                battleDialog = CDialogInterfApi::get().findControl(dialog, roundControl) != nullptr;
            } __except (1) {
                battleDialog = false;
            }
        }
        if (!battleDialog)
            return;

        auto result = roundDialogs.try_emplace(dialog);
        if (!result.second)
            return;
        auto& state = result.first->second;
        state.original = dialog->vftable;
        state.patched.locator =
            reinterpret_cast<const CompleteObjectLocator* const*>(state.original)[-1];
        state.patched.vftable = *state.original;
        state.patched.vftable.draw = battleDialogDraw;
        state.patched.vftable.destructor =
            reinterpret_cast<CInterfaceVftable::Destructor>(battleDialogDtor);
        dialog->vftable = &state.patched.vftable;

        CTextBoxInterf* text = nullptr;
        refreshRoundTextSafely(dialog, 1, &text);
    } __except (1) {
    }
}

void observeBattleRound(game::CBattleViewerInterf* viewer,
                        const game::BattleMsgData* message)
{
    if (!gameSettings().showBattleRound)
        return;
    __try {
        if (!viewer || !message || !viewer->dragAndDropInterfData)
            return;
        auto* dialog = viewer->dragAndDropInterfData->dialogInterf;
        initializeBattleRoundDialog(dialog);
        const auto found = roundDialogs.find(dialog);
        if (found == roundDialogs.end())
            return;
        const int round = std::max(1, static_cast<int>(message->currentRound));
        if (round > found->second.round)
            found->second.round = round;
    } __except (1) {
    }
}

game::CDragAndDropInterf* __fastcall battleRoundDragAndDropCtorHooked(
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
        initializeBattleRoundDialog(result->dragAndDropInterfData->dialogInterf);
    }
    return result;
}

void** battleRoundDragAndDropOriginalSlot()
{
    return reinterpret_cast<void**>(&g_originalDragAndDropCtor);
}

} // namespace hooks
