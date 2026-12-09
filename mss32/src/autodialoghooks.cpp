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

bool makeSpellGoldScript(const char* filePath, std::filesystem::path& temporaryPath)
{
    if (!hooks::gameSettings().showAdditionalResourcePrices || !isInterfScript(filePath))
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

    struct GoldIcon
    {
        const char* dialog;
        const char* firstImage;
        const char* secondImage;
        const char* firstText;
        const char* image;
    };

    std::size_t inserted = 0;
    for (const auto& icon : {GoldIcon{"DLG_R_C_SPELL", "IMG_ORANGE", "IMG_BLANC", "TXT_ORANGE",
                                      "DLG_R_C_SPELL_GOLD"},
                             GoldIcon{"DLG_CAST_SPELL", "IMG_MANA_ORANGE", "IMG_MANA_BLANC",
                                      "TXT_ORANGE", "DLG_CAST_SPELL_GOLD"}}) {
        std::size_t begin{}, end{};
        if (!findBlock(icon.dialog, begin, end))
            continue;
        const auto gold = patched.find("\tTXT_GOLD,", begin);
        if (gold != std::string::npos && gold < end)
            continue;
        int first[4]{}, second[4]{}, text[4]{};
        std::string textStyle;
        if (!controlArea(begin, end, icon.firstImage, first)
            || !controlArea(begin, end, icon.secondImage, second)
            || !controlArea(begin, end, icon.firstText, text, &textStyle))
            continue;
        const int step = second[0] - first[0];
        if (step <= 0)
            continue;
        const int left = first[0] - step + (first[2] - first[0] - 36) / 2;
        const int top = first[1] + (first[3] - first[1] - 29) / 2;
        std::string controls = "\tIMAGE\tIMG_GOLD," + std::to_string(left) + ","
                               + std::to_string(top) + "," + std::to_string(left + 36) + ","
                               + std::to_string(top + 29) + "," + icon.image
                               + ",\"X100TA0082\"\r\n";
        controls += "\tTEXT\tTXT_GOLD," + std::to_string(text[0] - step) + ","
                    + std::to_string(text[1]) + "," + std::to_string(text[2] - step) + ","
                    + std::to_string(text[3]) + "," + textStyle + "\r\n";
        patched.insert(end + 1, controls);
        ++inserted;
    }

    if (inserted == 0)
        return false;

    temporaryPath = std::filesystem::path(filePath);
    temporaryPath.replace_filename("Interf.spellgold."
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
    const bool useTemporaryScript = makeSpellGoldScript(filePath, temporaryPath);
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
