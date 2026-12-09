/*
 * This file is part of the Disciples 2 modding toolset.
 *
 * The regular in-game encyclopedia creates a CEncLayoutSpell through the
 * generic CEncyclopediaPopup constructor.  CEncLayoutSpell has no exported
 * constructor entry point in the retail game builds, so the popup is the
 * stable place to update the two already-present price controls.
 */

#include "spellpricehooks.h"

#include "hooks.h"
#include "image2text.h"
#include "merchantoffertext.h"
#include "version.h"
#include "encyclopediapopup.h"
#include "enclayout.h"
#include "enclayoutspell.h"
#include "encparambase.h"
#include "encparamidplayer.h"
#include "defaultresourcecosts.h"
#include "dialoginterf.h"
#include "gameutils.h"
#include "midgardid.h"
#include "midobject.h"
#include "midplayer.h"
#include "originalfunctions.h"
#include "phase.h"
#include "pricedisplayhooks.h"
#include "pricedisplayhooks.h"
#include "spellpricetext.h"
#include "spellutils.h"
#include "strategicspell.h"
#include "textboxinterf.h"
#include "itemtransferhooks.h"
#include "utils.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstring>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <windows.h>

namespace hooks {

namespace {

struct SpellPriceState
{
    std::string spellKey;
    game::Bank research{};
    game::Bank purchase{};
    game::Bank casting{};
    std::string lordId; // last lord seen with a research lookup, "" if unknown
    std::string boundTitle;
    bool fromHook{}; // set by a render/popup hook rather than from a title
    bool researchKnown{true}; // false: no GspellR row, leave research as native
    bool valid{};
};

SpellPriceState g_lastSpellPrice;

bool hasBankValue(const game::Bank& bank)
{
    return bank.gold != 0 || bank.infernalMana != 0 || bank.lifeMana != 0
        || bank.deathMana != 0 || bank.runicMana != 0 || bank.groveMana != 0;
}

bool readableMemory(const void* address, std::size_t size)
{
    if (!address || size == 0)
        return false;

    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(address, &info, sizeof(info)) || info.State != MEM_COMMIT)
        return false;
    if (info.Protect & (PAGE_NOACCESS | PAGE_GUARD))
        return false;

    const auto begin = reinterpret_cast<std::uintptr_t>(address);
    const auto end = begin + size;
    const auto regionEnd = reinterpret_cast<std::uintptr_t>(info.BaseAddress)
        + info.RegionSize;
    return end >= begin && end <= regionEnd;
}

game::TStrategicSpellData* safeSpellData(game::TStrategicSpell* spell)
{
    __try {
        if (!spell)
            return nullptr;
        auto* data = spell->data;
        if (!readableMemory(data, sizeof(game::TStrategicSpellData)))
            return nullptr;
        return data;
    } __except (1) {
        return nullptr;
    }
}

bool safeReadSpellBanks(game::TStrategicSpellData* data,
                        game::Bank& research,
                        game::Bank& casting)
{
    __try {
        if (!data)
            return false;
        research = data->buyCost;
        casting = data->castingCost;
        return true;
    } __except (1) {
        return false;
    }
}

void safeWriteSpellBanks(game::TStrategicSpellData* data,
                         const game::Bank& research,
                         bool writeResearch,
                         const game::Bank& casting)
{
    __try {
        if (!data)
            return;
        if (writeResearch)
            data->buyCost = research;
        data->castingCost = casting;
    } __except (1) {
    }
}

constexpr char kResearchLabelCp1251[] =
    "\xD1\xF2\xEE\xE8\xEC\xEE\xF1\xF2\xFC "
    "\xE8\xF1\xF1\xEB\xE5\xE4\xEE\xE2\xE0\xED\xE8\xFF:";

constexpr char kUseLabelCp1251[] =
    "\xD1\xF2\xEE\xE8\xEC\xEE\xF1\xF2\xFC "
    "\xE8\xF1\xEF\xEE\xEB\xFC\xE7\xEE\xE2\xE0\xED\xE8\xFF:";

constexpr char kResearchShortLabelCp1251[] =
    "\xC8\xE7\xF3\xF7\xE5\xED\xE8\xE5:";
constexpr char kUseShortLabelCp1251[] =
    "\xC8\xF1\xEF\xEE\xEB\xFC\xE7\xEE\xE2\xE0\xED\xE8\xE5:";

void trimTextEnd(std::string& text)
{
    while (!text.empty() && (text.back() == '\r' || text.back() == '\n'))
        text.pop_back();
}

bool containsGoldLabel(const std::string& text)
{
    if (text.find("\xE7\xEE\xEB\xEE\xF2") != std::string::npos
        || text.find("\xC7\xEE\xEB\xEE\xF2") != std::string::npos
        || text.find("Gold") != std::string::npos
        || text.find("gold") != std::string::npos)
        return true;

    const auto localized = getInterfaceText("X005TA0055");
    if (!localized.empty()) {
        auto label = localized;
        const auto marker = label.find("%QTY%");
        if (marker != std::string::npos)
            label.erase(marker);
        trimTextEnd(label);
        label = spell_price_text::trimmed(label);
        if (!label.empty()
            && (text.find(label) != std::string::npos
                || text.find(spell_price_text::capitalized(label)) != std::string::npos))
            return true;
    }
    return false;
}

bool containsManaMarker(const std::string& text)
{
    constexpr const char* markers[] = {
        "\xD0\xF3\xED",                         // Рун
        "\xD1\xEC\xE5\xF0",                   // Смер
        "\xC6\xE8\xE7\xED",                   // Жизн
        "\xCF\xF0\xE5\xE8\xF1\xEF\xEE\xE4", // Преиспод
        "\xCB\xE5\xF1\xED",                   // Лесн
        "Runic", "Death", "Life", "Infernal", "Grove",
        "mana", "Mana"};
    for (const auto* marker : markers) {
        if (text.find(marker) != std::string::npos)
            return true;
    }
    return false;
}

bool hasResearchCaption(const std::string& text)
{
    return text.find(kResearchLabelCp1251) != std::string::npos
        || text.find(kResearchShortLabelCp1251) != std::string::npos
        || text.find("Research cost:") != std::string::npos;
}

bool hasUsageCaption(const std::string& text)
{
    return text.find(kUseLabelCp1251) != std::string::npos
        || text.find(kUseShortLabelCp1251) != std::string::npos
        || text.find("Cost of use:") != std::string::npos
        || text.find("Usage cost:") != std::string::npos;
}

const char* effectivePriceLabel(const std::string& text,
                                const char* requestedLabel)
{
    if (!requestedLabel || !*requestedLabel)
        return requestedLabel;

    const bool research = std::strcmp(requestedLabel, kResearchLabelCp1251) == 0
        || std::strcmp(requestedLabel, kResearchShortLabelCp1251) == 0;
    const bool usage = std::strcmp(requestedLabel, kUseLabelCp1251) == 0
        || std::strcmp(requestedLabel, kUseShortLabelCp1251) == 0;
    if (research) {
        if (text.find(kResearchLabelCp1251) != std::string::npos)
            return kResearchLabelCp1251;
        if (text.find(kResearchShortLabelCp1251) != std::string::npos)
            return kResearchShortLabelCp1251;
    } else if (usage) {
        if (text.find(kUseLabelCp1251) != std::string::npos)
            return kUseLabelCp1251;
        if (text.find(kUseShortLabelCp1251) != std::string::npos)
            return kUseShortLabelCp1251;
    }
    return requestedLabel;
}

std::vector<std::string> researchCaptions()
{
    return {kResearchLabelCp1251, kResearchShortLabelCp1251, "Research cost:"};
}

std::vector<std::string> usageCaptions()
{
    return {kUseLabelCp1251, kUseShortLabelCp1251, "Cost of use:", "Usage cost:"};
}

bool isResearchLabel(const char* label)
{
    return label
        && (std::strcmp(label, kResearchLabelCp1251) == 0
            || std::strcmp(label, kResearchShortLabelCp1251) == 0
            || std::strcmp(label, "Research cost:") == 0);
}

std::string goldColumnLabel()
{
    auto text = getInterfaceText("X005TA0055");
    if (text.empty())
        text = "%QTY% \xE7\xEE\xEB\xEE\xF2\xE0";
    trimTextEnd(text);

    const auto marker = text.find("%QTY%");
    std::string label;
    if (marker == std::string::npos) {
        label = spell_price_text::trimmed(text);
    } else {
        label = spell_price_text::trimmed(text.substr(marker + 5));
        if (label.empty())
            label = spell_price_text::trimmed(text.substr(0, marker));
        while (!label.empty() && (label.back() == ':' || label.back() == ' '))
            label.pop_back();
    }
    return spell_price_text::capitalized(label.empty() ? std::string{"\xE7\xEE\xEB\xEE\xF2\xE0"}
                                                       : label);
}

/**
 * Adds the gold of the Bank to the native price block.  The game already lists
 * every mana component itself (the client: the goal is the research/usage
 * price in gold), so mana is never generated.  The gold line uses the native
 * "\s60;\t<amount> \s90;\t<name>" markup to land in the same two columns.
 */
std::string mergeMissingResources(std::string nativeText,
                                  const game::Bank& bank,
                                  const char* generatedLabel,
                                  bool authoritativeResearch)
{
    namespace price = spell_price_text;

    const bool research = isResearchLabel(generatedLabel);
    price::MergeOptions options;
    options.captions = research ? researchCaptions() : usageCaptions();
    options.otherCaptions = research ? usageCaptions() : researchCaptions();
    options.isGoldLine = [](const std::string& visible) { return containsGoldLabel(visible); };

    const bool writeGold = price::shouldListGold(bank.gold);
    options.dropGoldLines = writeGold || authoritativeResearch;

    std::vector<price::Component> components;
    if (writeGold) {
        components.push_back(
            price::Component{std::to_string(bank.gold), goldColumnLabel(), {}});
    }

    return price::mergeComponents(nativeText, components, options);
}

bool canSetNativeTextBoxString()
{
    return getOriginalFunctions().textBoxSetString != nullptr
        || game::CTextBoxInterfApi::get().setString != nullptr;
}

void setNativeTextBoxString(game::CTextBoxInterf* textBox, const char* value)
{
    if (!textBox || !value)
        return;
    if (const auto orig = getOriginalFunctions().textBoxSetString) {
        orig(textBox, value);
        return;
    }
    if (const auto direct = game::CTextBoxInterfApi::get().setString)
        direct(textBox, value);
}

bool isSpellCard(const game::CDialogInterf* dialog)
{
    return dialog && dialog->data && dialog->data->dialogName
        && std::strcmp(dialog->data->dialogName, "DLG_R_C_SPELL") == 0;
}

/**
 * The card's TXT_CASTING_COST is one line ("Стоимость использования:") with the
 * mana shown by crystals below it; its gold is written on that line.  The other
 * card texts (description, purchase price) stay as the game wrote them.
 */
void setSpellCardCastingGold(game::CTextBoxInterf* textBox, const game::Bank& casting)
{
    if (!textBox || !textBox->data || !textBox->data->text.string || casting.gold <= 0)
        return;

    const std::string native = textBox->data->text.string;
    if (!hasUsageCaption(native))
        return;
    const auto withGold = spell_price_text::appendInlineAmount(
        native, std::to_string(casting.gold), goldColumnLabel());
    if (withGold == native || !canSetNativeTextBoxString())
        return;
    setNativeTextBoxString(textBox, withGold.c_str());
}

/**
 * The client wants the card to show resources only below, as the usage
 * crystals: the purchase line "Стоимость: 550 золота, 50 маны Жизни"
 * (TXT_BUY_COST) is removed.
 */
void clearSpellCardPurchasePrice(game::CTextBoxInterf* textBox)
{
    if (!textBox || !textBox->data || !textBox->data->text.string
        || !*textBox->data->text.string || !canSetNativeTextBoxString())
        return;
    setNativeTextBoxString(textBox, "");
}

/**
 * TXT_GOLD of the spell windows is the number under the gold icon next to the
 * mana crystals (autodialoghooks.cpp adds both when Interf.dlg has none).
 */
bool setGoldIconText(game::CDialogInterf* dialog, int gold)
{
    const auto& api = game::CDialogInterfApi::get();
    auto* control = dialog ? api.findControl(dialog, "TXT_GOLD") : nullptr;
    auto* box = control ? static_cast<game::CTextBoxInterf*>(control) : nullptr;
    if (!box || !box->data || gold < 0 || !canSetNativeTextBoxString())
        return false;
    const auto text = std::to_string(gold);
    if (!box->data->text.string || text != box->data->text.string)
        setNativeTextBoxString(box, text.c_str());
    return true;
}

bool hasGoldIcon(game::CDialogInterf* dialog)
{
    return dialog && game::CDialogInterfApi::get().findControl(dialog, "TXT_GOLD");
}

/** The card's usage gold: under the gold icon, or on the caption line without one. */
void setSpellCardUsageGold(game::CDialogInterf* dialog,
                           game::CTextBoxInterf* castingCost,
                           const game::Bank& casting)
{
    if (setGoldIconText(dialog, std::max<int>(casting.gold, 0)))
        return;
    setSpellCardCastingGold(castingCost, casting);
}

void setSpellCardPrices(game::CDialogInterf* dialog, const game::Bank& casting)
{
    const auto& api = game::CDialogInterfApi::get();
    if (!isSpellCard(dialog))
        return;
    if (api.findControl(dialog, "TXT_BUY_COST"))
        clearSpellCardPurchasePrice(api.findTextBox(dialog, "TXT_BUY_COST"));
    auto* castingCost = api.findControl(dialog, "TXT_CASTING_COST")
                            ? api.findTextBox(dialog, "TXT_CASTING_COST")
                            : nullptr;
    setSpellCardUsageGold(dialog, castingCost, casting);
}

game::CDialogInterf* findSpellPriceDialog(game::CTextBoxInterf* textBox)
{
    game::CDialogInterf* dialog{};
    __try {
        if (!textBox || !textBox->interfaceData)
            return nullptr;
        game::CInterface* current = textBox;
        for (int depth = 0; current && depth < 10; ++depth) {
            if (!current->interfaceData || !current->interfaceData->parent)
                break;
            current = current->interfaceData->parent;
            auto* candidate = reinterpret_cast<game::CDialogInterf*>(current);
            if (!candidate->data)
                continue;
            const auto* name = candidate->data->dialogName;
            if (std::strcmp(name, "DLG_R_C_SPELL") == 0
                || std::strcmp(name, "DLG_RESEARCH_SPELL") == 0
                || std::strcmp(name, "DLG_SPELL") == 0
                || std::strcmp(name, "DLG_SPELL_INFO") == 0
                || std::strcmp(name, "DLG_MAGE") == 0
                || std::strcmp(name, "DLG_WAND_SCROLL") == 0
                || std::strcmp(name, "DLG_CAST_SPELL") == 0) {
                dialog = candidate;
                break;
            }
        }
    } __except (1) {
        dialog = nullptr;
    }
    return dialog;
}

bool isRetailSpellPriceDialog(game::CDialogInterf* dialog)
{
    bool valid{};
    __try {
        if (!dialog || !dialog->data || !dialog->data->dialogName)
            return false;
        const auto* name = dialog->data->dialogName;
        valid = std::strcmp(name, "DLG_R_C_SPELL") == 0
            || std::strcmp(name, "DLG_RESEARCH_SPELL") == 0
            || std::strcmp(name, "DLG_SPELL") == 0
            || std::strcmp(name, "DLG_SPELL_INFO") == 0
            || std::strcmp(name, "DLG_MAGE") == 0
            || std::strcmp(name, "DLG_WAND_SCROLL") == 0
            || std::strcmp(name, "DLG_CAST_SPELL") == 0;

        if (!valid) {
            const auto& api = game::CDialogInterfApi::get();
            constexpr const char* controls[] = {
                "TXT_COST", "TXT_PRICE", "TXT_INFO", "TXT_SPELL_INFO",
                "TXT_CASTING_COST", "TXT_USE_COST", "TXT_CAST_COST",
                "TXT_SPELL_CASTING_COST", "TXT_BUY_COST", "TXT_RESEARCH_COST"};
            for (const auto* control : controls) {
                if (api.findControl && api.findControl(dialog, control)) {
                    valid = true;
                    break;
                }
            }
        }
    } __except (1) {
        valid = false;
    }
    return valid;
}

game::CDialogInterf* getRetailSpellDialog(void* layoutData,
                                          void* dialogData,
                                          void* thisptr = nullptr)
{
    __try {
        auto* layout = reinterpret_cast<game::IEncLayout*>(thisptr);
        if (layout && layout->dialog && isRetailSpellPriceDialog(layout->dialog))
            return layout->dialog;
    } __except (1) {
    }

    auto* direct = reinterpret_cast<game::CDialogInterf*>(dialogData);
    if (isRetailSpellPriceDialog(direct))
        return direct;

    game::CDialogInterf* dialog{};
    __try {
        if (layoutData) {
            auto* layoutInterface = reinterpret_cast<game::IEncLayout*>(
                reinterpret_cast<std::uint8_t*>(layoutData) + 8);
            if (layoutInterface && layoutInterface->dialog
                && isRetailSpellPriceDialog(layoutInterface->dialog)) {
                dialog = layoutInterface->dialog;
            }
            if (!dialog) {
                auto* directLayout = reinterpret_cast<game::IEncLayout*>(layoutData);
                if (directLayout && directLayout->dialog
                    && isRetailSpellPriceDialog(directLayout->dialog)) {
                    dialog = directLayout->dialog;
                }
            }
        }
    } __except (1) {
        dialog = nullptr;
    }
    return dialog;
}

game::CMidgardID* getRetailSpellId(void* thisptr, int spellIndex)
{
    game::CMidgardID* result{};
    __try {
        if (!thisptr || spellIndex < 0 || spellIndex > 4096)
            return nullptr;

        constexpr std::uintptr_t kRetailPageIndex = 0x4a2b00;
        using PageIndex = int(__thiscall*)(void*);
        const auto pageIndex = reinterpret_cast<PageIndex>(kRetailPageIndex);
        const int page = pageIndex(thisptr);
        if (page < 0 || page > 4096)
            return nullptr;

        auto* vectorObject = *reinterpret_cast<std::uint8_t**>(
            reinterpret_cast<std::uint8_t*>(thisptr) + 0x24);
        if (!vectorObject || !readableMemory(vectorObject, sizeof(void*)))
            return nullptr;
        auto* pages = *reinterpret_cast<std::uint8_t**>(vectorObject);
        if (!pages || !readableMemory(pages + page * 0x10, sizeof(void*)))
            return nullptr;
        auto* spellArray = *reinterpret_cast<game::CMidgardID**>(
            pages + page * 0x10);
        if (!spellArray || !readableMemory(spellArray + spellIndex,
                                           sizeof(game::CMidgardID)))
            return nullptr;
        result = spellArray + spellIndex;
    } __except (1) {
        result = nullptr;
    }
    return result;
}

/**
 * CEncParamIDPlayer is also used for spell encyclopedia entries.  The
 * generic popup receives only CEncParamBase, therefore use the known objectId
 * field after confirming the id category is Spell.  This prevents unit/site
 * encyclopedia popups from being touched.
 */
const game::CMidgardID* getSpellObjectId(const game::CEncParamBase* encParam)
{
    const game::CMidgardID* result{};
    __try {
        if (!encParam || !encParam->data)
            return nullptr;

        const auto& idApi = game::CMidgardIDApi::get();
        if (!idApi.getType)
            return nullptr;

        auto* vftable = *reinterpret_cast<void***>(const_cast<game::CEncParamBase*>(encParam));
        if (!vftable || !vftable[2] || !vftable[3])
            return nullptr;

        using HasObjectId = bool(__thiscall*)(const game::CEncParamBase*);
        using GetObjectId = const game::CMidgardID*(__thiscall*)(const game::CEncParamBase*);
        if (!reinterpret_cast<HasObjectId>(vftable[2])(encParam))
            return nullptr;
        result = reinterpret_cast<GetObjectId>(vftable[3])(encParam);
        if (!result || idApi.getType(result) != game::IdType::Spell)
            return nullptr;
    } __except (1) {
        result = nullptr;
    }
    return result;
}

const game::CMidgardID* getSpellPlayerId(const game::CEncParamBase* encParam)
{
    const game::CMidgardID* result{};
    __try {
        if (!encParam)
            return nullptr;
        const auto* candidate = reinterpret_cast<const game::CEncParamIDPlayer*>(encParam);
        if (!candidate->playerId || candidate->playerId == &game::emptyId)
            return nullptr;
        const auto& idApi = game::CMidgardIDApi::get();
        if (!idApi.getType || idApi.getType(candidate->playerId) != game::IdType::Player)
            return nullptr;
        result = candidate->playerId;
    } __except (1) {
        result = nullptr;
    }
    return result;
}

const game::CMidgardID* getSpellLordId(const game::CEncParamBase* encParam,
                                       game::CPhase* phase)
{
    const game::CMidgardID* playerId = getSpellPlayerId(encParam);
    __try {
        if (!playerId && phase) {
            const auto& phaseApi = game::CPhaseApi::get();
            if (phaseApi.getCurrentPlayerId)
                playerId = phaseApi.getCurrentPlayerId(phase);
        }
        if (!playerId || !phase)
            return nullptr;
        const auto& phaseApi = game::CPhaseApi::get();
        if (!phaseApi.getDataCache)
            return nullptr;
        const auto* objectMap = phaseApi.getDataCache(phase);
        const auto* player = objectMap ? getPlayer(objectMap, playerId) : nullptr;
        return player ? &player->lordId : nullptr;
    } __except (1) {
        return nullptr;
    }
}

const game::CMidgardID* getSpellLordId(const game::IMidgardObjectMap* objectMap,
                                       const game::CMidgardID* playerId)
{
    __try {
        const auto* player = objectMap && playerId ? getPlayer(objectMap, playerId) : nullptr;
        return player ? &player->lordId : nullptr;
    } __except (1) {
        return nullptr;
    }
}

void setSpellPriceTextBox(game::CTextBoxInterf* textBox,
                          const game::Bank& bank,
                          bool compact,
                          const char* generatedLabel = nullptr)
{
    if (!textBox || !textBox->data)
        return;

    std::string nativeText;
    if (textBox->data->text.string)
        nativeText = textBox->data->text.string;

    (void)compact;
    const auto* effectiveLabel = effectivePriceLabel(nativeText, generatedLabel);
    const auto beforeMerge = nativeText;
    const bool researchTarget = isResearchLabel(effectiveLabel);
    const std::string normalized = mergeMissingResources(std::move(nativeText), bank,
                                                         effectiveLabel, researchTarget);
    if (normalized.empty() || textBox->data->text.string
        && std::strcmp(normalized.c_str(), textBox->data->text.string) == 0)
        return;

    static thread_local bool updating = false;
    if (updating || !canSetNativeTextBoxString())
        return;
    updating = true;
    setNativeTextBoxString(textBox, normalized.c_str());
    updating = false;
}

game::CTextBoxInterf* findSpellPriceTextBox(
    game::CDialogInterf* dialog,
    std::initializer_list<const char*> controlNames,
    const char* targetLabel)
{
    using namespace game;
    if (!dialog || !dialog->data)
        return nullptr;

    const bool researchTarget = targetLabel &&
        (std::strcmp(targetLabel, kResearchLabelCp1251) == 0
         || std::strcmp(targetLabel, kResearchShortLabelCp1251) == 0);
    const bool usageTarget = targetLabel &&
        (std::strcmp(targetLabel, kUseLabelCp1251) == 0
         || std::strcmp(targetLabel, kUseShortLabelCp1251) == 0);
    const bool dedicatedResearchCard = dialog->data->dialogName
        && std::strcmp(dialog->data->dialogName, "DLG_R_C_SPELL") == 0;
    CTextBoxInterf* semanticFallback{};
    CTextBoxInterf* genericFallback{};
    const auto& api = CDialogInterfApi::get();
    for (const auto* name : controlNames) {
        if (!name || !api.findControl(dialog, name))
            continue;
        auto* textBox = api.findTextBox(dialog, name);
        if (!textBox || !textBox->data)
            continue;
        const std::string text = textBox->data->text.string
            ? textBox->data->text.string : std::string{};
        if (researchTarget && hasResearchCaption(text))
            return textBox;
        if (usageTarget && hasUsageCaption(text))
            return textBox;
        if (researchTarget && hasUsageCaption(text))
            continue;
        if (researchTarget
            && (std::strcmp(name, "TXT_RESEARCH_COST") == 0
                || std::strcmp(name, "TXT_BUY_COST") == 0)
            && (hasResearchCaption(text) || dedicatedResearchCard)) {
            semanticFallback = semanticFallback ? semanticFallback : textBox;
        } else if (usageTarget
                   && (std::strcmp(name, "TXT_CASTING_COST") == 0
                       || std::strcmp(name, "TXT_USE_COST") == 0
                       || std::strcmp(name, "TXT_CAST_COST") == 0
                       || std::strcmp(name, "TXT_SPELL_CASTING_COST") == 0)) {
            semanticFallback = semanticFallback ? semanticFallback : textBox;
        }
        if (!researchTarget || !hasUsageCaption(text))
            genericFallback = genericFallback ? genericFallback : textBox;
    }
    if (targetLabel && *targetLabel)
        return semanticFallback;
    return genericFallback;
}

} // namespace

void setSpellBankPrice(game::CDialogInterf* dialog,
                       const game::Bank& bank,
                       std::initializer_list<const char*> controlNames,
                       bool compact,
                       const char* generatedLabel)
{
    using namespace game;
    if (!dialog || !dialog->data || isSpellCard(dialog))
        return;

    const auto* targetLabel = generatedLabel ? generatedLabel : kResearchLabelCp1251;
    auto* textBox = findSpellPriceTextBox(dialog, controlNames, targetLabel);
    if (textBox)
        setSpellPriceTextBox(textBox, bank, compact, targetLabel);
}

void setSpellCastingGold(game::CDialogInterf* dialog,
                         const game::Bank& bank)
{
    using namespace game;
    if (!dialog || !dialog->data)
        return;
    if (isSpellCard(dialog)) {
        setSpellCardPrices(dialog, bank);
        return;
    }

    constexpr const char* names[] = {
        "TXT_CASTING_COST", "TXT_USE_COST", "TXT_CAST_COST", "TXT_SPELL_CASTING_COST",
        "TXT_SPELL_INFO", "TXT_INFO", "TXT_COST", "TXT_PRICE",
        "TXT_RESEARCH_COST", "TXT_BUY_COST"};
    const auto& api = CDialogInterfApi::get();
    const auto* dialogName = dialog->data->dialogName;
    const bool standaloneUseDialog = std::strcmp(dialogName, "DLG_WAND_SCROLL") == 0
        || std::strcmp(dialogName, "DLG_CAST_SPELL") == 0
        || std::strcmp(dialogName, "DLG_SPELL") == 0
        || std::strcmp(dialogName, "DLG_SPELL_INFO") == 0;
    int matchedControls = 0;
    for (const auto* name : names) {
        if (!api.findControl(dialog, name))
            continue;
        auto* textBox = api.findTextBox(dialog, name);
        if (!textBox || !textBox->data)
            continue;
        ++matchedControls;

        const std::string native = textBox->data->text.string
            ? textBox->data->text.string
            : std::string{};
        const bool explicitControl = std::strcmp(name, "TXT_CASTING_COST") == 0
            || std::strcmp(name, "TXT_USE_COST") == 0
            || std::strcmp(name, "TXT_CAST_COST") == 0
            || std::strcmp(name, "TXT_SPELL_CASTING_COST") == 0
            || (standaloneUseDialog && std::strcmp(name, "TXT_COST") == 0);
        const bool useCaption = native.find(kUseLabelCp1251) != std::string::npos
            || native.find(kUseShortLabelCp1251) != std::string::npos
            || native.find("Cost of use:") != std::string::npos
            || native.find("Usage cost:") != std::string::npos;
        const bool genericControl = std::strcmp(name, "TXT_COST") == 0
            || std::strcmp(name, "TXT_PRICE") == 0
            || std::strcmp(name, "TXT_INFO") == 0
            || std::strcmp(name, "TXT_SPELL_INFO") == 0;
        const bool mageBook = std::strcmp(dialogName, "DLG_MAGE") == 0
            || std::strcmp(dialogName, "DLG_R_C_SPELL") == 0
            || std::strcmp(dialogName, "DLG_RESEARCH_SPELL") == 0;
        const bool genericUsageAlias = genericControl
            || (!mageBook && std::strcmp(name, "TXT_BUY_COST") == 0);
        const bool combinedResearchUseControl =
            std::strcmp(dialogName, "DLG_RESEARCH_SPELL") == 0
            && genericControl && hasUsageCaption(native);
        const bool implicitUsageControl = genericUsageAlias
            && (combinedResearchUseControl
                || (!hasResearchCaption(native)
                    && (containsManaMarker(native) || containsGoldLabel(native)
                        || hasBankValue(bank))));
        if (!explicitControl && !useCaption && !implicitUsageControl)
            continue;

        setSpellPriceTextBox(textBox, bank, true, kUseLabelCp1251);
    }
}

namespace {

struct SpellTitle
{
    const void* dialog{};
    std::string name;
};

SpellTitle g_spellTitle;

const char* safeGlobalText(const game::CMidgardID& textId)
{
    __try {
        return getGlobalText(textId);
    } __except (1) {
        return nullptr;
    }
}

std::string toLower(std::string text)
{
    for (auto& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

std::string spellDisplayName(const std::string& spellKey)
{
    if (spellKey.empty())
        return {};

    auto upperKey = spellKey;
    for (auto& c : upperKey)
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));

    game::CMidgardID id{};
    game::CMidgardIDApi::get().fromString(&id, upperKey.c_str());
    auto* spell = game::SpellUtilsApi::get().findSpellById(&id);
    auto* data = safeSpellData(spell);
    if (!data)
        return {};

    const auto* text = safeGlobalText(data->name.id);
    return text ? spell_price_text::normalizedName(text) : std::string{};
}

const std::vector<std::string>& spellKeysForName(const std::string& name)
{
    static std::unordered_map<std::string, std::vector<std::string>> index;
    static bool built = false;
    if (!built) {
        for (const auto& key : listSpellIds()) {
            auto displayName = spellDisplayName(key);
            if (!displayName.empty())
                index[displayName].push_back(toLower(key));
        }
        built = !index.empty();
    }

    static const std::vector<std::string> none;
    const auto found = index.find(name);
    return found == index.end() ? none : found->second;
}

/** True while the price resolved by a render/popup hook still owns the page. */
bool hookPriceOwnsPage(const std::string& spellKey)
{
    return g_lastSpellPrice.valid && g_lastSpellPrice.fromHook
        && g_lastSpellPrice.spellKey == spellKey;
}

/** Remembers the page title and binds a freshly hooked price to that page. */
void rememberSpellTitle(const game::CDialogInterf* dialog, const std::string& title)
{
    g_spellTitle = SpellTitle{dialog, title};
    if (g_lastSpellPrice.valid && g_lastSpellPrice.fromHook
        && g_lastSpellPrice.boundTitle.empty()) {
        const auto name = spellDisplayName(g_lastSpellPrice.spellKey);
        if (name.empty() || name == title)
            g_lastSpellPrice.boundTitle = title;
    }
}

/**
 * True when the remembered price belongs to the page of `dialog`.  A price is
 * used only for the page whose title it was bound to; for any other title it
 * is rebuilt from the spell named in the title (the book outside the capital
 * never runs the render hook).  If the title cannot be resolved nothing is
 * added, so a price can never leak onto another spell's page.
 */
bool ensureStateMatchesTitle(const game::CDialogInterf* dialog)
{
    if (g_spellTitle.dialog != dialog || g_spellTitle.name.empty()) {
        return g_lastSpellPrice.valid && g_lastSpellPrice.fromHook
            && g_lastSpellPrice.boundTitle.empty();
    }

    if (g_lastSpellPrice.valid && g_lastSpellPrice.boundTitle == g_spellTitle.name)
        return true;

    const auto& keys = spellKeysForName(g_spellTitle.name);
    std::string chosen;
    if (keys.size() == 1) {
        chosen = keys.front();
    } else {
        for (const auto& key : keys) {
            if (key == toLower(g_lastSpellPrice.spellKey))
                chosen = key;
        }
    }
    if (chosen.empty()) {
        g_lastSpellPrice.valid = false;
        return false;
    }

    game::Bank research{};
    game::Bank purchase{};
    game::Bank casting{};
    const bool haveResearch =
        (!g_lastSpellPrice.lordId.empty()
         && lookupSpellResearchResourceCost(chosen, g_lastSpellPrice.lordId, research))
        || lookupSpellResearchResourceCost(chosen, {}, research);
    const bool havePurchase = lookupSpellResourceCost(chosen, true, purchase);
    const bool haveCasting = lookupSpellResourceCost(chosen, false, casting);
    if (!haveCasting && !haveResearch) {
        g_lastSpellPrice.valid = false;
        return false;
    }

    g_lastSpellPrice.spellKey = chosen;
    g_lastSpellPrice.research = research;
    g_lastSpellPrice.researchKnown = haveResearch;
    g_lastSpellPrice.purchase = havePurchase ? purchase : research;
    g_lastSpellPrice.casting = casting;
    g_lastSpellPrice.boundTitle = g_spellTitle.name;
    g_lastSpellPrice.fromHook = false;
    g_lastSpellPrice.valid = true;
    return true;
}

} // namespace

void updateSpellPriceFromTextBox(game::CTextBoxInterf* textBox,
                                 const char* nativeValue)
{
    if (!textBox || !nativeValue)
        return;

    auto* dialog = findSpellPriceDialog(textBox);
    if (!dialog)
        return;

    if (const auto title = spell_price_text::extractSpellTitle(nativeValue); !title.empty())
        rememberSpellTitle(dialog, spell_price_text::normalizedName(title));

    const auto& api = game::CDialogInterfApi::get();

    if (std::strcmp(dialog->data->dialogName, "DLG_CAST_SPELL") == 0 && hasGoldIcon(dialog)) {
        for (const auto* crystal : {"TXT_ORANGE", "TXT_BLANC", "TXT_JAUNE", "TXT_ROUGE",
                                    "TXT_BLUE"}) {
            if (api.findControl(dialog, crystal) && api.findTextBox(dialog, crystal) == textBox) {
                setGoldIconText(dialog, currentPlayerGold());
                return;
            }
        }
    }

    constexpr const char* names[] = {
        "TXT_COST", "TXT_PRICE", "TXT_INFO", "TXT_SPELL_INFO",
        "TXT_CASTING_COST", "TXT_USE_COST", "TXT_CAST_COST",
        "TXT_SPELL_CASTING_COST", "TXT_BUY_COST", "TXT_RESEARCH_COST"};
    const char* controlName = "<unknown>";
    for (const auto* name : names) {
        if (api.findControl(dialog, name) && api.findTextBox(dialog, name) == textBox) {
            controlName = name;
            break;
        }
    }
    if (isSpellCard(dialog)) {
        if (std::strcmp(controlName, "TXT_BUY_COST") == 0)
            clearSpellCardPurchasePrice(textBox);
        else if (std::strcmp(controlName, "TXT_CASTING_COST") == 0
                 && ensureStateMatchesTitle(dialog))
            setSpellCardUsageGold(dialog, textBox, g_lastSpellPrice.casting);
        return;
    }
    if (!ensureStateMatchesTitle(dialog))
        return;

    const auto isNamed = [&api, dialog, textBox](const char* name) {
        return api.findControl(dialog, name) && api.findTextBox(dialog, name) == textBox;
    };
    const auto* dialogName = dialog->data->dialogName ? dialog->data->dialogName : "";
    const std::string native{nativeValue};
    const bool namedResearchControl = isNamed("TXT_RESEARCH_COST")
        || isNamed("TXT_BUY_COST");
    const bool research = namedResearchControl
        || (std::strcmp(dialogName, "DLG_RESEARCH_SPELL") == 0
            && isNamed("TXT_COST") && hasResearchCaption(native));
    const bool namedCasting = isNamed("TXT_CASTING_COST") || isNamed("TXT_USE_COST")
        || isNamed("TXT_CAST_COST") || isNamed("TXT_SPELL_CASTING_COST");
    const bool unnamedTextBox = std::strcmp(controlName, "<unknown>") == 0;
    const bool unnamedCombinedResearch =
        std::strcmp(dialogName, "DLG_RESEARCH_SPELL") == 0
        && unnamedTextBox && hasResearchCaption(native)
        && hasUsageCaption(native);
    const bool unnamedResearch =
        std::strcmp(dialogName, "DLG_RESEARCH_SPELL") == 0
        && unnamedTextBox && hasResearchCaption(native)
        && !hasUsageCaption(native);
    const bool unnamedUsage = unnamedTextBox && !hasResearchCaption(native)
        && (hasUsageCaption(native) || containsManaMarker(native)
            || containsGoldLabel(native));
    const bool labelledCasting = native.find(kUseLabelCp1251) != std::string::npos
        || native.find(kUseShortLabelCp1251) != std::string::npos
        || native.find("Cost of use:") != std::string::npos
        || native.find("Usage cost:") != std::string::npos;
    const bool genericCasting = !research && !unnamedCombinedResearch
        && !unnamedResearch
        && (isNamed("TXT_COST") || isNamed("TXT_PRICE")
            || isNamed("TXT_INFO") || isNamed("TXT_SPELL_INFO"))
        && !hasResearchCaption(native)
        && (labelledCasting || containsManaMarker(native)
            || containsGoldLabel(native) || g_lastSpellPrice.casting.gold > 0);

    if (research || unnamedCombinedResearch || unnamedResearch) {
        if (g_lastSpellPrice.researchKnown) {
            setSpellPriceTextBox(textBox, g_lastSpellPrice.research, false,
                                 kResearchLabelCp1251);
        }
        if (labelledCasting || unnamedCombinedResearch
            || (research && (containsManaMarker(native)
                             || containsGoldLabel(native)))) {
            setSpellPriceTextBox(textBox, g_lastSpellPrice.casting, false, kUseLabelCp1251);
        }
    } else if (namedCasting || labelledCasting || genericCasting || unnamedUsage) {
        setSpellPriceTextBox(textBox, g_lastSpellPrice.casting, false, kUseLabelCp1251);
    }
}

game::CEncyclopediaPopup* __fastcall encyclopediaPopupCtorHooked(
    game::CEncyclopediaPopup* thisptr,
    int /*%edx*/,
    game::CEncParamBase* encParam,
    game::CPhase* phase)
{
    rememberMerchantPopupItemFromEncParam(encParam);

    const auto* spellId = getSpellObjectId(encParam);
    const auto* lordId = getSpellLordId(encParam, phase);
    const auto lordIdText = lordId ? idToString(lordId, true) : std::string{};
    game::Bank dbfResearchCost{};
    game::Bank dbfPurchaseCost{};
    game::Bank dbfCastingCost{};
    const bool haveDbfResearch = spellId
        && lookupSpellResearchResourceCost(idToString(spellId, true), lordIdText,
                                           dbfResearchCost);
    const bool haveDbfPurchase = spellId
        && lookupSpellResourceCost(idToString(spellId, true), true, dbfPurchaseCost)
        && hasBankValue(dbfPurchaseCost);
    const bool haveDbfCasting = spellId
        && lookupSpellResourceCost(idToString(spellId, true), false, dbfCastingCost)
        && hasBankValue(dbfCastingCost);
    if (spellId && encParam && encParam->data)
        encParam->data->statuses |= 4;

    g_lastSpellPrice.valid = false;
    g_lastSpellPrice.spellKey.clear();
    g_spellTitle = {};
    if (!lordIdText.empty())
        g_lastSpellPrice.lordId = lordIdText;
    if (spellId) {
        if (auto* spell = game::SpellUtilsApi::get().findSpellById(
                const_cast<game::CMidgardID*>(spellId));
            spell && spell->data) {
            if (haveDbfResearch)
                spell->data->buyCost = dbfResearchCost;
            else if (haveDbfPurchase)
                spell->data->buyCost = dbfPurchaseCost;
            if (haveDbfCasting)
                spell->data->castingCost = dbfCastingCost;
            g_lastSpellPrice.research = haveDbfResearch ? dbfResearchCost : spell->data->buyCost;
            g_lastSpellPrice.purchase = haveDbfPurchase ? dbfPurchaseCost : spell->data->buyCost;
            g_lastSpellPrice.casting = haveDbfCasting ? dbfCastingCost : spell->data->castingCost;
            g_lastSpellPrice.spellKey = idToString(spellId, true);
            g_lastSpellPrice.boundTitle.clear();
            g_lastSpellPrice.fromHook = true;
            g_lastSpellPrice.researchKnown = true;
            g_lastSpellPrice.valid = true;
        }
    }

    auto* result = getOriginalFunctions().encyclopediaPopupCtor(thisptr, encParam, phase);
    if (!result || !spellId)
        return result;

    const game::Bank researchCost = haveDbfResearch ? dbfResearchCost
                                                    : g_lastSpellPrice.research;
    const game::Bank castingCost = haveDbfCasting ? dbfCastingCost
                                                  : g_lastSpellPrice.casting;
    const auto researchPrice = formatBankPrice(researchCost);
    const auto castingPrice = formatBankPrice(castingCost);
    spdlog::debug("[SPELL_PRICE] popup spell={} lord={} research='{}' purchase='{}' casting='{}'",
                  spellId->value,
                  lordIdText,
                  researchPrice,
                  formatBankPrice(g_lastSpellPrice.purchase),
                  castingPrice);

    if (result->data && result->data->encLayout) {
        auto* dialog = result->data->encLayout->dialog;
        setSpellBankPrice(dialog, researchCost,
                          {"TXT_RESEARCH_COST", "TXT_BUY_COST", "TXT_COST",
                           "TXT_PRICE", "TXT_INFO", "TXT_SPELL_INFO"},
                          false, kResearchShortLabelCp1251);
        setSpellCastingGold(dialog, castingCost);
    }
    return result;
}

game::CEncLayoutSpell* __fastcall encLayoutSpellRetailCtorHooked(
    game::CEncLayoutSpell* thisptr,
    int /*%edx*/,
    game::CInterface* parent,
    const game::CMqRect* area)
{
    const auto original = getOriginalFunctions().encLayoutSpellRetailCtor;
    return original ? original(thisptr, parent, area) : thisptr;
}

void __fastcall encLayoutSpellRetailRenderHooked(
    void* thisptr,
    int /*%edx*/,
    int spellIndex)
{
    const auto original = getOriginalFunctions().encLayoutSpellRetailRender;
    auto* spellId = getRetailSpellId(thisptr, spellIndex);
    auto* spell = spellId
        ? game::SpellUtilsApi::get().findSpellById(spellId) : nullptr;
    auto* layout = reinterpret_cast<std::uint8_t*>(thisptr) + 4;
    auto* dialog = getRetailSpellDialog(nullptr, nullptr, layout);
    if (!spellId || !spell)
    {
        if (original)
            original(thisptr, spellIndex);
        return;
    }

    auto* spellData = safeSpellData(spell);
    if (!spellData) {
        if (original)
            original(thisptr, spellIndex);
        return;
    }
    game::Bank liveResearch{};
    game::Bank liveCasting{};
    if (!safeReadSpellBanks(spellData, liveResearch, liveCasting)) {
        if (original)
            original(thisptr, spellIndex);
        return;
    }

    const auto spellKey = idToString(spellId, true);
    game::Bank pendingResearch{};
    game::Bank pendingCasting{};
    const bool havePendingResearch =
        lookupSpellResearchResourceCost(spellKey, {}, pendingResearch);
    const bool havePendingCasting =
        lookupSpellResourceCost(spellKey, false, pendingCasting);
    if (!dialog || !dialog->data) {
        const bool remembered = g_lastSpellPrice.valid
            && g_lastSpellPrice.spellKey == spellKey;
        const auto research = remembered
            ? g_lastSpellPrice.research
            : (havePendingResearch ? pendingResearch : liveResearch);
        const auto casting = havePendingCasting ? pendingCasting : liveCasting;
        g_lastSpellPrice.research = research;
        g_lastSpellPrice.purchase = research;
        g_lastSpellPrice.casting = casting;
        g_lastSpellPrice.spellKey = spellKey;
        g_lastSpellPrice.boundTitle.clear();
        g_lastSpellPrice.fromHook = true;
        g_lastSpellPrice.researchKnown = true;
        g_lastSpellPrice.valid = true;
        g_spellTitle = {};
        safeWriteSpellBanks(spellData, research,
                            havePendingResearch || !formatBankPrice(research).empty(),
                            casting);
        if (original)
            original(thisptr, spellIndex);

        auto* attachedDialog = getRetailSpellDialog(nullptr, nullptr, layout);
        if (!hookPriceOwnsPage(spellKey)) {
        } else if (attachedDialog && attachedDialog->data) {
            setSpellBankPrice(attachedDialog, research,
                              {"TXT_COST", "TXT_BUY_COST", "TXT_RESEARCH_COST",
                               "TXT_PRICE", "TXT_INFO", "TXT_SPELL_INFO"},
                              false, kResearchLabelCp1251);
            setSpellCastingGold(attachedDialog, casting);
        } else {
        }
        return;
    }

    const auto* dialogName = dialog->data->dialogName;
    const bool mageTower = std::strcmp(dialogName, "DLG_MAGE") == 0
        || std::strcmp(dialogName, "DLG_R_C_SPELL") == 0;
    const bool researchPaper = std::strcmp(dialogName, "DLG_RESEARCH_SPELL") == 0;
    const bool researchView = mageTower || researchPaper;
    bool usageView = std::strcmp(dialogName, "DLG_WAND_SCROLL") == 0
        || std::strcmp(dialogName, "DLG_CAST_SPELL") == 0
        || std::strcmp(dialogName, "DLG_SPELL") == 0
        || std::strcmp(dialogName, "DLG_SPELL_INFO") == 0;
    const bool customSpellDetailView = !researchView && !usageView;
    usageView = usageView || customSpellDetailView;

    game::Bank researchCost{};
    game::Bank dbfResearch{};
    const bool haveDbfResearch = lookupSpellResearchResourceCost(spellKey, {}, dbfResearch);
    const bool haveLiveResearch = !formatBankPrice(liveResearch).empty();
    const bool haveRememberedResearch = g_lastSpellPrice.valid
        && g_lastSpellPrice.spellKey == spellKey;
    if (haveRememberedResearch) {
        researchCost = g_lastSpellPrice.research;
    } else if (mageTower && haveLiveResearch) {
        researchCost = liveResearch;
        if (haveDbfResearch && dbfResearch.gold > 0)
            researchCost.gold = dbfResearch.gold;
    } else if (haveDbfResearch) {
        researchCost = dbfResearch;
    } else if (haveLiveResearch) {
        researchCost = liveResearch;
    }
    if (!haveDbfResearch && researchCost.gold <= 0 && liveResearch.gold > 0)
        researchCost.gold = liveResearch.gold;

    game::Bank castingCost = liveCasting;
    game::Bank dbfCasting{};
    if (lookupSpellResourceCost(spellKey, false, dbfCasting))
        castingCost = dbfCasting;

    g_lastSpellPrice.research = researchCost;
    g_lastSpellPrice.purchase = researchCost;
    g_lastSpellPrice.casting = castingCost;
    g_lastSpellPrice.spellKey = spellKey;
    g_lastSpellPrice.boundTitle.clear();
    g_lastSpellPrice.fromHook = true;
    g_lastSpellPrice.researchKnown = true;
    g_lastSpellPrice.valid = true;
    g_spellTitle = {};

    safeWriteSpellBanks(spellData, researchCost,
                        haveDbfResearch || haveLiveResearch, castingCost);
    if (original)
        original(thisptr, spellIndex);
    if (!hookPriceOwnsPage(spellKey)) {
        return;
    }
    if (researchView && (haveDbfResearch || !formatBankPrice(researchCost).empty())) {
        setSpellBankPrice(dialog, researchCost,
                          {"TXT_COST", "TXT_BUY_COST", "TXT_RESEARCH_COST",
                           "TXT_PRICE", "TXT_INFO", "TXT_SPELL_INFO"},
                          false, kResearchLabelCp1251);
    }

    if (usageView || mageTower || researchPaper)
        setSpellCastingGold(dialog, castingCost);
    spdlog::debug("[SPELL_PRICE] book spell={} research='{}'",
                  spellKey, formatBankPrice(researchCost));
}

namespace {

constexpr std::uintptr_t kMageSpellEntry = 0x4fdb9e;
constexpr unsigned char kMageSpellEntryCode[] = {0xb8, 0x62, 0x51, 0x6a, 0x00, 0xe8};
constexpr int kMageEntryLines = 4;
constexpr int kMageEntryTextWidth = 168;

using MageSpellEntry = void(__thiscall*)(void* thisptr, void* arg1, const void* arg2, int index);
MageSpellEntry g_mageSpellEntryOriginal{};

thread_local const game::CMidgardID* g_mageEntrySpell{};

const game::CMidgardID* mageEntrySpellId(void* thisptr, int index)
{
    __try {
        if (!thisptr || index < 0)
            return nullptr;
        auto* data = *reinterpret_cast<std::uint8_t**>(static_cast<std::uint8_t*>(thisptr) + 8);
        auto* ids = data && readableMemory(data + 0x28, sizeof(void*))
            ? *reinterpret_cast<const game::CMidgardID**>(data + 0x28) : nullptr;
        if (!ids || !readableMemory(ids + index, sizeof(game::CMidgardID)))
            return nullptr;
        const auto* id = ids + index;
        return game::CMidgardIDApi::get().getType(id) == game::IdType::Spell ? id : nullptr;
    } __except (1) {
        return nullptr;
    }
}

/**
 * "Цена: 200 золота, 50 маны Жизни": the purchase price (Gspells BUY_C) in the
 * lines the entry has for it.  A longer list loses "маны", then gets shorter
 * names.  Empty for a price without mana: the game's own line stays.
 */
std::string mageEntryPriceText(const game::CMidgardID& spellId, int lines)
{
    game::Bank purchase{};
    if (!lookupSpellResourceCost(idToString(&spellId, true), true, purchase)
        || formatBankPriceWithoutGold(purchase).empty())
        return {};

    using namespace merchant_offer_text;
    const auto resources = formatBankPrice(purchase);
    const auto priceTemplate = getInterfaceText("X005TA0529");
    const auto* font = interfaceFont("normal");
    std::string price;
    for (const auto& list : {joinedResources(resources),
                             joinedResources(withoutManaWord(resources)),
                             joinedResources(shortResourceNames(resources))}) {
        price = fillTemplate(priceTemplate, "%PRICE%", list);
        if (price.empty() || text_width::fits(font, price, kMageEntryTextWidth, lines))
            return price;
    }
    return price;
}

struct MageEntryScope
{
    explicit MageEntryScope(const game::CMidgardID* spellId)
        : previous{g_mageEntrySpell}
    {
        g_mageEntrySpell = spellId;
    }
    ~MageEntryScope()
    {
        g_mageEntrySpell = previous;
    }
    MageEntryScope(const MageEntryScope&) = delete;
    MageEntryScope& operator=(const MageEntryScope&) = delete;

    const game::CMidgardID* previous;
};

void __fastcall mageSpellEntryHooked(void* thisptr,
                                     int /*%edx*/,
                                     void* arg1,
                                     const void* arg2,
                                     int index)
{
    const MageEntryScope scope{mageEntrySpellId(thisptr, index)};
    g_mageSpellEntryOriginal(thisptr, arg1, arg2, index);
}

} // namespace

bool tryUpdateMageSpellListImageText(game::CImage2Text* image, const char* text)
{
    const auto* spellId = g_mageEntrySpell;
    if (!spellId || !image || !text || !getOriginalFunctions().image2TextSetText)
        return false;

    g_mageEntrySpell = nullptr; // one entry picture per builder call
    const auto* font = interfaceFont("normal");
    const int lines = font ? spell_price_text::priceLineRoom(text, *font, kMageEntryTextWidth,
                                                             kMageEntryLines)
                           : 1;
    const auto price = mageEntryPriceText(*spellId, std::max(lines, 1));
    if (price.empty())
        return false;
    const auto entry = spell_price_text::replacePriceLine(text, price);
    if (entry == text)
        return false;

    getOriginalFunctions().image2TextSetText(image, entry.c_str());
    return true;
}

void addMageSpellListHooks(std::vector<HookInfo>& hooks)
{
    const auto version = gameVersion();
    if (version != GameVersion::Akella && version != GameVersion::Russobit)
        return;
    if (std::memcmp(reinterpret_cast<const void*>(kMageSpellEntry), kMageSpellEntryCode,
                    sizeof(kMageSpellEntryCode))
        != 0) {
        spdlog::warn("[SPELL_PRICE] mage tower list not hooked: unexpected code");
        return;
    }
    hooks.emplace_back(HookInfo{reinterpret_cast<void*>(kMageSpellEntry),
                                reinterpret_cast<void*>(mageSpellEntryHooked),
                                reinterpret_cast<void**>(&g_mageSpellEntryOriginal)});
}

} // namespace hooks
