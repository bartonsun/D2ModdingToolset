/*
 * This file is part of the modding toolset for Disciples 2.
 * (https://github.com/VladimirMakeev/D2ModdingToolset)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#ifndef RESOURCEPANELHOOKS_H
#define RESOURCEPANELHOOKS_H

namespace game {
struct CDragAndDropInterf;
struct CMainView2;
struct CDialogInterf;
struct CPhaseGame;
struct IMqRenderer2;
} // namespace game

namespace hooks {

game::CDragAndDropInterf* __fastcall dragAndDropInterfCtorHooked(
    game::CDragAndDropInterf* thisptr,
    int /*%edx*/,
    const char* dialogName,
    void* task,
    bool a8);

void** resourcePanelDragAndDropOriginalSlot();

void __fastcall mainView2ShowDialogResourceHooked(
    game::CMainView2* thisptr,
    int /*%edx*/,
    const char* dialogName);

void** resourcePanelMainViewShowDialogOriginalSlot();

void rememberResourcePanelPhase(game::CPhaseGame* phaseGame);
void attachResourcePanelToDialog(game::CDialogInterf* dialog);
void drawResourcePanelOverlay(game::CDialogInterf* dialog, game::IMqRenderer2* renderer);

} // namespace hooks

#endif // RESOURCEPANELHOOKS_H
