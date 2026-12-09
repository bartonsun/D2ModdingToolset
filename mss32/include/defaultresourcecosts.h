/*
 * Seeds the optional resource part of prices stored in the game's DBF files.
 *
 * The mod deliberately only touches records whose price currently contains
 * gold and no other resource.  Existing custom prices are left untouched and
 * a backup is made before a table is changed.
 */
#ifndef DEFAULTRESOURCECOSTS_H
#define DEFAULTRESOURCECOSTS_H

#include "currency.h"
#include <filesystem>
#include <string>
#include <vector>

namespace hooks {

enum class ResourceCostKind
{
    Enroll,
    Revive,
    Heal,
    Training,
};

/**
 * Adds the default resource component to gold-only prices in Globals/*.DBF.
 *
 * This function is safe to call on every process attach.  Once a row has an
 * additional resource it is skipped, so subsequent calls are idempotent.
 * Errors are written to the normal mss32 log and do not prevent the game from
 * starting; the return value only reports whether the scan completed without a
 * malformed/missing table.
 */
bool seedDefaultResourceCosts(const std::filesystem::path& globalsPath);

/** Looks up the already-seeded live DBF price by its global identifier. */
bool lookupBuildingResourceCost(const std::string& buildingId, game::Bank& result);
bool lookupUnitResourceCost(const std::string& unitId,
                            ResourceCostKind kind,
                            game::Bank& result);
/** Looks up an enrolled unit cost when only the native gold amount is known. */
bool lookupUnitEnrollResourceCostByGold(int gold, game::Bank& result);
bool lookupSpellResourceCost(const std::string& spellId,
                             bool purchase,
                             game::Bank& result);
/** Looks up a spell research price for an exact lord/spell pair.
 *
 * The lookup is case-insensitive.  Passing an empty lord identifier selects
 * the first valid row for the spell for compatibility with callers that do
 * not have lord context; a non-empty lord never falls back to another lord.
 */
bool lookupSpellResearchResourceCost(const std::string& spellId,
                                     const std::string& lordId,
                                     game::Bank& result);
/** Upper-case ids of every spell present in the live Gspells table. */
std::vector<std::string> listSpellIds();
bool lookupCityResourceCost(const std::string& raceId, int tier, game::Bank& result);

} // namespace hooks

#endif // DEFAULTRESOURCECOSTS_H
