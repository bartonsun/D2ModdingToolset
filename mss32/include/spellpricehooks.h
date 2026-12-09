/*
 * Keep the native spell research/use lines and merge only the components
 * missing from each line instead of adding a second research block.
 */
#ifndef SPELLPRICEHOOKS_H
#define SPELLPRICEHOOKS_H

#include <initializer_list>
#include <vector>

namespace game {
struct CImage2Text;
struct CEncyclopediaPopup;
struct CEncParamBase;
struct CPhase;
struct CTextBoxInterf;
struct CDialogInterf;
struct CEncLayoutSpell;
struct CMqRect;
struct CMidgardID;
struct TStrategicSpell;
template <typename T>
struct CInterfaceT;
struct CInterfaceVftable;
using CInterface = CInterfaceT<CInterfaceVftable>;
struct Bank;
}

namespace hooks {

game::CEncyclopediaPopup* __fastcall encyclopediaPopupCtorHooked(
    game::CEncyclopediaPopup* thisptr,
    int /*%edx*/,
    game::CEncParamBase* encParam,
    game::CPhase* phase);

/** Refreshes a spell cost textbox while the retail popup populates lazily. */
void updateSpellPriceFromTextBox(game::CTextBoxInterf* textBox,
                                 const char* nativeValue);

/**
 * Merges the missing gold component into the native price line.  The
 * `compact`/`generatedLabel` arguments remain for source compatibility with
 * older callers; no additional research header is emitted.
 */
void setSpellBankPrice(game::CDialogInterf* dialog,
                       const game::Bank& bank,
                       std::initializer_list<const char*> controlNames,
                       bool compact = true,
                       const char* generatedLabel = nullptr);

/** Adds missing DBF resource components to native casting/use-cost field(s). */
void setSpellCastingGold(game::CDialogInterf* dialog,
                         const game::Bank& bank);

/** Hooks used by the retail spell-book layout (the popup has a different ABI). */
game::CEncLayoutSpell* __fastcall encLayoutSpellRetailCtorHooked(
    game::CEncLayoutSpell* thisptr,
    int /*%edx*/,
    game::CInterface* parent,
    const game::CMqRect* area);

void __fastcall encLayoutSpellRetailRenderHooked(
    void* thisptr,
    int /*%edx*/,
    int spellIndex);

struct HookInfo;

/**
 * Mage tower spell list: the usage price replaces the right-click hint of the
 * entry being built.  Called from the shared CImage2Text::setText hook; true
 * when it has set the text itself.
 */
bool tryUpdateMageSpellListImageText(game::CImage2Text* image, const char* text);

/** Hooks the mage tower list entry builder (verified retail images only). */
void addMageSpellListHooks(std::vector<HookInfo>& hooks);

} // namespace hooks

#endif // SPELLPRICEHOOKS_H
