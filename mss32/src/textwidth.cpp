/*
 * This file is part of the modding toolset for Disciples 2.
 */

#include "textwidth.h"
#include "utils.h"

#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <spdlog/spdlog.h>
#include <string>

namespace hooks {

const text_width::Font* interfaceFont(const char* name)
{
    static std::map<std::string, std::optional<text_width::Font>> fonts;

    auto [font, added] = fonts.try_emplace(name);
    if (added) {
        std::ifstream file{interfFolder() / (std::string{name} + ".mft"), std::ios::binary};
        const std::string data{std::istreambuf_iterator<char>{file}, {}};
        text_width::Font glyphs{};
        if (text_width::parseFont(data, glyphs))
            font->second = glyphs;
        else
            spdlog::warn("Font {} is not readable, texts are not fitted to it", name);
    }
    return font->second ? &*font->second : nullptr;
}

} // namespace hooks
