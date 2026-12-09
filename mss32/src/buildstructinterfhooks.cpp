#include "buildstructinterfhooks.h"
#include "cityupgradepricetext.h"
#include "defaultresourcecosts.h"
#include "enrollunitinterfhooks.h"
#include "fortcategory.h"
#include "gameutils.h"
#include "midplayer.h"
#include "midvillage.h"
#include "phasegame.h"
#include "pricedisplayhooks.h"
#include "racetype.h"
#include "spellpricehooks.h"
#include <cctype>
#include <cstring>
#include <Windows.h>
#include <intrin.h>
#include "autodialog.h"
#include "borderedimg.h"
#include "buildstructinterf.h"
#include "buildingtype.h"
#include "dialoginterf.h"
#include "formattedtext.h"
#include "game.h"
#include "globaldata.h"
#include "interfaceutils.h"
#include "image2text.h"
#include "image2scaled.h"
#include "mempool.h"
#include "midgardid.h"
#include "mqrect.h"
#include "multilayerimg.h"
#include "originalfunctions.h"
#include "pictureinterf.h"
#include "smartptr.h"
#include "textboxinterf.h"
#include "upgradeportraitlayout.h"
#include "usracialsoldier.h"
#include "ussoldier.h"
#include "usunitimpl.h"
#include "settings.h"
#include "usersettings.h"
#include "utils.h"
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string>
#include <utility>
#include <vector>
#include <spdlog/spdlog.h>

namespace hooks {
namespace {

struct UpgradePath
{
    game::CMidgardID sourceId;
    game::CMidgardID sourceCanonicalId;
    game::CMidgardID unitId;
    game::CMidgardID unitCanonicalId;
    std::string sourceName;
    std::string targetName;
    int level;
};

struct LayoutState
{
    struct Portrait
    {
        game::CMqRect area{};
        const game::TUsUnitImpl* unit{};
    };

    game::CBuildStructInterf* owner{};
    game::CDialogInterf* dialog{};
    game::CMqRect faceArea{};
    game::CMqRect upgradedArea{};
    std::vector<Portrait> portraits;
    bool active{};
};

LayoutState layoutState;

game::Bank g_lastBuildingCost{};
bool g_haveLastBuildingCost = false;
bool g_lastCostIsCityUpgrade = false;
DWORD g_lastBuildingCostTick = 0;
game::Bank g_cityUpgradeCost{};
bool g_haveCityUpgradeCost = false;
DWORD g_cityUpgradeCostTick = 0;

using NativeCityUpgradeCostCalculator = game::Bank*(__stdcall*)(
    game::Bank*, const game::IMidgardObjectMap*, const game::CMidgardID*,
    const game::CMidgardID*);
NativeCityUpgradeCostCalculator g_nativeCityUpgradeCostCalculator = nullptr;

std::size_t findDecimalToken(const std::string& text, const std::string& number)
{
    if (number.empty())
        return std::string::npos;
    for (auto position = text.find(number); position != std::string::npos;
         position = text.find(number, position + 1)) {
        const auto before = position == 0 ? '\0' : text[position - 1];
        const auto afterPosition = position + number.size();
        const auto after = afterPosition >= text.size() ? '\0' : text[afterPosition];
        if (!std::isdigit(static_cast<unsigned char>(before))
            && !std::isdigit(static_cast<unsigned char>(after)))
            return position;
    }
    return std::string::npos;
}

bool isCityUpgradeMessageText(const char* value)
{
    if (!value || !*value)
        return false;
    static constexpr char citySentence[] =
        "\xD7\xF2\xEE\xE1\xFB \xEE\xF2\xF1\xF2\xF0\xEE\xE8\xF2\xFC";
    static constexpr char cityVerb[] =
        "\xEE\xF2\xF1\xF2\xF0\xEE\xE8\xF2\xFC";
    return std::strstr(value, citySentence) != nullptr
        || std::strstr(value, cityVerb) != nullptr;
}

bool isBuildingConfirmationMessageText(const char* value)
{
    if (!value || !*value)
        return false;
    static constexpr char buildStem[] =
        "\xEF\xEE\xF1\xF2\xF0\xEE";
    return std::strstr(value, buildStem) != nullptr;
}

std::string formatInlineExtraResourcePrice(const game::Bank& cost)
{
    std::string text = formatBankPriceWithoutGold(cost);
    for (std::size_t position = 0; position < text.size();) {
        if (text[position] != '\r' && text[position] != '\n') {
            ++position;
            continue;
        }

        const auto start = position;
        while (position < text.size()
               && (text[position] == '\r' || text[position] == '\n')) {
            ++position;
        }
        text.replace(start, position - start, "\xE8 "); // CP1251: "и "
        position = start + 2;
    }
    return text;
}

std::string insertInlineExtraResourcePrice(const char* nativeValue,
                                           int gold,
                                           const std::string& extra)
{
    if (!nativeValue || !*nativeValue || extra.empty())
        return {};

    const bool cityMessage = isCityUpgradeMessageText(nativeValue);
    const auto insertedText = cityMessage
        ? " " + extra
        : std::string{" \xE8 "} + extra;
    std::string text;
    if (!city_upgrade_text::insertAfterGoldSentence(
            nativeValue, gold, insertedText, cityMessage, text)) {
        return {};
    }
    return text;
}

game::CDialogInterf* parentDialogForTextBox(game::CTextBoxInterf* textBox)
{
    using namespace game;
    if (!textBox || !textBox->interfaceData)
        return nullptr;
    CInterface* current = textBox;
    for (int depth = 0; current && depth < 8; ++depth) {
        if (!current->interfaceData || !current->interfaceData->parent)
            break;
        current = current->interfaceData->parent;
        auto* candidate = reinterpret_cast<CDialogInterf*>(current);
        if (candidate->data
            && std::strcmp(candidate->data->dialogName, "DLG_MESSAGE_BOX") == 0)
            return candidate;
    }
    return nullptr;
}

void rememberBuildingCost(const game::Bank& cost, bool cityUpgrade)
{
    g_lastBuildingCost = cost;
    g_haveLastBuildingCost = true;
    g_lastCostIsCityUpgrade = cityUpgrade;
    g_lastBuildingCostTick = GetTickCount();
    if (cityUpgrade) {
        g_cityUpgradeCost = cost;
        g_haveCityUpgradeCost = true;
        g_cityUpgradeCostTick = g_lastBuildingCostTick;
    }
}

void applyBuildingResourceCost(const game::TBuildingType* building)
{
    if (!building || !building->data) {
        return;
    }

    game::Bank dbfCost{};
    if (!lookupBuildingResourceCost(idToString(&building->id, true), dbfCost)) {
        return;
    }

    if (building->data->cost != dbfCost) {
        building->data->cost = dbfCost;
    }
}

void rememberCityUpgradeCostImpl(game::CPhaseGame* phaseGame,
                                 const game::CMidgardID* cityId)
{
    using namespace game;
    g_haveLastBuildingCost = false;
    g_lastCostIsCityUpgrade = false;
    g_haveCityUpgradeCost = false;
    if (!phaseGame || !cityId)
        return;

    auto* objectMap = CPhaseApi::get().getDataCache(&phaseGame->phase);
    if (!objectMap)
        return;

    auto* fort = getFort(objectMap, cityId);
    if (!fort || !fort->vftable)
        return;
    const auto* fortVftable = static_cast<const CFortificationVftable*>(fort->vftable);
    if (!fortVftable->getCategory(fort)
        || fortVftable->getCategory(fort) != FortCategories::get().village)
        return;

    const auto* village = static_cast<const CMidVillage*>(fort);
    const auto* player = getPlayer(objectMap, &village->ownerId);
    const TRaceType* race = player ? player->raceType : nullptr;

    const int currentTier = village->tierLevel;

    if (!race && player) {
        const auto globalDataPtr = GlobalDataApi::get().getGlobalData();
        const auto* globalData = globalDataPtr ? *globalDataPtr : nullptr;
        if (globalData && globalData->races) {
            race = static_cast<const TRaceType*>(
                GlobalDataApi::get().findById(*globalData->races, &player->raceId));
        }
    }

    if (!race || !race->data || !race->data->cityInfo) {
        spdlog::warn("[CITY_COST] no live race city table city={} owner={} tier={}",
                     cityId->value, village->ownerId.value, currentTier);
        return;
    }

    struct NativeCityTierVector
    {
        game::TRaceTypeCityTierEntry* bgn;
        game::TRaceTypeCityTierEntry* end;
        game::TRaceTypeCityTierEntry* allocatedMemEnd;
        void* allocator;
    };
    const auto* tiers = reinterpret_cast<const NativeCityTierVector*>(
        race->data->cityInfo->entries);
    if (!tiers || !tiers->bgn || !tiers->end || tiers->end < tiers->bgn) {
        spdlog::warn("[CITY_COST] invalid native city tier vector city={} race={} tier={}",
                     cityId->value, idToString(&race->id, true), currentTier);
        return;
    }
    const auto count = static_cast<std::size_t>(tiers->end - tiers->bgn);
    for (std::size_t index = 0; index < count; ++index) {
        const auto* entry = tiers->bgn + index;
        if (!entry || entry->tier != currentTier || !entry->data)
            continue;
        rememberBuildingCost(entry->data->upgradePrice, true);
        return;
    }

    spdlog::warn("[CITY_COST] no native tier entry city={} race={} tier={}",
                 cityId->value, idToString(&race->id, true), currentTier);
}

const game::TBuildingType* findBuildingSafely(const game::CMidgardID* id)
{
    const game::TBuildingType* result = nullptr;
    __try {
        result = getBuilding(id);
    } __except (1) {
        result = nullptr;
    }
    return result;
}

void updateBuildingConfirmationFromTextBoxImpl(game::CTextBoxInterf* textBox,
                                                const char* nativeValue)
{
    using namespace game;
    if (!textBox || !nativeValue || !*nativeValue
        || !g_haveLastBuildingCost || GetTickCount() - g_lastBuildingCostTick > 60000)
        return;
    if (!textBox->data && !isCityUpgradeMessageText(nativeValue))
        return;
    if (!isCityUpgradeMessageText(nativeValue)
        && !isBuildingConfirmationMessageText(nativeValue))
        return;
    const auto extraText = formatInlineExtraResourcePrice(g_lastBuildingCost);
    const auto* extra = extraText.c_str();
    if (extraText.empty())
        return;
    if (g_lastBuildingCost.gold <= 0)
        return;
    const auto gold = std::to_string(static_cast<int>(g_lastBuildingCost.gold));
    if (findDecimalToken(nativeValue, gold) == std::string::npos
        || std::strstr(nativeValue, extra))
        return;

    const auto text = insertInlineExtraResourcePrice(
        nativeValue, static_cast<int>(g_lastBuildingCost.gold), extraText);
    if (text.empty())
        return;
    static thread_local bool updating = false;
    if (updating || !getOriginalFunctions().textBoxSetString)
        return;
    updating = true;
    getOriginalFunctions().textBoxSetString(textBox, text.c_str());
    updating = false;
}

void cityUpgradeImageTextSetHookedImpl(game::CImage2Text* thisptr, const char* value)
{
    using namespace game;
    if (tryUpdateMageSpellListImageText(thisptr, value))
        return;
    if (tryUpdateMercenaryImageText(thisptr, value))
        return;
    if (!thisptr || !value || !*value || !g_haveLastBuildingCost
        || GetTickCount() - g_lastBuildingCostTick > 60000) {
        if (getOriginalFunctions().image2TextSetText)
            getOriginalFunctions().image2TextSetText(thisptr, value);
        return;
    }

    if (!isCityUpgradeMessageText(value)
        && !isBuildingConfirmationMessageText(value)) {
        getOriginalFunctions().image2TextSetText(thisptr, value);
        return;
    }

    const auto extra = formatInlineExtraResourcePrice(g_lastBuildingCost);
    if (extra.empty() || g_lastBuildingCost.gold <= 0) {
        getOriginalFunctions().image2TextSetText(thisptr, value);
        return;
    }
    const auto gold = std::to_string(static_cast<int>(g_lastBuildingCost.gold));
    if (findDecimalToken(value, gold) == std::string::npos
        || std::strstr(value, extra.c_str())) {
        getOriginalFunctions().image2TextSetText(thisptr, value);
        return;
    }

    const auto text = insertInlineExtraResourcePrice(
        value, static_cast<int>(g_lastBuildingCost.gold), extra);
    if (text.empty()) {
        getOriginalFunctions().image2TextSetText(thisptr, value);
        return;
    }
    getOriginalFunctions().image2TextSetText(thisptr, text.c_str());
    spdlog::info(g_lastCostIsCityUpgrade
                     ? "[CITY_COST] image confirmation extra='{}'"
                     : "[BUILD_COST] image confirmation extra='{}'",
                 extra);
}

game::RttiInfo<game::CInterfaceVftable> buildStructRttiInfo{};
game::CInterfaceVftable::HandleMouse buildStructHandleMouse{};

int callBuildStructHandleMouse(game::CBuildStructInterf* interf,
                               const game::TUsUnitImpl* unit,
                               std::uint32_t mouseButton,
                               const game::CMqPoint* mousePosition)
{
    const auto previousUnit = interf->data->displayedUnit;
    interf->data->displayedUnit = unit;
    game::CBuildStructInterfApi::get().unitFaceMouseButtonCallback(interf, mouseButton,
                                                                   mousePosition);
    interf->data->displayedUnit = previousUnit;
    return 1;
}

int __fastcall buildStructHandleMouseHooked(game::CInterface* thisptr,
                                            int /*%edx*/,
                                            std::uint32_t mouseButton,
                                            const game::CMqPoint* mousePosition)
{
    if (mouseButton != WM_RBUTTONDOWN) {
        return buildStructHandleMouse(thisptr, mouseButton, mousePosition);
    }

    auto interf = reinterpret_cast<game::CBuildStructInterf*>(thisptr);
    if (!interf->dialog || !interf->data || !mousePosition) {
        return 1;
    }

    if (layoutState.active && layoutState.owner == interf
        && layoutState.dialog == interf->dialog) {
        for (const auto& portrait : layoutState.portraits) {
            if (portrait.unit
                && game::MqRectApi::get().ptInRect(&portrait.area, mousePosition)) {
                return callBuildStructHandleMouse(interf, portrait.unit, mouseButton,
                                                  mousePosition);
            }
        }
    } else {
        const auto face = game::CDialogInterfApi::get().findPicture(interf->dialog, "IMG_FACE");
        if (face && interf->data->displayedUnit
            && game::MqRectApi::get().ptInRect(face->vftable->getArea(face), mousePosition)) {
            return callBuildStructHandleMouse(interf, interf->data->displayedUnit, mouseButton,
                                              mousePosition);
        }
    }

    return userSettings().hideBuildingPopup
               ? 1
               : buildStructHandleMouse(thisptr, mouseButton, mousePosition);
}

void installBuildStructMouseHandler(game::CBuildStructInterf* interf)
{
    auto base = reinterpret_cast<game::CInterface*>(interf);
    if (base->vftable == &buildStructRttiInfo.vftable) {
        return;
    }

    if (!buildStructHandleMouse) {
        buildStructHandleMouse = base->vftable->handleMouse;
        replaceRttiInfo(buildStructRttiInfo, base->vftable, true);
        buildStructRttiInfo.vftable.handleMouse =
            reinterpret_cast<game::CInterfaceVftable::HandleMouse>(
                buildStructHandleMouseHooked);
    }

    base->vftable = &buildStructRttiInfo.vftable;
}

game::CMidgardID getCanonicalUnitId(const game::TUsUnitImpl* unit)
{
    using namespace game;

    if (!unit) {
        return emptyId;
    }

    auto soldier = gameFunctions().castUnitImplToSoldier(unit);
    if (soldier) {
        const auto baseId = soldier->vftable->getBaseUnitImplId(soldier);
        if (baseId && CMidgardIDApi::get().getType(baseId) == IdType::UnitGlobal) {
            return *baseId;
        }
    }

    return unit->id;
}

std::vector<UpgradePath> getUpgradePaths(const game::CMidgardID& buildingId,
                                         const game::CMidgardID* preferredUnitId = nullptr)
{
    using namespace game;

    std::vector<UpgradePath> result;
    const auto& globalApi = GlobalDataApi::get();
    const auto& idApi = CMidgardIDApi::get();
    const auto& functions = gameFunctions();
    const auto globalDataPtr = globalApi.getGlobalData();
    if (!globalDataPtr) {
        return result;
    }
    const auto globalData = *globalDataPtr;

    if (!globalData || !globalData->units || !globalData->units->map) {
        return result;
    }

    const auto& units = globalData->units->map->data;
    for (auto it = units.bgn; it != units.end; ++it) {
        if (idApi.getType(&it->first) != IdType::UnitGlobal) {
            continue;
        }

        auto racialSoldier = functions.castUnitImplToRacialSoldier(it->second);
        if (!racialSoldier) {
            continue;
        }

        const auto upgradeBuildingId = racialSoldier->vftable->getUpgradeBuildingId(racialSoldier);
        if (!upgradeBuildingId || *upgradeBuildingId != buildingId) {
            continue;
        }

        auto target = functions.castUnitImplToSoldier(it->second);
        const auto previousId = racialSoldier->vftable->getPrevUnitImplId(racialSoldier);
        auto previousImpl = previousId ? static_cast<TUsUnitImpl*>(
                                             globalApi.findById(globalData->units, previousId))
                                       : nullptr;
        auto source = previousImpl ? functions.castUnitImplToSoldier(previousImpl) : nullptr;
        if (!source || !target) {
            continue;
        }

        const auto sourceName = source->vftable->getName(source);
        const auto targetName = target->vftable->getName(target);
        result.push_back(UpgradePath{*previousId, getCanonicalUnitId(previousImpl), it->second->id,
                                     getCanonicalUnitId(it->second), sourceName ? sourceName : "",
                                     targetName ? targetName : "",
                                     target->vftable->getLevel(target)});
    }

    std::vector<UpgradePath> uniquePaths;
    for (auto& path : result) {
        const auto samePath = [&path](const UpgradePath& other) {
            return path.sourceCanonicalId == other.sourceCanonicalId
                   && path.unitCanonicalId == other.unitCanonicalId
                   && path.sourceName == other.sourceName && path.targetName == other.targetName
                   && path.level == other.level;
        };
        const auto duplicate = std::find_if(uniquePaths.begin(), uniquePaths.end(), samePath);
        if (duplicate == uniquePaths.end()) {
            uniquePaths.push_back(std::move(path));
            continue;
        }

        const auto representativeRank = [preferredUnitId](const UpgradePath& candidate) {
            int rank = 0;
            if (preferredUnitId && candidate.unitId == *preferredUnitId) {
                rank += 4;
            }
            if (candidate.unitId == candidate.unitCanonicalId) {
                rank += 2;
            }
            if (candidate.sourceId == candidate.sourceCanonicalId) {
                rank += 1;
            }
            return rank;
        };
        if (representativeRank(path) > representativeRank(*duplicate)) {
            *duplicate = std::move(path);
        }
    }
    result = std::move(uniquePaths);

    std::sort(result.begin(), result.end(),
              [](const UpgradePath& first, const UpgradePath& second) {
                  if (first.level != second.level) {
                      return first.level < second.level;
                  }
                  if (first.sourceName != second.sourceName) {
                      return first.sourceName < second.sourceName;
                  }
                  if (first.sourceCanonicalId != second.sourceCanonicalId) {
                      return first.sourceCanonicalId < second.sourceCanonicalId;
                  }
                  return first.unitCanonicalId < second.unitCanonicalId;
              });
    return result;
}

std::string getTargetNames(const std::vector<UpgradePath>& paths)
{
    std::string result;
    for (const auto& path : paths) {
        if (!result.empty()) {
            result += ", ";
        }
        result += path.targetName;
    }
    return result;
}

int getTextWidth(game::CTextBoxInterf* textBox, const std::string& text)
{
    using namespace game;

    FormattedTextPtr formattedText;
    IFormattedTextApi::get().getFormattedText(&formattedText);
    if (!formattedText.data) {
        return 0;
    }

    std::string formatted = textBox->data->format.string;
    formatted += text;
    const int width = formattedText.data->vftable->getTextWidth(formattedText.data,
                                                                formatted.c_str());
    SmartPointerApi::get().createOrFree(reinterpret_cast<SmartPointer*>(&formattedText), nullptr);
    return width;
}

int getTextHeight(game::CTextBoxInterf* textBox, const std::string& text, int width)
{
    using namespace game;

    FormattedTextPtr formattedText{};
    IFormattedTextApi::get().getFormattedText(&formattedText);
    if (!formattedText.data) {
        return 0;
    }

    std::string formatted = textBox->data->format.string;
    formatted += text;
    const int height = formattedText.data->vftable->getTextHeight(formattedText.data,
                                                                 formatted.c_str(), width);
    SmartPointerApi::get().createOrFree(reinterpret_cast<SmartPointer*>(&formattedText), nullptr);
    return height;
}

std::string fitSingleLineText(game::CTextBoxInterf* textBox,
                              const std::string& text,
                              int width)
{
    if (getTextWidth(textBox, text) <= width) {
        return text;
    }

    const std::string smallFont = "\\fSmall;";
    if (getTextWidth(textBox, smallFont + text) <= width) {
        return smallFont + text;
    }

    std::string shortened = text;
    while (!shortened.empty()) {
        shortened.pop_back();
        const auto candidate = smallFont + shortened + "...";
        if (getTextWidth(textBox, candidate) <= width) {
            return candidate;
        }
    }

    return smallFont + "...";
}

void restoreLayout(game::CBuildStructInterf* interf)
{
    if (!layoutState.active) {
        layoutState.portraits.clear();
        return;
    }

    if (layoutState.owner == interf && layoutState.dialog == interf->dialog) {
        const auto& dialogApi = game::CDialogInterfApi::get();
        auto face = dialogApi.findPicture(interf->dialog, "IMG_FACE");
        auto upgraded = dialogApi.findTextBox(interf->dialog, "TXT_UPGRADED");
        if (face) {
            face->vftable->setArea(face, &layoutState.faceArea);
        }
        if (upgraded) {
            upgraded->vftable->setArea(upgraded, &layoutState.upgradedArea);
        }
    }

    layoutState.portraits.clear();
    layoutState.active = false;
}

struct FramedFace
{
    game::IMqImage2* image{};
    game::CMqPoint size{};
    const game::TUsUnitImpl* unit{};
};

FramedFace createFramedFace(const game::CMidgardID& unitId, bool leftSide)
{
    using namespace game;

    const auto globalDataPtr = GlobalDataApi::get().getGlobalData();
    const auto globalData = globalDataPtr ? *globalDataPtr : nullptr;
    auto unit = globalData && globalData->units
                    ? static_cast<TUsUnitImpl*>(
                          GlobalDataApi::get().findById(globalData->units, &unitId))
                    : nullptr;
    auto soldier = unit ? gameFunctions().castUnitImplToSoldier(unit) : nullptr;
    const bool smallUnit = !soldier || soldier->vftable->getSizeSmall(soldier);

    auto face = gameFunctions().createUnitFaceImage(const_cast<CMidgardID*>(&unitId), false);
    if (!face) {
        return {};
    }
    face->vftable->setLeftSide(face, leftSide);

    const auto border = smallUnit ? BorderType::UnitSmall : BorderType::UnitLarge;
    auto framedFace = createBorderedImage(reinterpret_cast<IMqImage2*>(face), border);
    CMqPoint size{};
    framedFace->vftable->getSize(framedFace, &size);
    return FramedFace{framedFace, size, unit};
}

FramedFace createFramedFace(const game::CMidgardID& unitId,
                            const game::CMidgardID& canonicalId,
                            bool leftSide)
{
    auto face = createFramedFace(unitId, leftSide);
    if (!face.image && canonicalId != unitId) {
        face = createFramedFace(canonicalId, leftSide);
    }
    return face;
}

struct FacesImage
{
    game::CMultiLayerImg* image{};
    std::vector<LayoutState::Portrait> portraits;
    upgradePortraitLayout::Row layout;
};

FacesImage createFacesImage(const std::vector<UpgradePath>& paths, int width, int height)
{
    using namespace game;

    struct Face
    {
        IMqImage2* image;
        const TUsUnitImpl* unit;
    };

    std::vector<Face> faces;
    std::vector<CMqPoint> sizes;
    for (const auto& path : paths) {
        const auto framedFace = createFramedFace(path.unitId, path.unitCanonicalId, false);
        if (!framedFace.image) {
            continue;
        }
        sizes.push_back(framedFace.size);
        faces.push_back(Face{framedFace.image, framedFace.unit});
    }

    if (faces.empty()) {
        return {};
    }

    auto layout = upgradePortraitLayout::makeFittedRow(sizes, width, height, 8);
    if (!layout.fits) {
        for (const auto& face : faces) {
            face.image->vftable->destructor(face.image, 1);
        }
        return {};
    }

    for (std::size_t i = 0; i < faces.size(); ++i) {
        const auto& area = layout.portraits[i];
        const CMqPoint targetSize{area.right - area.left, area.bottom - area.top};
        if (targetSize.x == sizes[i].x && targetSize.y == sizes[i].y) {
            continue;
        }
        auto scaled = createScaledImage(faces[i].image, targetSize);
        if (!scaled) {
            for (const auto& face : faces) {
                face.image->vftable->destructor(face.image, 1);
            }
            spdlog::warn("[Portrait layout v2] Could not scale portrait; keeping native layout");
            return {};
        }
        faces[i].image->vftable->destructor(faces[i].image, 1);
        faces[i].image = scaled;
    }

    auto image = static_cast<CMultiLayerImg*>(Memory::get().allocate(sizeof(CMultiLayerImg)));
    const auto& multilayerApi = CMultiLayerImgApi::get();
    multilayerApi.constructor(image);

    std::vector<LayoutState::Portrait> portraits;
    portraits.reserve(faces.size());
    for (std::size_t i = 0; i < faces.size(); ++i) {
        const auto& face = faces[i];
        const auto& area = layout.portraits[i];
        multilayerApi.addImage(image, face.image, area.left, area.top);
        portraits.push_back(LayoutState::Portrait{area, face.unit});
    }
    image->data->size = layout.size;

    return FacesImage{image, std::move(portraits), std::move(layout)};
}

game::CMultiLayerImg* createCompositeImage()
{
    auto image = static_cast<game::CMultiLayerImg*>(
        game::Memory::get().allocate(sizeof(game::CMultiLayerImg)));
    return game::CMultiLayerImgApi::get().constructor(image);
}

void showPopupUpgradePaths(game::CDialogInterf* dialog, const std::vector<UpgradePath>& paths)
{
    using namespace game;

    const auto& dialogApi = CDialogInterfApi::get();
    auto from = dialogApi.findPicture(dialog, "IMG_FROM");
    auto to = dialogApi.findPicture(dialog, "IMG_TO");
    auto arrow = dialogApi.findPicture(dialog, "IMG_ARROW");
    auto building = dialogApi.findPicture(dialog, "IMG_BUILDING");
    auto name = dialogApi.findTextBox(dialog, "TXT_BUILDING_NAME");
    auto info = dialogApi.findTextBox(dialog, "TXT_BUILDING_INFO");
    if (!from || !to || !arrow || !building || !name || !info) {
        return;
    }

    const auto content = dialog->data->area;
    constexpr int margin = 4;
    constexpr int gap = 6;
    const int left = content.left + 24;
    const int right = content.right - 24;
    const int width = right - left;
    const int bottom = content.bottom - margin;
    if (width <= 0) {
        return;
    }

    auto rows = createCompositeImage();
    int rowsHeight = 0;
    int rowsWidth = 0;
    for (const auto& path : paths) {
        auto source = createFramedFace(path.sourceId, path.sourceCanonicalId, true);
        auto target = createFramedFace(path.unitId, path.unitCanonicalId, false);
        auto arrowImage = AutoDialogApi::get().loadImage("DLG_R_C_BUILDING_BIGARROW");
        if (!source.image || !target.image || !arrowImage) {
            if (source.image) {
                source.image->vftable->destructor(source.image, 1);
            }
            if (target.image) {
                target.image->vftable->destructor(target.image, 1);
            }
            if (arrowImage) {
                arrowImage->vftable->destructor(arrowImage, 1);
            }
            rows->vftable->destructor(rows, 1);
            return;
        }
        CMqPoint arrowSize{};
        arrowImage->vftable->getSize(arrowImage, &arrowSize);
        const auto layout = upgradePortraitLayout::makeRow({source.size, arrowSize, target.size},
                                                           width, gap);
        if (layout.portraits.size() != 3) {
            source.image->vftable->destructor(source.image, 1);
            target.image->vftable->destructor(target.image, 1);
            arrowImage->vftable->destructor(arrowImage, 1);
            rows->vftable->destructor(rows, 1);
            return;
        }
        const int rowHeight = layout.size.y;
        const int rowWidth = layout.size.x;
        const int x = std::max(0, (width - rowWidth) / 2);
        const auto& multilayerApi = CMultiLayerImgApi::get();
        const auto& sourceArea = layout.portraits[0];
        const auto& arrowArea = layout.portraits[1];
        const auto& targetArea = layout.portraits[2];
        multilayerApi.addImage(rows, source.image, x + sourceArea.left,
                               rowsHeight + sourceArea.top);
        multilayerApi.addImage(rows, arrowImage, x + arrowArea.left,
                               rowsHeight + arrowArea.top);
        multilayerApi.addImage(rows, target.image, x + targetArea.left,
                               rowsHeight + targetArea.top);
        rowsHeight += rowHeight + gap;
        rowsWidth = std::max(rowsWidth, rowWidth);
    }
    rowsHeight -= gap;
    rows->data->size = CMqPoint{width, rowsHeight};

    CMqRect nameArea{left, content.top + margin, right, content.top + margin + 28};
    const int headerBottom = nameArea.bottom + margin;
    const int buildingWidth = building->vftable->getArea(building)->right
                              - building->vftable->getArea(building)->left;
    const int buildingHeight = building->vftable->getArea(building)->bottom
                               - building->vftable->getArea(building)->top;
    CMqRect buildingArea{left, headerBottom, left + buildingWidth, headerBottom + buildingHeight};
    CMqRect infoArea{buildingArea.right + 10, headerBottom, right,
                     headerBottom + std::max(80, buildingHeight)};
    std::string infoText = info->data->text.string;
    const int infoWidth = infoArea.right - infoArea.left;
    const int infoHeight = bottom - headerBottom - rowsHeight - margin;
    if (infoWidth > 0) {
        auto textHeight = getTextHeight(info, infoText, infoWidth);
        if (textHeight > infoHeight) {
            infoText = "\\fSmall;" + infoText;
            textHeight = getTextHeight(info, infoText, infoWidth);
        }
        infoArea.bottom = headerBottom + std::max(buildingHeight, textHeight);
    }
    int rowsTop = infoArea.bottom + margin;

    const bool compact = rowsTop + rowsHeight > bottom;
    if (compact) {
        rowsTop = headerBottom;
    }

    IMqImage2* image = rows;
    const bool namesOnly = rowsTop + rowsHeight > bottom || rowsWidth > width;
    if (namesOnly) {
        rows->vftable->destructor(rows, 1);
        rowsTop = headerBottom;
        rowsHeight = bottom - rowsTop;
        if (rowsHeight <= 0) {
            return;
        }
        auto textImage = static_cast<CImage2Text*>(Memory::get().allocate(sizeof(CImage2Text)));
        CImage2TextApi::get().constructor(textImage, width, rowsHeight);
        std::string text = "\\fSmall;\\hL;";
        for (const auto& path : paths) {
            text += path.sourceName + "\n\\hR;" + path.targetName + "\n\\hL;\n";
        }
        CImage2TextApi::get().setText(textImage, text.c_str());
        image = textImage;
    }

    name->vftable->setArea(name, &nameArea);
    building->vftable->setArea(building, &buildingArea);
    info->vftable->setArea(info, &infoArea);
    const auto nameText = fitSingleLineText(name, name->data->text.string, width);
    CTextBoxInterfApi::get().setString(name, nameText.c_str());
    CTextBoxInterfApi::get().setString(info, infoText.c_str());

    CMqRect imageArea{left, rowsTop, right, rowsTop + rowsHeight};
    from->vftable->setArea(from, &imageArea);
    const CMqPoint offset{};
    const auto& pictureApi = CPictureInterfApi::get();
    pictureApi.setImage(from, image, &offset);
    pictureApi.setImage(to, nullptr, &offset);
    pictureApi.setImage(arrow, nullptr, &offset);
    if (compact || namesOnly) {
        pictureApi.setImage(building, nullptr, &offset);
        CTextBoxInterfApi::get().setString(info, "");
    }
}

void restorePopupControls(game::CDialogInterf* dialog)
{
    for (const auto control : {"IMG_FROM", "IMG_TO", "IMG_ARROW", "IMG_BUILDING",
                                "TXT_BUILDING_NAME", "TXT_BUILDING_INFO"}) {
        game::CDialogInterfApi::get().showControl(dialog, dialog->data->dialogName, control);
    }
}

void showUpgradePaths(game::CBuildStructInterf* interf,
                      const std::vector<UpgradePath>& paths,
                      const std::vector<UpgradePath>& hiddenPaths)
{
    using namespace game;

    const auto& dialogApi = CDialogInterfApi::get();
    auto upgraded = dialogApi.findTextBox(interf->dialog, "TXT_UPGRADED");
    auto info = dialogApi.findTextBox(interf->dialog, "TXT_INFO");
    auto face = dialogApi.findPicture(interf->dialog, "IMG_FACE");
    if (!upgraded || !info || !face) {
        return;
    }

    const auto originalFaceArea = *face->vftable->getArea(face);
    const auto infoArea = *info->vftable->getArea(info);
    const auto availableFaceArea = upgradePortraitLayout::parchmentArea(
        originalFaceArea, infoArea, interf->dialog->data->area);

    auto facesImage = createFacesImage(paths, availableFaceArea.right - availableFaceArea.left,
                                       availableFaceArea.bottom - availableFaceArea.top);
    if (!facesImage.image) {
        return;
    }

    spdlog::debug("[Portrait layout v2] source=({},{},{},{}) paper=({},{},{},{}) row={}x{}",
                  originalFaceArea.left, originalFaceArea.top, originalFaceArea.right,
                  originalFaceArea.bottom, availableFaceArea.left, availableFaceArea.top,
                  availableFaceArea.right, availableFaceArea.bottom,
                  facesImage.layout.size.x, facesImage.layout.size.y);

    CMqRect faceArea{};
    if (!upgradePortraitLayout::placeRow(facesImage.layout, originalFaceArea, availableFaceArea,
                                          faceArea)) {
        facesImage.image->vftable->destructor(facesImage.image, 1);
        return;
    }

    auto unitInfo = dialogApi.findTextBox(interf->dialog, "TXT_UNIT_INFO");
    if (unitInfo) {
        CTextBoxInterfApi::get().setString(unitInfo, "");
    }

    layoutState.owner = interf;
    layoutState.dialog = interf->dialog;
    layoutState.faceArea = originalFaceArea;
    layoutState.upgradedArea = *upgraded->vftable->getArea(upgraded);
    layoutState.portraits.clear();
    layoutState.active = true;

    std::string upgradedText = upgraded->data->text.string;
    if (!upgradedText.empty()) {
        upgradedText += ", ";
    }
    upgradedText += getTargetNames(hiddenPaths);
    auto upgradedArea = layoutState.upgradedArea;
    upgradedArea.right = infoArea.right;
    upgraded->vftable->setArea(upgraded, &upgradedArea);
    const auto fittedUpgradedText = fitSingleLineText(upgraded, upgradedText,
                                                      upgradedArea.right - upgradedArea.left);
    CTextBoxInterfApi::get().setString(upgraded, fittedUpgradedText.c_str());

    face->vftable->setArea(face, &faceArea);

    const game::CMqPoint imageOffset{};
    game::CPictureInterfApi::get().setImage(face, facesImage.image, &imageOffset);

    const int imageLeft = faceArea.left + imageOffset.x;
    const int imageTop = faceArea.top + imageOffset.y;
    layoutState.portraits = std::move(facesImage.portraits);
    for (auto& portrait : layoutState.portraits) {
        portrait.area.left += imageLeft;
        portrait.area.right += imageLeft;
        portrait.area.top += imageTop;
        portrait.area.bottom += imageTop;
    }
}

} // namespace

void updateBuildingConfirmationFromTextBox(game::CTextBoxInterf* textBox,
                                            const char* nativeValue)
{
    __try {
        updateBuildingConfirmationFromTextBoxImpl(textBox, nativeValue);
    } __except (1) {
        spdlog::debug("[BUILD_COST] confirmation refresh skipped after invalid UI state");
    }
}

void __fastcall cityUpgradeImageTextSetHooked(game::CImage2Text* thisptr,
                                               int /*edx*/,
                                               const char* value)
{
    __try {
        cityUpgradeImageTextSetHookedImpl(thisptr, value);
    } __except (1) {
        if (getOriginalFunctions().image2TextSetText)
            getOriginalFunctions().image2TextSetText(thisptr, value);
        spdlog::debug("[CITY_COST] image confirmation refresh skipped after invalid UI state");
    }
}

void rememberCityUpgradeCost(game::CPhaseGame* phaseGame,
                             const game::CMidgardID* cityId)
{
    __try {
        rememberCityUpgradeCostImpl(phaseGame, cityId);
    } __except (1) {
        g_haveLastBuildingCost = false;
        g_lastCostIsCityUpgrade = false;
        g_haveCityUpgradeCost = false;
        spdlog::debug("[CITY_COST] city upgrade lookup skipped after invalid game state");
    }
}

bool isCityUpgradeCostCalculatorCallSite(std::uintptr_t returnAddress)
{
    return returnAddress == 0x004b4078u;
}

game::Bank* __stdcall cityUpgradeCostCalculatorHooked(
    game::Bank* result,
    const game::IMidgardObjectMap* objectMap,
    const game::CMidgardID* firstId,
    const game::CMidgardID* secondId)
{
    if (!g_nativeCityUpgradeCostCalculator) {
        return result;
    }

    auto* nativeResult = g_nativeCityUpgradeCostCalculator(result, objectMap, firstId,
                                                            secondId);
    const auto returnAddress = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    if (!nativeResult || !isCityUpgradeCostCalculatorCallSite(returnAddress)) {
        return nativeResult;
    }

    rememberBuildingCost(*nativeResult, true);
    return nativeResult;
}

void** cityUpgradeCostCalculatorOriginalSlot()
{
    return reinterpret_cast<void**>(&g_nativeCityUpgradeCostCalculator);
}

void applyCityUpgradeConfirmationToDialogImpl(game::CDialogInterf* dialog)
{
    using namespace game;
    if (!dialog || !dialog->data
        || (std::strcmp(dialog->data->dialogName, "DLG_MESSAGE_BOX") != 0
            && std::strcmp(dialog->data->dialogName, "DLG_MESSAGEBOX") != 0)
        || !g_haveCityUpgradeCost
        || GetTickCount() - g_cityUpgradeCostTick > 60000)
        return;

    auto* info = CDialogInterfApi::get().findTextBox(dialog, "TXT_INFO");
    if (!info || !info->data || !info->data->text.string)
        return;
    const char* nativeValue = info->data->text.string;
    const auto extra = formatInlineExtraResourcePrice(g_cityUpgradeCost);
    if (extra.empty() || g_cityUpgradeCost.gold <= 0)
        return;
    const auto gold = std::to_string(static_cast<int>(g_cityUpgradeCost.gold));
    if (findDecimalToken(nativeValue, gold) == std::string::npos
        || std::strstr(nativeValue, extra.c_str()))
        return;

    const auto text = insertInlineExtraResourcePrice(
        nativeValue, static_cast<int>(g_cityUpgradeCost.gold), extra);
    if (text.empty())
        return;
    if (!getOriginalFunctions().textBoxSetString)
        return;
    static thread_local bool updating = false;
    if (updating)
        return;
    updating = true;
    getOriginalFunctions().textBoxSetString(info, text.c_str());
    updating = false;
}

void applyCityUpgradeConfirmationToDialog(game::CDialogInterf* dialog)
{
    __try {
        applyCityUpgradeConfirmationToDialogImpl(dialog);
    } __except (1) {
        spdlog::debug("[CITY_COST] dialog confirmation refresh skipped after invalid UI state");
    }
}

bool patchCityUpgradeMessage(const char* nativeValue, std::string& patchedValue)
{
    patchedValue.clear();
    if (!nativeValue || !*nativeValue || !isCityUpgradeMessageText(nativeValue)
        || !g_haveCityUpgradeCost
        || GetTickCount() - g_cityUpgradeCostTick > 60000
        || g_cityUpgradeCost.gold <= 0) {
        return false;
    }

    const auto extra = formatInlineExtraResourcePrice(g_cityUpgradeCost);
    if (extra.empty())
        return false;

    const auto gold = std::to_string(static_cast<int>(g_cityUpgradeCost.gold));
    if (findDecimalToken(nativeValue, gold) == std::string::npos
        || std::strstr(nativeValue, extra.c_str())) {
        return false;
    }

    auto text = insertInlineExtraResourcePrice(
        nativeValue, static_cast<int>(g_cityUpgradeCost.gold), extra);
    if (text.empty())
        return false;

    patchedValue = std::move(text);
    return true;
}

bool patchBuildingConfirmationMessage(const char* nativeValue, std::string& patchedValue)
{
    patchedValue.clear();
    if (!nativeValue || !*nativeValue || isCityUpgradeMessageText(nativeValue)
        || !g_haveLastBuildingCost || g_lastCostIsCityUpgrade
        || GetTickCount() - g_lastBuildingCostTick > 60000
        || g_lastBuildingCost.gold <= 0) {
        return false;
    }

    if (!isBuildingConfirmationMessageText(nativeValue))
        return false;

    const auto extra = formatInlineExtraResourcePrice(g_lastBuildingCost);
    if (extra.empty())
        return false;
    const auto gold = std::to_string(static_cast<int>(g_lastBuildingCost.gold));
    if (findDecimalToken(nativeValue, gold) == std::string::npos
        || std::strstr(nativeValue, extra.c_str())) {
        return false;
    }

    auto text = insertInlineExtraResourcePrice(
        nativeValue, static_cast<int>(g_lastBuildingCost.gold), extra);
    if (text.empty())
        return false;
    patchedValue = std::move(text);
    return true;
}

void __stdcall buildStructInterfUpdateBuildingPopupHooked(const game::IMidgardObjectMap* objectMap,
                                                          const game::CMidgardID* playerId,
                                                          const game::TBuildingType* building,
                                                          game::CDialogInterf* dialog)
{
    if (dialog && dialog->data) {
        restorePopupControls(dialog);
    }
    getOriginalFunctions().buildStructInterfUpdateBuildingPopup(objectMap, playerId, building,
                                                                dialog);
    if (!building || !dialog || !dialog->data) {
        return;
    }

    const auto paths = getUpgradePaths(building->id);
    if (paths.size() > 1) {
        restorePopupControls(dialog);
        showPopupUpgradePaths(dialog, paths);
    }
    if (gameSettings().showAdditionalResourcePrices && building->data) {
        applyBuildingResourceCost(building);
        rememberBuildingCost(building->data->cost, false);
    }
}

void __fastcall buildStructInterfUpdateBuildingInfoHooked(game::CBuildStructInterf* thisptr,
                                                          int /*%edx*/)
{
    restoreLayout(thisptr);
    getOriginalFunctions().buildStructInterfUpdateBuildingInfo(thisptr);

    if (!thisptr || !thisptr->dialog || !thisptr->data) {
        return;
    }

    installBuildStructMouseHandler(thisptr);

    auto unitInfo = game::CDialogInterfApi::get().findTextBox(thisptr->dialog, "TXT_UNIT_INFO");
    if (unitInfo && userSettings().hideBuildingPopup) {
        game::CTextBoxInterfApi::get().setString(unitInfo, "");
    }

    const auto& buildingId = thisptr->data->buildingId;
    if (game::CMidgardIDApi::get().getType(&buildingId) != game::IdType::Building) {
        return;
    }
    if (gameSettings().showAdditionalResourcePrices) {
        if (const auto* building = findBuildingSafely(&buildingId); building && building->data) {
            applyBuildingResourceCost(building);
            rememberBuildingCost(building->data->cost, false);
        }
    }

    if (!thisptr->data->displayedUnit) {
        return;
    }

    const auto displayedActualUnitId = thisptr->data->displayedUnit->id;
    const auto displayedUnitId = getCanonicalUnitId(thisptr->data->displayedUnit);
    auto paths = getUpgradePaths(buildingId, &displayedActualUnitId);
    const auto primary = std::find_if(paths.begin(), paths.end(),
                                      [&displayedUnitId](const UpgradePath& path) {
                                          return path.unitCanonicalId == displayedUnitId;
                                      });
    if (primary != paths.end() && primary != paths.begin()) {
        std::rotate(paths.begin(), primary, std::next(primary));
    }

    auto hiddenPaths = paths;
    hiddenPaths.erase(std::remove_if(hiddenPaths.begin(), hiddenPaths.end(),
                                     [&displayedUnitId](const UpgradePath& path) {
                                         return path.unitCanonicalId == displayedUnitId;
                                     }),
                      hiddenPaths.end());

    if (!hiddenPaths.empty() && hiddenPaths.size() < paths.size()) {
        showUpgradePaths(thisptr, paths, hiddenPaths);
    }
}

} // namespace hooks
