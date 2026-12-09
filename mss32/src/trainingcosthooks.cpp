#include "trainingcosthooks.h"
#include "utils.h"
#include "defaultresourcecosts.h"
#include "itemtransferhooks.h"
#include "trainerdiscountmath.h"
#include "trainerlabeltext.h"
#include "trainingpricetext.h"
#include "currency.h"
#include "buildstructinterfhooks.h"
#include "draganddropinterf.h"
#include "ddstackgroup.h"
#include "dialoginterf.h"
#include "enrollunitinterfhooks.h"
#include "game.h"
#include "gameutils.h"
#include "midgardid.h"
#include "midstack.h"
#include "midunit.h"
#include "originalfunctions.h"
#include "phase.h"
#include "phasegame.h"
#include "pricedisplayhooks.h"
#include "pricedisplayhooks.h"
#include "spellpricehooks.h"
#include "settings.h"
#include "sitetrainingcampinterf.h"
#include "trainingcostapi.h"
#include "unitutils.h"
#include "usunitimpl.h"
#include "ussoldier.h"
#include "ussoldierimpl.h"
#include "usstackleader.h"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <string>
#include <spdlog/spdlog.h>
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <intrin.h>

namespace hooks {
namespace {

thread_local int g_lowerCostPercent = 0;
thread_local int g_scopeDepth = 0;

thread_local game::CDDStackGroup* g_campStackGroup = nullptr;
thread_local game::Bank g_lastTrainingCost{};
thread_local bool g_haveLastTrainingCost = false;

thread_local game::CMidgardID g_campStackId = game::invalidId;
thread_local const game::CMidDragDropInterf* g_campDragDrop = nullptr;

static volatile unsigned long g_campUiAtMs = 0;
static thread_local int g_campPercent = 0;

struct CountedUnit
{
    bool valid = false;
    game::Bank perPoint{};
    int points = 0;
};

thread_local CountedUnit g_counted;

bool nativeTrainingCost(const game::IMidgardObjectMap* objectMap,
                        const game::CMidgardID* unitId,
                        game::Bank* result)
{
    __try {
        if (!objectMap || !unitId || !result)
            return false;
        const auto& fn = game::gameFunctions();
        const auto* unit = fn.findUnitById(objectMap, unitId);
        if (!unit || !unit->unitImpl)
            return false;
        auto* soldier = fn.castUnitImplToSoldier(unit->unitImpl);
        if (!soldier || !soldier->vftable || !soldier->vftable->getTrainingCost)
            return false;
        const auto* cost = soldier->vftable->getTrainingCost(soldier);
        if (!cost)
            return false;
        *result = *cost;
        return true;
    } __except (1) {
        return false;
    }
}

struct CampCount
{
    bool valid = false;
    bool capped = false;
    int realGold = 0;
    int spent = 0;
    int left = 0;
    int step = 0;
};

thread_local CampCount g_count;

game::CDialogInterf* parentDialogForTrainingTextBox(game::CTextBoxInterf* textBox)
{
    using namespace game;
    if (!textBox || !textBox->interfaceData)
        return nullptr;
    CInterface* current = textBox;
    for (int depth = 0; current && depth < 10; ++depth) {
        if (!current->interfaceData || !current->interfaceData->parent)
            break;
        current = current->interfaceData->parent;
        auto* dialog = reinterpret_cast<CDialogInterf*>(current);
        if (dialog->data) {
            const char* name = dialog->data->dialogName;
            if (std::strcmp(name, "DLG_MESSAGE_BOX") == 0
                || std::strcmp(name, "DLG_MESSAGEBOX") == 0
                || std::strcmp(name, "DLG_TRAINING_CONFIRM") == 0)
                return dialog;
        }
    }
    return nullptr;
}

bool currentTrainingResourceCost(game::Bank& result)
{
    if (g_counted.valid) {
        result = g_counted.perPoint;
        g_lastTrainingCost = result;
        g_haveLastTrainingCost = true;
        return true;
    }
    if (!g_campStackGroup || !g_campStackGroup->data) {
        if (g_haveLastTrainingCost) {
            result = g_lastTrainingCost;
            return true;
        }
        return false;
    }

    const game::CMidgardID* ids[] = {&g_campStackGroup->data->id1,
                                     &g_campStackGroup->data->id2};
    for (const auto* id : ids) {
        if (!id || *id == game::invalidId)
            continue;
        auto* impl = hooks::getUnitImpl(id);
        if (!impl)
            continue;
        auto* soldier = game::gameFunctions().castUnitImplToSoldier(impl);
        if (!soldier || !soldier->vftable->getTrainingCost)
            continue;

        game::Bank dbfCost{};
        if (lookupUnitResourceCost(idToString(id, true), ResourceCostKind::Training,
                                   dbfCost)) {
            if (auto* soldierImpl = getSoldierImpl(impl); soldierImpl && soldierImpl->data)
                soldierImpl->data->trainingCost = dbfCost;
            result = dbfCost;
            g_lastTrainingCost = result;
            g_haveLastTrainingCost = true;
            return true;
        }

        if (const auto* nativeCost = soldier->vftable->getTrainingCost(soldier)) {
            result = *nativeCost;
            g_lastTrainingCost = result;
            g_haveLastTrainingCost = true;
            return true;
        }
    }
    return false;
}

int displayedTrainingGold(const char* nativeValue)
{
    if (!nativeValue || !*nativeValue)
        return 0;
    static constexpr char ruGold[] = "\xE7\xEE\xEB\xEE\xF2\xFB\xF5";
    const auto* goldLabel = std::strstr(nativeValue, ruGold);
    const auto goldRun = TrainerLabelText::goldRunBefore(nativeValue, goldLabel);
    if (!goldRun.begin || goldRun.len == 0)
        return 0;
    int gold = 0;
    for (std::size_t i = 0; i < goldRun.len; ++i)
        gold = gold * 10 + (goldRun.begin[i] - '0');
    return gold;
}

bool trainingCostForGold(const game::Bank& perPoint, int gold, game::Bank& total)
{
    int points = 0;
    if (perPoint.gold > 0 && gold > 0)
        points = gold / perPoint.gold;
    else if (perPoint.gold <= 0 && g_counted.valid)
        points = g_counted.points;
    if (points <= 0)
        return false;
    const auto times = [points](std::int16_t price) {
        return static_cast<std::int16_t>(std::clamp(price * points, 0, 9999));
    };
    total = perPoint;
    total.gold = static_cast<std::int16_t>(std::clamp(gold, 0, 9999));
    total.infernalMana = times(perPoint.infernalMana);
    total.lifeMana = times(perPoint.lifeMana);
    total.deathMana = times(perPoint.deathMana);
    total.runicMana = times(perPoint.runicMana);
    total.groveMana = times(perPoint.groveMana);
    return true;
}

std::string trainingAdditionalPriceLine(const game::Bank& cost)
{
    auto text = formatBankPriceWithoutGold(cost);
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
        text.replace(start, position - start, " \xE8 "); // CP1251 " и "
        position = start + 3;
    }
    if (!text.empty())
        text.insert(0, "\xE8 ");
    return text;
}

std::string trainingConfirmationText(const char* nativeValue, const std::string& priceLine)
{
    std::string text;
    if (training_price_text::insertAfterGoldAmount(nativeValue, priceLine, text))
        return text;
    text = nativeValue;
    text += "\n\\c000;000;000;";
    text += priceLine;
    text += "\\c000;000;000;";
    return text;
}

} // namespace

void updateTrainingConfirmationFromTextBoxImpl(game::CTextBoxInterf* textBox,
                                                const char* nativeValue)
{
    if (!textBox || !nativeValue || !*nativeValue)
        return;
    game::Bank cost{};
    const bool haveCost = currentTrainingResourceCost(cost);

    auto* dialog = parentDialogForTrainingTextBox(textBox);
    const bool genericMessageBox =
        dialog && dialog->data
        && (std::strcmp(dialog->data->dialogName, "DLG_MESSAGE_BOX") == 0
            || std::strcmp(dialog->data->dialogName, "DLG_MESSAGEBOX") == 0);
    if (genericMessageBox) {
        if (!trainerCampUiRecentlyActive())
            return;
    }
    const bool namedTrainingDialog =
        dialog && dialog->data
        && std::strcmp(dialog->data->dialogName, "DLG_TRAINING_CONFIRM") == 0;
    if (!dialog || !dialog->data) {
        if (!trainerCampUiRecentlyActive())
            return;
    }

    game::Bank total{};
    if (!haveCost || !trainingCostForGold(cost, displayedTrainingGold(nativeValue), total))
        return;
    if (!namedTrainingDialog && !trainerCampUiRecentlyActive())
        return;

    if (dialog && std::strcmp(dialog->data->dialogName, "DLG_TRAINING_CONFIRM") == 0) {
        const auto& api = game::CDialogInterfApi::get();
        auto* info = api.findTextBox(dialog, "TXT_INFO");
        auto* xpInfo = api.findTextBox(dialog, "TXT_XP_INFO");
        if (textBox != info && textBox != xpInfo)
            return;
    }

    const auto priceLine = trainingAdditionalPriceLine(total);
    if (priceLine.empty() || std::strstr(nativeValue, priceLine.c_str()))
        return;

    const auto text = trainingConfirmationText(nativeValue, priceLine);
    static thread_local bool updating = false;
    if (updating || !getOriginalFunctions().textBoxSetString)
        return;
    updating = true;
    getOriginalFunctions().textBoxSetString(textBox, text.c_str());
    updating = false;
}

void updateTrainingShortageFromTextBoxImpl(game::CTextBoxInterf* textBox, const char* nativeValue)
{
    static thread_local bool updating = false;
    if (updating || !textBox || !nativeValue || !*nativeValue
        || !getOriginalFunctions().textBoxSetString)
        return;
    static std::string message;
    if (message.empty())
        message = getInterfaceText("X005TA0678");
    const auto text = training_price_text::shortageText(nativeValue, message);
    if (text.empty() || text == nativeValue)
        return;
    updating = true;
    getOriginalFunctions().textBoxSetString(textBox, text.c_str());
    updating = false;
}

void updateTrainingConfirmationFromTextBox(game::CTextBoxInterf* textBox,
                                            const char* nativeValue)
{
    __try {
        updateTrainingShortageFromTextBoxImpl(textBox, nativeValue);
        updateTrainingConfirmationFromTextBoxImpl(textBox, nativeValue);
    } __except (1) {
        spdlog::debug("[TRAINING_COST] confirmation refresh skipped after invalid UI state");
    }
}

void applyTrainingConfirmationToDialogImpl(game::CDialogInterf* dialog)
{
    using namespace game;
    if (!dialog || !dialog->data)
        return;

    const bool namedTrainingDialog =
        std::strcmp(dialog->data->dialogName, "DLG_TRAINING_CONFIRM") == 0;
    const bool genericMessageBox =
        std::strcmp(dialog->data->dialogName, "DLG_MESSAGE_BOX") == 0
        || std::strcmp(dialog->data->dialogName, "DLG_MESSAGEBOX") == 0;
    if (!namedTrainingDialog && !genericMessageBox)
        return;

    if (genericMessageBox) {
        applyCityUpgradeConfirmationToDialog(dialog);
        return;
    }

    auto* info = CDialogInterfApi::get().findTextBox(dialog, "TXT_INFO");
    if (!info || !info->data || !info->data->text.string)
        return;
    const char* nativeValue = info->data->text.string;
    Bank cost{};
    Bank total{};
    if (!currentTrainingResourceCost(cost)
        || !trainingCostForGold(cost, displayedTrainingGold(nativeValue), total))
        return;
    const auto priceLine = trainingAdditionalPriceLine(total);
    if (priceLine.empty() || std::strstr(nativeValue, priceLine.c_str()))
        return;

    const auto text = trainingConfirmationText(nativeValue, priceLine);
    if (!getOriginalFunctions().textBoxSetString)
        return;
    static thread_local bool updating = false;
    if (updating)
        return;
    updating = true;
    getOriginalFunctions().textBoxSetString(info, text.c_str());
    updating = false;
}

void applyTrainingConfirmationToDialog(game::CDialogInterf* dialog)
{
    __try {
        applyTrainingConfirmationToDialogImpl(dialog);
    } __except (1) {
        spdlog::debug("[TRAINING_COST] dialog confirmation refresh skipped after invalid UI state");
    }
}

bool trainerCampUiRecentlyActive()
{
    return g_campUiAtMs && GetTickCount() - g_campUiAtMs < 10000;
}

long trainerCampUiAgeMs()
{
    return g_campUiAtMs ? static_cast<long>(GetTickCount() - g_campUiAtMs) : -1;
}

void resetDiscountScope()
{
    g_scopeDepth = 0;
    g_lowerCostPercent = 0;
}

void clearCampPriceWindow()
{
    resetDiscountScope();
    g_campUiAtMs = 0;
    g_campPercent = 0;
    g_campStackId = game::invalidId;
    g_campStackGroup = nullptr;
    g_campDragDrop = nullptr;
    g_haveLastTrainingCost = false;
    g_lastTrainingCost = game::Bank{};
    g_count = CampCount{};
    g_counted = CountedUnit{};
}

bool trainerCampSessionOpen()
{
    return g_campStackId != game::invalidId;
}

namespace {

int countPercent()
{
    if (g_scopeDepth > 0) {
        return g_lowerCostPercent;
    }
    return trainerCampSessionOpen() ? g_campPercent : 0;
}

bool countRanOut(int cost)
{
    return g_count.valid && cost > 0 && g_count.spent == cost && !g_count.capped
           && TrainerDiscountMath::bankRanOut(g_count.left, g_count.step);
}

} // namespace

int discountedGold(int gold, int lowerCostPercent)
{
    const int clamped = std::clamp(lowerCostPercent, 1, 99);
    const long long discounted = (static_cast<long long>(gold) * (100 - clamped)) / 100;
    return static_cast<int>(std::max<long long>(discounted, 1));
}

int lowerCostPercentForStack(const game::IMidgardObjectMap* objectMap,
                             const game::CMidgardID* stackId)
{
    if (!objectMap || !stackId) {
        return 0;
    }

    if (game::CMidgardIDApi::get().getType(stackId) != game::IdType::Stack) {
        return 0;
    }

    const game::CMidStack* stack = getStack(objectMap, stackId);
    if (!stack) {
        return 0;
    }

    const game::CMidUnit* leaderUnit = game::gameFunctions().findUnitById(objectMap,
                                                                          &stack->leaderId);
    if (!leaderUnit || !leaderUnit->unitImpl) {
        return 0;
    }

    const game::IUsStackLeader* leader = game::gameFunctions().castUnitImplToStackLeader(
        leaderUnit->unitImpl);
    if (!leader) {
        return 0;
    }

    return std::clamp(leader->vftable->getLowerCost(leader), 0, 100);
}

int lowerCostPercentForUnit(const game::IMidgardObjectMap* objectMap,
                            const game::CMidgardID* unitId)
{
    if (!objectMap || !unitId) {
        return 0;
    }

    if (game::CMidgardIDApi::get().getType(unitId) != game::IdType::Unit) {
        return 0;
    }

    const game::CMidgardID* stackId = game::gameFunctions().getStackIdByUnitId(objectMap, unitId);
    if (!stackId) {
        return 0;
    }

    return lowerCostPercentForStack(objectMap, stackId);
}

int lowerCostPercentForId(const game::IMidgardObjectMap* objectMap,
                          const game::CMidgardID* id)
{
    if (!objectMap || !id) {
        return 0;
    }

    switch (game::CMidgardIDApi::get().getType(id)) {
    case game::IdType::Unit:
        return lowerCostPercentForUnit(objectMap, id);
    case game::IdType::Stack:
        return lowerCostPercentForStack(objectMap, id);
    default:
        return 0;
    }
}

TrainingDiscountScope::TrainingDiscountScope(int lowerCostPercent)
{
    if (g_scopeDepth == 0) {
        g_lowerCostPercent = lowerCostPercent;
    }
    ++g_scopeDepth;
}

TrainingDiscountScope::~TrainingDiscountScope()
{
    --g_scopeDepth;
    if (g_scopeDepth == 0) {
        g_lowerCostPercent = 0;
    }
}

game::Bank* __fastcall bankCopyHooked(game::Bank* thisptr, int , const game::Bank* other)
{
    game::Bank* result = getOriginalFunctions().bankCopy(thisptr, other);

    if (!gameSettings().trainerCampLowerCost || g_scopeDepth <= 0) {
        return result;
    }

    spdlog::info("trainer bankCopy depth={} percent={} gold={} ret={:#x}", g_scopeDepth,
                 g_lowerCostPercent, thisptr ? thisptr->gold : -1,
                 reinterpret_cast<std::uintptr_t>(*static_cast<void**>(_AddressOfReturnAddress())));
    return result;
}

game::Bank* __fastcall bankCopyCtorHooked(game::Bank* thisptr, int ,
                                          const game::Bank* other)
{
    game::Bank* result = getOriginalFunctions().bankCopyCtor(thisptr, other);

    if (!gameSettings().trainerCampLowerCost || !thisptr) {
        return result;
    }

    const auto& trainApi = game::TrainingCostApi::get();
    const void* const ret = *static_cast<void**>(_AddressOfReturnAddress());
    if (trainApi.countCopyReturnTrainable && ret == trainApi.countCopyReturnTrainable) {
        g_count = CampCount{};
        const int percent = countPercent();
        if (percent <= 0) {
            return result;
        }
        const auto& bankApi = game::BankApi::get();
        const int gold = bankApi.get(thisptr, game::CurrencyType::Gold);
        const int counting = TrainerDiscountMath::countingGold(gold, percent);
        g_count.valid = true;
        g_count.capped = TrainerDiscountMath::countingCapped(gold, percent);
        g_count.realGold = gold;
        g_count.left = counting;
        if (counting > gold) {
            bankApi.set(thisptr, game::CurrencyType::Gold, static_cast<std::int16_t>(counting));
            spdlog::info("trainer countBank {} -> {} percent={} scope={}", gold, counting,
                         percent, g_scopeDepth);
        }
        return result;
    }

    if (g_scopeDepth <= 0) {
        return result;
    }

    const char* site = nullptr;
    if (trainApi.costCopyReturnTrainUnit && ret == trainApi.costCopyReturnTrainUnit) {
        site = "train";
    } else if (trainApi.costCopyReturnCanAfford && ret == trainApi.costCopyReturnCanAfford) {
        site = "afford";
    } else {
        return result;
    }

    spdlog::info("trainer costCopy site={} gold={}", site, thisptr->gold);
    return result;
}

game::Bank* __fastcall bankAddHooked(game::Bank* thisptr, int , const game::Bank* other)
{
    const bool canTrace = thisptr && other;
    const game::Bank before = canTrace ? *thisptr : game::Bank{};
    auto* result = getOriginalFunctions().bankAdd(thisptr, other);
    if (canTrace) {
    }
    return result;
}

std::int16_t __fastcall bankSetHooked(game::Bank* thisptr, int , game::CurrencyType type,
                                      std::int16_t value)
{
    const bool canTrace = thisptr;
    const game::Bank before = canTrace ? *thisptr : game::Bank{};
    const auto result = getOriginalFunctions().bankSet(thisptr, type, value);
    if (canTrace) {
    }
    return result;
}

game::Bank* __fastcall bankSubtractHooked(game::Bank* thisptr, int ,
                                         const game::Bank* other)
{
    const bool canTrace = thisptr && other;
    const game::Bank before = canTrace ? *thisptr : game::Bank{};
    const auto callNative = [&]() {
        auto* result = getOriginalFunctions().bankSubtract(thisptr, other);
        if (canTrace && (before.gold != thisptr->gold || before.infernalMana != thisptr->infernalMana
                         || before.lifeMana != thisptr->lifeMana
                         || before.deathMana != thisptr->deathMana
                         || before.runicMana != thisptr->runicMana
                         || before.groveMana != thisptr->groveMana)) {
            spdlog::info("[PAYMENT] charged gold={} infernal={} life={} death={} runic={} grove={} "
                         "balance gold {}->{}",
                         before.gold - thisptr->gold, before.infernalMana - thisptr->infernalMana,
                         before.lifeMana - thisptr->lifeMana, before.deathMana - thisptr->deathMana,
                         before.runicMana - thisptr->runicMana,
                         before.groveMana - thisptr->groveMana, before.gold, thisptr->gold);
        }
        if (canTrace) {
        }
        return result;
    };
    if (!gameSettings().trainerCampLowerCost || !thisptr || !other) {
        return callNative();
    }

    const auto& trainApi = game::TrainingCostApi::get();
    const auto& bankApi = game::BankApi::get();
    const void* const ret = *static_cast<void**>(_AddressOfReturnAddress());
    if (trainApi.countStepReturnTrainable && ret == trainApi.countStepReturnTrainable) {
        game::Bank* stepped = callNative();
        if (g_count.valid) {
            const int step = bankApi.get(other, game::CurrencyType::Gold);
            g_count.step = step;
            g_count.spent += step;
            g_count.left = bankApi.get(thisptr, game::CurrencyType::Gold);
        }
        return stepped;
    }

    if (g_scopeDepth <= 0 || g_lowerCostPercent <= 0) {
        return callNative();
    }

    game::Bank* result = callNative();

    const int percent = std::clamp(g_lowerCostPercent, 1, 99);
    const bool ranOut = countRanOut(bankApi.get(other, game::CurrencyType::Gold));
    int paidGold = 0;
    int refundedGold = 0;
    int refundedTotal = 0;
    for (int t = 0; t < 6; ++t) {
        const auto type = static_cast<game::CurrencyType>(t);
        const int had = bankApi.get(&before, type);
        const int paid = had - bankApi.get(thisptr, type);
        if (paid <= 0) {
            continue;
        }
        const bool isGold = type == game::CurrencyType::Gold;
        const int keep = TrainerDiscountMath::chargedGold(bankApi.get(other, type), had, percent,
                                                          isGold && ranOut);
        const int refund = paid - keep;
        if (isGold) {
            paidGold = paid;
        }
        if (refund <= 0) {
            continue;
        }
        bankApi.set(thisptr, type, static_cast<std::int16_t>(had - keep));
        refundedTotal += refund;
        if (type == game::CurrencyType::Gold) {
            refundedGold = refund;
        }
    }
    if (refundedTotal > 0) {
        spdlog::info("trainer priceRefund paid={} refund={} percent={}", paidGold,
                     refundedGold, percent);
    }
    if (ranOut) {
        spdlog::info("trainer wholeTreasury paid={} left={} percent={}", paidGold - refundedGold,
                     bankApi.get(thisptr, game::CurrencyType::Gold), percent);
    }
    g_count = CampCount{};
    return result;
}

bool __stdcall addExperienceHooked(game::CMidgardID* unitId,
                                   int experience,
                                   game::IMidgardObjectMap* objectMap,
                                   int a4)
{
    if (!gameSettings().trainerCampLowerCost || g_scopeDepth <= 0 || g_lowerCostPercent <= 0) {
        return getOriginalFunctions().addExperience(unitId, experience, objectMap, a4);
    }

    spdlog::info("trainer exp vanilla {} percent={}", experience, g_lowerCostPercent);
    return getOriginalFunctions().addExperience(unitId, experience, objectMap, a4);
}

bool __stdcall trainUnitAtTrainerHooked(game::IMidgardObjectMap* objectMap,
                                        const game::CMidgardID* playerId,
                                        const game::CMidgardID* unitId,
                                        int apply)
{
    if (!gameSettings().trainerCampLowerCost) {
        return getOriginalFunctions().trainUnitAtTrainer(objectMap, playerId, unitId, apply);
    }

    spdlog::info("trainer trainUnit enter");

    const int percent = lowerCostPercentForUnit(objectMap, unitId);
    spdlog::info("trainer trainUnit percent={}", percent);
    TrainingDiscountScope scope{percent};
    return getOriginalFunctions().trainUnitAtTrainer(objectMap, playerId, unitId, apply);
}

void __fastcall trainUiActionHooked(game::CDDStackGroup* thisptr,
                                    int ,
                                    int a1,
                                    int a2)
{
    if (!gameSettings().trainerCampLowerCost || !thisptr || !thisptr->data) {
        getOriginalFunctions().trainUiAction(thisptr, a1, a2);
        return;
    }

    if (thisptr != g_campStackGroup) {
        spdlog::debug("trainer uiAction skip=not-camp");
        getOriginalFunctions().trainUiAction(thisptr, a1, a2);
        return;
    }

    spdlog::info("trainer uiAction enter");

    auto* data = thisptr->data;
    const game::IMidgardObjectMap* objectMap = nullptr;
    if (data->phaseGame) {
        objectMap = game::CPhaseApi::get().getDataCache(&data->phaseGame->phase);
    }
    if (!objectMap) {
        objectMap = data->objectMap;
    }

    const char* source = "ids";
    int percent = lowerCostPercentForId(objectMap, &data->id1);
    if (percent <= 0) {
        percent = lowerCostPercentForId(objectMap, &data->id2);
    }
    if (percent <= 0 && g_campStackId != game::invalidId) {
        percent = lowerCostPercentForId(objectMap, &g_campStackId);
        source = "camp";
    }

    spdlog::info("trainer ui percent={} from=action src={}", percent, source);
    g_campPercent = percent;
    g_campUiAtMs = GetTickCount();
    TrainingDiscountScope scope{percent};
    getOriginalFunctions().trainUiAction(thisptr, a1, a2);
}

void __fastcall trainUiTextHooked(game::CSiteTrainingCampInterf* thisptr, int )
{
    if (!gameSettings().trainerCampLowerCost) {
        g_campUiAtMs = GetTickCount();
        if (thisptr && thisptr->trainingCampData) {
            g_campStackGroup = thisptr->trainingCampData->stackGroup;
            g_campStackId = thisptr->trainingCampData->stackId;
            g_campDragDrop = thisptr;
        }
        getOriginalFunctions().setPartyTrainingText(thisptr);
        return;
    }

    spdlog::info("trainer uiText enter");

    resetDiscountScope();
    g_campUiAtMs = GetTickCount();

    g_campStackGroup = nullptr;
    g_campStackId = game::invalidId;
    int percent = 0;
    if (thisptr && thisptr->trainingCampData) {
        auto* data = thisptr->trainingCampData;
        const game::IMidgardObjectMap* objectMap = nullptr;
        if (data->phaseGame) {
            objectMap = game::CPhaseApi::get().getDataCache(&data->phaseGame->phase);
        }
        percent = lowerCostPercentForStack(objectMap, &data->stackId);
        spdlog::info("trainer ui percent={} from=text", percent);
        spdlog::info("trainer camp idcheck={}", lowerCostPercentForId(objectMap, &data->stackId));
    }
    TrainingDiscountScope scope{percent};
    g_campPercent = percent;
    if (thisptr && thisptr->trainingCampData) {
        g_campStackGroup = thisptr->trainingCampData->stackGroup;
        g_campStackId = thisptr->trainingCampData->stackId;
        g_campDragDrop = thisptr;
    }
    getOriginalFunctions().setPartyTrainingText(thisptr);
}

int __stdcall countTrainablePointsHooked(const game::IMidgardObjectMap* objectMap,
                                         const game::CMidgardID* playerId,
                                         const game::CMidgardID* unitId)
{
    const int points = getOriginalFunctions().countTrainablePoints(objectMap, playerId, unitId);
    CountedUnit counted;
    counted.valid = nativeTrainingCost(objectMap, unitId, &counted.perPoint);
    counted.points = points;
    g_counted = counted;
    return points;
}

int __stdcall trainingStatusHooked(const game::IMidgardObjectMap* objectMap,
                                   const game::CMidgardID* playerId,
                                   const game::CMidgardID* unitId)
{
    constexpr int notEnoughResources = 4;
    const auto& orig = getOriginalFunctions();
    const int status = orig.trainingStatus(objectMap, playerId, unitId);
    if (status != 0 || !orig.countTrainablePoints)
        return status;
    if (orig.countTrainablePoints(objectMap, playerId, unitId) > 0)
        return status;
    return notEnoughResources;
}

bool __stdcall canAffordTrainCheckHooked(game::IMidgardObjectMap* objectMap,
                                         const game::CMidgardID* a2,
                                         const game::CMidgardID* a3)
{
    if (!gameSettings().trainerCampLowerCost) {
        return getOriginalFunctions().canAffordTrainCheck(objectMap, a2, a3);
    }

    spdlog::info("trainer canAfford enter");

    int percent = lowerCostPercentForId(objectMap, a3);
    if (percent <= 0) {
        percent = lowerCostPercentForId(objectMap, a2);
    }

    spdlog::info("trainer canAfford percent={}", percent);
    TrainingDiscountScope scope{percent};
    return getOriginalFunctions().canAffordTrainCheck(objectMap, a2, a3);
}

bool __stdcall applyTrainActionHooked(game::IMidgardObjectMap* objectMap,
                                      const game::CMidgardID* a2,
                                      const game::CMidgardID* a3,
                                      const game::CMidgardID* a4,
                                      int a5,
                                      int a6)
{
    if (!gameSettings().trainerCampLowerCost) {
        return getOriginalFunctions().applyTrainAction(objectMap, a2, a3, a4, a5, a6);
    }

    spdlog::info("trainer applyTrain enter");

    int percent = lowerCostPercentForId(objectMap, a4);
    if (percent <= 0) {
        percent = lowerCostPercentForId(objectMap, a3);
    }
    if (percent <= 0) {
        percent = lowerCostPercentForId(objectMap, a2);
    }

    spdlog::info("trainer applyTrain percent={}", percent);
    TrainingDiscountScope scope{percent};
    return getOriginalFunctions().applyTrainAction(objectMap, a2, a3, a4, a5, a6);
}

void __fastcall textBoxSetStringHooked(game::CTextBoxInterf* thisptr,
                                       int ,
                                       const char* value)
{
    const auto setNative = [&](const char* text) {
        getOriginalFunctions().textBoxSetString(thisptr, text);
        updateBuildingConfirmationFromTextBox(thisptr, text);
        updateMerchantDescriptionFromTextBox(thisptr, text);
        updateTrainingConfirmationFromTextBox(thisptr, text);
        updateMercenaryPriceFromTextBox(thisptr, text);
        updateSpellPriceFromTextBox(thisptr, text);
    };
    if (!value || !*value || !gameSettings().trainerCampLowerCost || g_campPercent <= 0
        || g_campStackId == game::invalidId) {
        setNative(value);
        return;
    }

    static thread_local int g_textDiag = 0;
    if (g_textDiag < 40) {
        ++g_textDiag;
        const size_t len = std::strlen(value);
        spdlog::info("trainer text[{}] {}", g_textDiag,
                     std::string{value, value + std::min<size_t>(len, 160)});
    }

    const char* ruGold = std::strstr(value, "\xE7\xEE\xEB\xEE\xF2\xFB\xF5");
    if (!ruGold) {
        setNative(value);
        return;
    }

    const auto goldRun = TrainerLabelText::goldRunBefore(value, ruGold);
    if (goldRun.len == 0) {
        setNative(value);
        return;
    }

    int gold = 0;
    for (size_t i = 0; i < goldRun.len; ++i) {
        gold = gold * 10 + (goldRun.begin[i] - '0');
    }

    const bool counted = g_count.valid && g_count.spent == gold;
    const int discounted = counted ? TrainerDiscountMath::chargedGold(gold, g_count.realGold,
                                                                      g_campPercent,
                                                                      countRanOut(gold))
                                   : discountedGold(gold, g_campPercent);
    if (discounted >= gold) {
        setNative(value);
        return;
    }

    std::string text{value, static_cast<size_t>(goldRun.begin - value)};
    text += std::to_string(discounted);
    text += goldRun.begin + goldRun.len;
    spdlog::info("trainer dialog price {} -> {} percent={}", gold, discounted, g_campPercent);
    setNative(text.c_str());
}

void __fastcall midDragDropInterfDtorHooked(game::CMidDragDropInterf* thisptr, int )
{
    if (!gameSettings().trainerCampLowerCost) {
        getOriginalFunctions().midDragDropInterfDtor(thisptr);
        return;
    }
    if (thisptr == g_campDragDrop) {
        clearCampPriceWindow();
    }
    getOriginalFunctions().midDragDropInterfDtor(thisptr);
}

} // namespace hooks
