#ifndef RECRUITMENTPRICEHOOKS_H
#define RECRUITMENTPRICEHOOKS_H

#include "currency.h"
#include "hooks.h"

#include <string>

namespace hooks {

/**
 * Returns the Bank captured from the native selected-mercenary renderer.
 *
 * The value comes from IUsSoldier::getEnrollCost for the selected unit.  The
 * gold member is adjusted only when the native leader discount call for this
 * renderer has been observed; mana members are never inferred from gold.
 */
bool getActiveRecruitmentCost(game::Bank& result);

/**
 * Rewrites a native recruitment sentence/detail field with the live Bank.
 * Returns false when no selected-unit Bank is active or the supplied text is
 * not one of the known recruitment price forms.
 */
bool formatActiveRecruitmentPriceText(const char* nativeText, std::string& result);

/** Hooks the native selected-unit and price text paths for the current game. */
void addRecruitmentPriceHooks(Hooks& hooks);

} // namespace hooks

#endif // RECRUITMENTPRICEHOOKS_H
