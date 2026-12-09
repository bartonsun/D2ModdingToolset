/*
 * This file is part of the modding toolset for Disciples 2.
 * (https://github.com/VladimirMakeev/D2ModdingToolset)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "leaderskillimmediatehooks.h"
#include "commandmsg.h"
#include "game.h"
#include "gameutils.h"
#include "idlist.h"
#include "mainview2.h"
#include "mempool.h"
#include "midcommandqueue2.h"
#include "midgardid.h"
#include "midgardobjectmap.h"
#include "midstack.h"
#include "phasegame.h"
#include "settings.h"

#include <mutex>
#include <optional>
#include <vector>

namespace hooks {

namespace {

std::vector<game::CMidgardID> pendingUpgradeGroups;
std::mutex pendingUpgradeGroupsMutex;

bool isUsableLeaderId(const game::IMidgardObjectMap* objectMap,
                      const game::CMidgardID& leaderId)
{
    using namespace game;

    if (!objectMap || leaderId == emptyId || leaderId == invalidId)
        return false;

    const auto& idApi = CMidgardIDApi::get();
    if (!idApi.getType || idApi.getType(&leaderId) != IdType::Unit)
        return false;

    const auto& fn = gameFunctions();
    return fn.findUnitById && fn.findUnitById(objectMap, &leaderId) != nullptr;
}

bool addLeaderForGroup(game::IdList* ids,
                       const game::IMidgardObjectMap* objectMap,
                       const game::CMidgardID& groupId,
                       const game::CMidgardID& playerId)
{
    using namespace game;

    if (!ids || !objectMap || groupId == emptyId || groupId == invalidId)
        return false;

    const auto* stack = hooks::getStack(objectMap, &groupId);
    if (!stack || stack->ownerId != playerId || !stack->leaderAlive
        || !isUsableLeaderId(objectMap, stack->leaderId))
        return false;

    IdListApi::get().pushBack(ids, &stack->leaderId);
    return true;
}

} // namespace

void requestImmediateLeaderUpgrade(const game::CMidgardID& battleGroupId)
{
    using namespace game;

    if (!gameSettings().immediateLeaderUpgrade
        || battleGroupId == emptyId || battleGroupId == invalidId)
        return;

    std::lock_guard<std::mutex> lock(pendingUpgradeGroupsMutex);
    for (const auto& queuedGroupId : pendingUpgradeGroups) {
        if (queuedGroupId == battleGroupId)
            return;
    }
    pendingUpgradeGroups.push_back(battleGroupId);
}

void processPendingImmediateLeaderUpgrade(game::CMainView2* mainView)
{
    using namespace game;

    if (!gameSettings().immediateLeaderUpgrade
        || !mainView || !mainView->phaseGame || !mainView->phaseGame->data)
        return;

    {
        std::lock_guard<std::mutex> lock(pendingUpgradeGroupsMutex);
        if (pendingUpgradeGroups.empty())
            return;
    }

    const auto& phaseApi = CPhaseApi::get();
    const auto* objectMap = phaseApi.getDataCache(&mainView->phaseGame->phase);
    if (!objectMap)
        return;

    const auto currentPlayerId = mainView->phaseGame->data->currentPlayerId;
    if (currentPlayerId == emptyId || currentPlayerId == invalidId)
        return;

    std::optional<CMidgardID> groupToOpen;
    {
        std::lock_guard<std::mutex> lock(pendingUpgradeGroupsMutex);
        for (auto it = pendingUpgradeGroups.begin(); it != pendingUpgradeGroups.end();) {
            const auto groupId = *it;
            const auto* stack = hooks::getStack(objectMap, &groupId);
            if (!stack) {
                ++it;
                continue;
            }
            if (stack->ownerId != currentPlayerId) {
                it = pendingUpgradeGroups.erase(it);
                continue;
            }
            pendingUpgradeGroups.erase(it);
            groupToOpen = groupId;
            break;
        }
    }

    if (groupToOpen) {
        triggerImmediateLeaderUpgrade(mainView, &*groupToOpen, 1);
    }
}

void triggerImmediateLeaderUpgrade(game::CMainView2* mainView,
                                   const game::CMidgardID* battleGroupIds,
                                   int battleGroupCount)
{
    using namespace game;

    if (!mainView || !mainView->phaseGame || !mainView->phaseGame->data)
        return;

    static bool dispatching{false};
    if (dispatching)
        return;

    const auto& commandApi = CCommandMsgApi::get();
    if (!commandApi.create)
        return;

    auto* message = commandApi.create(CommandMsgId::UpgradeLeader);
    if (!message)
        return;

    message->playerId = mainView->phaseGame->data->currentPlayerId;

    const auto& memory = Memory::get();
    const auto& idListApi = IdListApi::get();
    const auto& phaseApi = CPhaseApi::get();
    auto* objectMap = phaseApi.getDataCache(&mainView->phaseGame->phase);
    auto* ids = static_cast<IdList*>(memory.allocate(sizeof(IdList)));
    if (!ids || !idListApi.constructor(ids)) {
        if (ids && memory.freeNonZero)
            memory.freeNonZero(ids);
        message->vftable->destructor(reinterpret_cast<CNetMsg*>(message), 1);
        return;
    }

    message->ids = ids;
    for (int i = 0; i < battleGroupCount; ++i) {
        addLeaderForGroup(ids, objectMap, battleGroupIds[i], message->playerId);
    }

    if (!ids->length) {
        message->vftable->destructor(reinterpret_cast<CNetMsg*>(message), 1);
        return;
    }

    const auto& queueApi = CMidCommandQueue2Api::get();
    auto* queue = phaseApi.getCommandQueue(&mainView->phaseGame->phase);
    if (!queue || !queueApi.push) {
        message->vftable->destructor(reinterpret_cast<CNetMsg*>(message), 1);
        return;
    }

    dispatching = true;
    queueApi.push(queue, message);
    dispatching = false;

    message->vftable->destructor(reinterpret_cast<CNetMsg*>(message), 1);
}

} // namespace hooks
