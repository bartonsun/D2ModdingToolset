/*
 * This file is part of the modding toolset for Disciples 2.
 * (https://github.com/VladimirMakeev/D2ModdingToolset)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#ifndef LEADERSKILLIMMEDIATEHOOKS_H
#define LEADERSKILLIMMEDIATEHOOKS_H

namespace game {
struct CMainView2;
struct CMidgardID;
} // namespace game

namespace hooks {

void triggerImmediateLeaderUpgrade(game::CMainView2* mainView,
                                   const game::CMidgardID* battleGroupIds = nullptr,
                                   int battleGroupCount = 0);

void requestImmediateLeaderUpgrade(const game::CMidgardID& battleGroupId);
void processPendingImmediateLeaderUpgrade(game::CMainView2* mainView);

} // namespace hooks

#endif // LEADERSKILLIMMEDIATEHOOKS_H
