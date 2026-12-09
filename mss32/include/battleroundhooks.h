/*
 * This file is part of the modding toolset for Disciples 2.
 * (https://github.com/VladimirMakeev/D2ModdingToolset)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#ifndef BATTLEROUNDHOOKS_H
#define BATTLEROUNDHOOKS_H

namespace game {
struct CDialogInterf;
struct CBattleViewerInterf;
struct BattleMsgData;
struct CDragAndDropInterf;
} // namespace game

namespace hooks {

struct BattleRoundLayout
{
    int counter[4];
    int leftGroup[4];
    int rightGroup[4];
    int autoBattle[4];
};

void setBattleRoundLayout(const BattleRoundLayout* layout);
void initializeBattleRoundDialog(game::CDialogInterf* dialog);
void observeBattleRound(game::CBattleViewerInterf* viewer,
                        const game::BattleMsgData* message);

game::CDragAndDropInterf* __fastcall battleRoundDragAndDropCtorHooked(
    game::CDragAndDropInterf* thisptr,
    int /*%edx*/,
    const char* dialogName,
    void* task,
    bool a8);

void** battleRoundDragAndDropOriginalSlot();

} // namespace hooks

#endif // BATTLEROUNDHOOKS_H
