/*
 * This file is part of the modding toolset for Disciples 2.
 * (https://github.com/VladimirMakeev/D2ModdingToolset)
 * Copyright (C) 2024 Stanislav Egorov.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "autodialoghooks.h"
#include "..\resource.h"
#include "autodialog.h"
#include "autodialogfile.h"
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

bool makeResourcePanelScript(const char* filePath, std::filesystem::path& temporaryPath)
{
    if (!hooks::gameSettings().showResourcePanel || !isInterfScript(filePath))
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
                                        int (&area)[4], std::string* rest = nullptr) {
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
        if (rest) {
            const auto lineEnd = patched.find('\n', at);
            const auto restBegin = static_cast<std::size_t>(p - patched.c_str());
            *rest = patched.substr(restBegin, lineEnd == std::string::npos
                                                  ? std::string::npos
                                                  : lineEnd - restBegin);
            if (!rest->empty() && rest->back() == '\r')
                rest->pop_back();
        }
        return true;
    };

    const char* const resourceNames[] = {
        "DEATH", "RUNIC", "LIFE", "INFERNAL", "GROVE", "GOLD",
    };
    const char* const resourceImages[] = {
        "_RESOURCES_BLACKM_B", "_RESOURCES_WHITEM_B", "_RESOURCES_BLUEM_B",
        "_RESOURCES_REDM_B", "_RESOURCES_GREENM_B", "_RESOURCES_GOLD",
    };

    auto makeResourceControls = [&](int originX, int originY) {
        std::string result;
        for (int i = 0; i < 6; ++i) {
            const int cellLeft = originX + i * 53;
            result += "\tIMAGE\tRESBAR_ICON_";
            result += resourceNames[i];
            result += "," + std::to_string(cellLeft + 8) + "," + std::to_string(originY + 4);
            result += "," + std::to_string(cellLeft + 43) + "," + std::to_string(originY + 39);
            result += ",";
            result += resourceImages[i];
            result += ",\"\"\r\n";

            result += "\tTEXT\tTXT_RESBAR_";
            result += resourceNames[i];
            result += "," + std::to_string(cellLeft) + "," + std::to_string(originY + 42);
            result += "," + std::to_string(cellLeft + 52) + "," + std::to_string(originY + 63);
            result += ",\\c000;000;000;\\hC;\\vC;\\fSmall;,\"\",\"\"\r\n";
        }
        return result;
    };

    auto makeCapitalResourceControls = [&]() {
        std::string result;
        for (int i = 0; i < 6; ++i) {
            const int column = i % 3;
            const int row = i / 3;
            const int left = column * 53;
            const int top = row * 24;
            result += "\tIMAGE\tRESBAR_ICON_";
            result += resourceNames[i];
            result += "," + std::to_string(left) + "," + std::to_string(top);
            result += "," + std::to_string(left + 19) + "," + std::to_string(top + 19);
            result += ",";
            result += resourceImages[i];
            result += ",\"\"\r\n";
            result += "\tTEXT\tTXT_RESBAR_";
            result += resourceNames[i];
            result += "," + std::to_string(left + 20) + "," + std::to_string(top + 1);
            result += "," + std::to_string(left + 52) + "," + std::to_string(top + 19);
            result += ",\\c000;000;000;\\hR;\\vC;\\fSmall;,\"\",\"\"\r\n";
        }
        return result;
    };

    auto injectResourceControls = [&](const char* dialogName, const std::string& controls) {
        std::size_t begin{}, end{};
        if (!findBlock(dialogName, begin, end))
            return false;
        const auto gold = patched.find("TXT_RESBAR_GOLD", begin);
        if (gold != std::string::npos && gold < end)
            return false;
        patched.insert(end + 1, controls);
        return true;
    };

    std::size_t inserted = 0;
    if (injectResourceControls("DLG_CAPITAL", makeCapitalResourceControls()))
        ++inserted;

    const auto resourceStrip = makeResourceControls(130, 42);
    for (const char* dialogName : {"DLG_CITY_STACK", "DLG_MERCHANT", "DLG_MERCENARIES",
                                   "DLG_MAGE", "DLG_RESOURCE_MARKET",
                                   "DLG_SITE_RESOURCE_MARKET", "DLG_BUILD_STRUCTURE"}) {
        if (injectResourceControls(dialogName, resourceStrip))
            ++inserted;
    }

    {
        std::size_t begin{}, end{};
        int stackInfo[4]{}, gold[4]{};
        std::string goldStyle;
        if (findBlock("DLG_TRAINING_CAMP", begin, end)
            && patched.find("TXT_RESBAR_GOLD", begin) >= end
            && controlArea(begin, end, "TXT_STACK_INFO", stackInfo)
            && controlArea(begin, end, "TXT_GOLD", gold, &goldStyle)) {
            constexpr int cell = 42;
            constexpr int rowStep = 50;
            const int center = (stackInfo[0] + stackInfo[2]) / 2;
            const int firstTop = gold[1] - 2 * rowStep - 12;
            std::string controls;
            for (int i = 0; i < 5; ++i) {
                const int row = i / 3;
                const int inRow = row == 0 ? 3 : 2;
                const int left = center - inRow * cell / 2 + (i % 3) * cell;
                const int top = firstTop + row * rowStep;
                controls += "\tIMAGE\tRESBAR_ICON_" + std::string{resourceNames[i]} + ","
                            + std::to_string(left + 1) + "," + std::to_string(top) + ","
                            + std::to_string(left + 41) + "," + std::to_string(top + 34) + ","
                            + resourceImages[i] + ",\"\"\r\n";
                controls += "\tTEXT\tTXT_RESBAR_" + std::string{resourceNames[i]} + ","
                            + std::to_string(left) + "," + std::to_string(top + 35) + ","
                            + std::to_string(left + cell) + "," + std::to_string(top + 50)
                            + ",\\c000;000;000;\\hC;\\vC;\\fSmall;,\"\",\"\"\r\n";
            }
            controls += "\tTEXT\tTXT_RESBAR_GOLD," + std::to_string(gold[0]) + ","
                        + std::to_string(gold[1]) + "," + std::to_string(gold[2]) + ","
                        + std::to_string(gold[3]) + "," + goldStyle + "\r\n";
            patched.insert(end + 1, controls);
            ++inserted;
        }
    }

    if (inserted == 0)
        return false;

    temporaryPath = std::filesystem::path(filePath);
    temporaryPath.replace_filename("Interf.respanel."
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
    const bool useTemporaryScript = makeResourcePanelScript(filePath, temporaryPath);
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
