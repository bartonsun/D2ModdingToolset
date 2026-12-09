/*
 * This file is part of the modding toolset for Disciples 2.
 * (https://github.com/VladimirMakeev/D2ModdingToolset)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#ifndef PRICEDISPLAYHOOKS_H
#define PRICEDISPLAYHOOKS_H

#include <initializer_list>
#include <string>

namespace game {
struct Bank;
struct CDialogInterf;
struct CTextBoxInterf;
struct CDragAndDropInterf;
struct CMainView2;
struct CMidgardMsgBox;
struct CPhaseGame;
} // namespace game

namespace hooks {

std::string formatBankPrice(const game::Bank& bank);
std::string formatBankPriceCompact(const game::Bank& bank);
std::string formatBankPriceWithoutGold(const game::Bank& bank);

void setFullBankPrice(game::CTextBoxInterf* text, const game::Bank& bank);
void setFullBankPrice(game::CDialogInterf* dialog,
                      const char* controlName,
                      const game::Bank& bank);
void setFullBankPrice(game::CDialogInterf* dialog,
                      const game::Bank& bank,
                      std::initializer_list<const char*> controlNames);

void rememberPricePhase(game::CPhaseGame* phaseGame);
int currentPlayerGold();

game::CDragAndDropInterf* __fastcall priceDragAndDropCtorHooked(
    game::CDragAndDropInterf* thisptr,
    int /*%edx*/,
    const char* dialogName,
    void* task,
    bool a8);
void** priceDragAndDropOriginalSlot();

void __fastcall mainView2ShowDialogPriceHooked(
    game::CMainView2* thisptr,
    int /*%edx*/,
    const char* dialogName);
void** priceMainViewShowDialogOriginalSlot();

game::CMidgardMsgBox* __fastcall midgardMsgBoxCtorPriceHooked(
    game::CMidgardMsgBox* thisptr,
    int /*%edx*/,
    const char* message,
    int showYesNoButtons,
    void* buttonHandler,
    void* updateHandler,
    const char* dialogName);
void** priceMidgardMsgBoxOriginalSlot();

} // namespace hooks

#endif // PRICEDISPLAYHOOKS_H
