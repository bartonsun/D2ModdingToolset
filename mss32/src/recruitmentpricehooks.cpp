#include "recruitmentpricehooks.h"

#include "game.h"
#include "hooks.h"
#include "defaultresourcecosts.h"
#include "midgardid.h"
#include "pricedisplayhooks.h"
#include "recruitmentpricetext.h"
#include "unitutils.h"
#include "ussoldier.h"
#include "ussoldierimpl.h"
#include "usunitimpl.h"
#include "usstackleader.h"
#include "version.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <intrin.h>
#include <string>

#include <spdlog/spdlog.h>

namespace hooks {

namespace {

constexpr std::uintptr_t kSelectedUnitRenderer = 0x00498e76;
constexpr std::uintptr_t kSelectedEntryResolver = 0x00499626;
constexpr std::uintptr_t kRecruitmentPriceText = 0x00499088;
constexpr std::uintptr_t kLeaderCast = 0x0040a7c3;

constexpr std::uintptr_t kSelectedPriceReturn = 0x0049905b;
constexpr std::uintptr_t kDetailPriceReturn = 0x004990f2;
constexpr std::uintptr_t kLeaderDiscountReturn = 0x00498f44;

using SelectedUnitOriginal = void(__thiscall*)(void* thisptr,
                                                const void* arg1,
                                                const void* arg2);
using PriceTextOriginal = void(__stdcall*)(void* dialog, const char* text);
using LeaderCastOriginal = game::IUsStackLeader*(__stdcall*)(const game::IUsUnit* unit);
using ResolveSelectedEntry = void*(__stdcall*)(const void* arg1);
using SelectedEntryId = const game::CMidgardID*(__thiscall*)(void* globalUnitExt);

SelectedUnitOriginal g_selectedUnitOriginal{};
PriceTextOriginal g_priceTextOriginal{};
LeaderCastOriginal g_leaderCastOriginal{};

struct ActiveRecruitment
{
    game::CMidgardID unitId{};
    game::Bank cost{};
    bool valid = false;
    bool captureLeaderDiscount = false;
};

thread_local ActiveRecruitment g_activeRecruitment;

bool isSupportedNativeClient()
{
    if (!executableIsGame())
        return false;

    const auto version = gameVersion();
    const bool supported = version == GameVersion::Akella || version == GameVersion::Russobit;
    return supported;
}

bool selectedUnitId(const void* arg1, game::CMidgardID& result)
{
    if (!arg1)
        return false;

    __try {
        const auto resolve = reinterpret_cast<ResolveSelectedEntry>(kSelectedEntryResolver);
        auto* entry = resolve(arg1);
        if (!entry)
            return false;

        auto** vftable = *reinterpret_cast<void***>(entry);
        if (!vftable || !vftable[1])
            return false;
        const auto id = reinterpret_cast<SelectedEntryId>(vftable[1])(entry);
        if (!id)
            return false;
        result = *id;
        return result != game::invalidId && result != game::emptyId;
    } __except (1) {
        return false;
    }
}

bool readSelectedEnrollCost(const game::CMidgardID& id, game::Bank& result)
{
    auto* impl = getUnitImpl(&id);
    if (!impl)
        return false;
    auto* soldier = game::gameFunctions().castUnitImplToSoldier(impl);
    if (!soldier)
        return false;

    game::Bank dbfCost{};
    const auto unitId = idToString(&id, true);
    if (lookupUnitResourceCost(unitId, ResourceCostKind::Enroll, dbfCost)) {
        result = dbfCost;
        if (auto* soldierImpl = getSoldierImpl(impl); soldierImpl
            && soldierImpl->data) {
            soldierImpl->data->enrollCost = dbfCost;
        }
        return true;
    }

    if (!soldier->vftable || !soldier->vftable->getEnrollCost)
        return false;
    const auto* nativeCost = soldier->vftable->getEnrollCost(soldier);
    if (!nativeCost)
        return false;
    result = *nativeCost;
    return true;
}

void clearActiveRecruitment()
{
    g_activeRecruitment.valid = false;
    g_activeRecruitment.captureLeaderDiscount = false;
}

void prepareActiveRecruitment(const void* arg1)
{
    clearActiveRecruitment();

    game::CMidgardID id{};
    game::Bank cost{};
    if (!selectedUnitId(arg1, id) || !readSelectedEnrollCost(id, cost))
        return;

    g_activeRecruitment.unitId = id;
    g_activeRecruitment.cost = cost;
    g_activeRecruitment.valid = true;
    g_activeRecruitment.captureLeaderDiscount = true;
}

void applyLeaderDiscount(int lowerCostPercent)
{
    if (!g_activeRecruitment.valid)
        return;

    const auto percent = std::clamp(lowerCostPercent, 0, 100);
    const auto keptPercent = 100 - percent;
    const auto discounted = static_cast<long long>(g_activeRecruitment.cost.gold)
                            * keptPercent / 100;
    g_activeRecruitment.cost.gold = static_cast<std::int16_t>(
        std::clamp<long long>(discounted, -32768, 32767));
}

std::string recruitmentPrice(const game::Bank& cost)
{
    game::Bank gold{};
    gold.gold = cost.gold;
    auto price = formatBankPrice(gold);
    auto extra = formatBankPriceWithoutGold(cost);
    for (std::size_t position = 0; position < extra.size();) {
        if (extra[position] != '\r' && extra[position] != '\n') {
            ++position;
            continue;
        }
        const auto start = position;
        while (position < extra.size()
               && (extra[position] == '\r' || extra[position] == '\n')) {
            ++position;
        }
        extra.replace(start, position - start, " \xE8 ");
        position = start + 3;
    }
    if (!extra.empty()) {
        if (!price.empty())
            price += std::string{" \xE8 "};
        price += extra;
    }
    return price;
}

} // namespace

bool getActiveRecruitmentCost(game::Bank& result)
{
    if (!g_activeRecruitment.valid)
        return false;
    result = g_activeRecruitment.cost;
    return true;
}

bool formatActiveRecruitmentPriceText(const char* nativeText, std::string& result)
{
    if (!nativeText || !*nativeText || !g_activeRecruitment.valid)
        return false;

    const auto price = recruitmentPrice(g_activeRecruitment.cost);
    if (price.empty())
        return false;

    if (RecruitmentPriceText::replaceHireSentence(nativeText, price, result)
        || RecruitmentPriceText::replaceDetailPrice(nativeText, price, result)) {
        return true;
    }

    auto extra = formatBankPriceWithoutGold(g_activeRecruitment.cost);
    if (extra.empty())
        return false;
    for (auto& c : extra) {
        if (c == '\r' || c == '\n')
            c = ' ';
    }
    result = nativeText;
    while (!result.empty() && (result.back() == '\n' || result.back() == '\r'))
        result.pop_back();
    if (!result.empty())
        result += " ";
    result += "\xE8 " + extra;
    return true;
}

game::IUsStackLeader* __stdcall recruitmentLeaderCastHookedImpl(const game::IUsUnit* unit)
{
    auto* result = g_leaderCastOriginal ? g_leaderCastOriginal(unit) : nullptr;
    const auto returnAddress = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    if (returnAddress != kLeaderDiscountReturn || !g_activeRecruitment.valid
        || !g_activeRecruitment.captureLeaderDiscount || !result)
        return result;

    __try {
        if (result->vftable && result->vftable->getLowerCost)
            applyLeaderDiscount(result->vftable->getLowerCost(result));
    } __except (1) {
    }
    return result;
}

void __fastcall recruitmentSelectedUnitHooked(void* thisptr,
                                              int /*edx*/,
                                              const void* arg1,
                                              const void* arg2)
{
    prepareActiveRecruitment(arg1);

    if (g_selectedUnitOriginal)
        g_selectedUnitOriginal(thisptr, arg1, arg2);

    g_activeRecruitment.captureLeaderDiscount = false;
}

void __stdcall recruitmentPriceTextHooked(void* dialog, const char* nativeText)
{
    if (!g_priceTextOriginal)
        return;

    const auto returnAddress = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const bool recruitmentCaller = returnAddress == kSelectedPriceReturn
                                   || returnAddress == kDetailPriceReturn;
    if (!recruitmentCaller) {
        g_priceTextOriginal(dialog, nativeText);
        return;
    }

    std::string replacement;
    if (formatActiveRecruitmentPriceText(nativeText, replacement)
        && replacement != (nativeText ? nativeText : "")) {
        g_priceTextOriginal(dialog, replacement.c_str());
    } else {
        g_priceTextOriginal(dialog, nativeText);
    }
}

void addRecruitmentPriceHooks(Hooks& hooks)
{
    if (!isSupportedNativeClient()) {
        spdlog::debug("recruitment price hooks skipped for game version {}",
                      static_cast<int>(gameVersion()));
        return;
    }

    hooks.emplace_back(HookInfo{reinterpret_cast<void*>(kSelectedUnitRenderer),
                                recruitmentSelectedUnitHooked,
                                reinterpret_cast<void**>(&g_selectedUnitOriginal)});
    hooks.emplace_back(HookInfo{reinterpret_cast<void*>(kLeaderCast),
                                recruitmentLeaderCastHookedImpl,
                                reinterpret_cast<void**>(&g_leaderCastOriginal)});
    hooks.emplace_back(HookInfo{reinterpret_cast<void*>(kRecruitmentPriceText),
                                recruitmentPriceTextHooked,
                                reinterpret_cast<void**>(&g_priceTextOriginal)});
}

} // namespace hooks
