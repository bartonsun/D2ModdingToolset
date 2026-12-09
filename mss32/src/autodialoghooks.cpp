/*
 * This file is part of the modding toolset for Disciples 2.
 * (https://github.com/VladimirMakeev/D2ModdingToolset)
 * Copyright (C) 2024 Stanislav Egorov.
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

#include "autodialoghooks.h"
#include "..\resource.h"
#include "autodialog.h"
#include "autodialogfile.h"
#include "battleroundhooks.h"
#include "dialogdescriptor.h"
#include "mempool.h"
#include "originalfunctions.h"
#include "settings.h"
#include "utils.h"
#include <Windows.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace {

bool isInterfScript(const char* filePath)
{
    if (!filePath)
        return false;

    auto name = std::filesystem::path(filePath).filename().string();
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char value) {
        return static_cast<char>(std::tolower(value));
    });
    return name == "interf.dlg";
}

bool makeRoundCounterScript(const char* filePath, std::filesystem::path& temporaryPath)
{
    if (!hooks::gameSettings().showBattleRound || !isInterfScript(filePath))
        return false;

    std::ifstream input(filePath, std::ios::binary);
    if (!input)
        return false;
    const std::string contents{std::istreambuf_iterator<char>{input},
                               std::istreambuf_iterator<char>{}};
    if (contents.empty())
        return false;

    std::string patched = contents;

    const auto findBlock = [&patched](const char* dialogName, std::size_t& begin,
                                      std::size_t& end) {
        const std::string header = std::string("DIALOG\t") + dialogName + ",";
        const auto dialogStart = patched.find(header);
        if (dialogStart == std::string::npos)
            return false;
        begin = patched.find("\nBEGIN", dialogStart);
        if (begin == std::string::npos)
            return false;
        const auto nextDialog = patched.find("\nDIALOG", begin + 6);
        end = patched.find("\nEND", begin);
        return end != std::string::npos && (nextDialog == std::string::npos || end < nextDialog);
    };

    const auto controlArea = [&patched](std::size_t begin, std::size_t end, const char* control,
                                        int (&area)[4]) {
        const std::string key = std::string{"\t"} + control + ",";
        const auto at = patched.find(key, begin);
        if (at == std::string::npos || at >= end)
            return false;
        const char* p = patched.c_str() + at + key.size();
        for (int i = 0; i < 4; ++i) {
            char* next{};
            area[i] = static_cast<int>(std::strtol(p, &next, 10));
            if (next == p || *next != ',')
                return false;
            p = next + 1;
        }
        return true;
    };

    constexpr char roundControl[] = "TXT_BATTLE_ROUND,";
    std::string counterLine =
        "\tTEXT\tTXT_BATTLE_ROUND,374,4,426,30,\\hC;\\vC;\\fMedium;,\"\",\"\"\r\n";
    bool counterInBattleA = false;
    bool battleBInFile = false;
    {
        std::size_t begin{}, end{};
        battleBInFile = findBlock("DLG_BATTLE_B", begin, end);
    }
    for (const char* dialogName : {"DLG_BATTLE_A", "DLG_BATTLE_B"}) {
        std::size_t begin{}, end{};
        if (!findBlock(dialogName, begin, end))
            continue;
        const auto control = patched.find(roundControl, begin);
        if (control != std::string::npos && control < end) {
            const auto lineStart = patched.rfind('\n', control) + 1;
            const auto lineEnd = patched.find('\n', control);
            counterLine = patched.substr(lineStart, lineEnd - lineStart);
            if (counterLine.empty() || counterLine.back() != '\r')
                counterLine += '\r';
            counterLine += '\n';
            counterInBattleA = std::strcmp(dialogName, "DLG_BATTLE_A") == 0;
            break;
        }
    }

    std::size_t inserted = 0;
    for (const char* dialogName : {"DLG_BATTLE_A", "DLG_BATTLE_B"}) {
        std::size_t begin{}, end{};
        if (!findBlock(dialogName, begin, end))
            continue;
        const auto control = patched.find(roundControl, begin);
        if (control != std::string::npos && control < end)
            continue;
        patched.insert(end + 1, counterLine);
        ++inserted;
    }

    {
        hooks::BattleRoundLayout layout{};
        std::size_t begin{}, end{};
        const bool found = counterInBattleA && !battleBInFile
                           && findBlock("DLG_BATTLE_A", begin, end)
                           && controlArea(begin, end, "TXT_BATTLE_ROUND", layout.counter)
                           && controlArea(begin, end, "IMG_LUNITGROUPBG", layout.leftGroup)
                           && controlArea(begin, end, "IMG_RUNITGROUPBG", layout.rightGroup)
                           && controlArea(begin, end, "TOG_AUTOBATTLE", layout.autoBattle);
        hooks::setBattleRoundLayout(found ? &layout : nullptr);
    }

    if (inserted == 0)
        return false;

    temporaryPath = std::filesystem::path(filePath);
    temporaryPath.replace_filename("Interf.roundcounter."
                                   + std::to_string(GetCurrentProcessId()) + ".dlg");

    std::ofstream output(temporaryPath, std::ios::binary | std::ios::trunc);
    if (!output)
        return false;
    output << patched;
    output.close();
    return static_cast<bool>(output);
}

} // namespace

namespace hooks {

bool __fastcall autoDialogLoadAndParseScriptFileHooked(game::CAutoDialog* thisptr,
                                                       int /*%edx*/,
                                                       const char* filePath)
{
    using namespace game;

    const auto& autoDialogApi = AutoDialogApi::get();
    const auto& autoDialogFileApi = AutoDialogFileApi::get();
    const auto& dialogDescriptorApi = DialogDescriptorApi::get();

    std::filesystem::path temporaryPath;
    const bool useTemporaryScript = makeRoundCounterScript(filePath, temporaryPath);
    const auto temporaryPathString = useTemporaryScript ? temporaryPath.string() : std::string{};
    const auto* scriptPath = useTemporaryScript ? temporaryPathString.c_str() : filePath;

    bool result = getOriginalFunctions().autoDialogLoadAndParseScriptFile(thisptr, scriptPath);
    if (useTemporaryScript) {
        std::error_code error;
        std::filesystem::remove(temporaryPath, error);
    }
    if (!result) {
        return false;
    }

    const auto path{interfFolder() / "CustomLobby.dlg"};
    if (!writeResourceToFile(path, DLG_CUSTOM_LOBBY, false)) {
        return true;
    }

    CAutoDialogFile file{};
    autoDialogFileApi.constructor(&file, path.string().c_str(), 0);
    while (file.currentLineIdx < (int)file.lines.size()) {
        DialogDescriptor* descriptor = nullptr;
        if (!autoDialogApi.parseDialogFromScriptFile(&descriptor, thisptr, &file)) {
            break;
        }

        Pair<DialogMapIterator, bool> result{};
        DialogMapValue entry = {};
        strncpy(entry.first, descriptor->name, sizeof(entry.first));
        entry.second = descriptor;
        if (!autoDialogApi.dialogMapInsert(&thisptr->data->dialogs, &result, &entry)->second) {
            dialogDescriptorApi.destructor(descriptor);
            Memory::get().freeNonZero(descriptor);
        }
    }

    autoDialogFileApi.destructor(&file);
    return true;
}

} // namespace hooks
