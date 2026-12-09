#ifndef BUILDSTRUCTINTERFHOOKS_H
#define BUILDSTRUCTINTERFHOOKS_H

#include <string>
#include <cstdint>

namespace game {
struct CBuildStructInterf;
struct CDialogInterf;
struct CTextBoxInterf;
struct CImage2Text;
struct Bank;
struct CPhaseGame;
struct CMidgardID;
struct IMidgardObjectMap;
struct TBuildingType;
}

namespace hooks {

void __fastcall buildStructInterfUpdateBuildingInfoHooked(game::CBuildStructInterf* thisptr,
                                                          int /*%edx*/);

void __stdcall buildStructInterfUpdateBuildingPopupHooked(
    const game::IMidgardObjectMap* objectMap,
    const game::CMidgardID* playerId,
    const game::TBuildingType* building,
    game::CDialogInterf* dialog);

/** Applies non-gold building resources to the native upgrade confirmation. */
void updateBuildingConfirmationFromTextBox(game::CTextBoxInterf* textBox,
                                            const char* nativeValue);

/** Adds the cached city upgrade resources to the message-box image text. */
void __fastcall cityUpgradeImageTextSetHooked(game::CImage2Text* thisptr,
                                              int /*edx*/,
                                              const char* value);

/** Remembers the selected city's next-tier Bank cost for its confirmation box. */
void rememberCityUpgradeCost(game::CPhaseGame* phaseGame,
                             const game::CMidgardID* cityId);

/** Refreshes a city upgrade message after the native dialog has been shown. */
void applyCityUpgradeConfirmationToDialog(game::CDialogInterf* dialog);

/**
 * Patches a city-upgrade message before CMidgardMsgBox builds its transient
 * controls.  This covers clients where the message textbox is detached from
 * the normal dialog tree and therefore never reaches the regular setter hook.
 */
bool patchCityUpgradeMessage(const char* nativeValue, std::string& patchedValue);

/** Patches a normal construction confirmation before its message box is built. */
bool patchBuildingConfirmationMessage(const char* nativeValue, std::string& patchedValue);

/**
 * Native city-upgrade price calculator detour.  The game returns the exact
 * Bank which is subsequently checked and charged; callers must install the
 * original through cityUpgradeCostCalculatorOriginalSlot().
 */
game::Bank* __stdcall cityUpgradeCostCalculatorHooked(
    game::Bank* result,
    const game::IMidgardObjectMap* objectMap,
    const game::CMidgardID* firstId,
    const game::CMidgardID* secondId);

/** Detour slot for the native city-upgrade Bank calculator. */
void** cityUpgradeCostCalculatorOriginalSlot();

/** Returns true only for the native city-upgrade call site. */
bool isCityUpgradeCostCalculatorCallSite(std::uintptr_t returnAddress);

} // namespace hooks

#endif // BUILDSTRUCTINTERFHOOKS_H
