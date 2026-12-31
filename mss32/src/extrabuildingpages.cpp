#include "extrabuildingpages.h"
#include "buildstructinterf.h"
#include "buildingtype.h"
#include "button.h"
#include "custombuildingcategories.h"
#include "dialoginterf.h"
#include "game.h"
#include "gameutils.h"
#include "interfaceutils.h"
#include "lordtype.h"
#include "midclient.h"
#include "midgard.h"
#include "middatacache.h"
#include "midplayer.h"
#include "phase.h"
#include "textboxinterf.h"

#include "autodialog.h"
#include "buildingbranch.h"
#include "dialogdescriptor.h"
#include "hooks.h"
#include "mempool.h"
#include "phasegame.h"
#include "radiobuttoninterf.h"
#include "togglebutton.h"
#include <iterator>
#include <set>
#include <spdlog/spdlog.h>
#include <utility>

namespace hooks::extraBuildingPages {

CreateName originalName{};

namespace {

std::set<std::string> treeDialogs;

// CBuildStructInterf owns the five models through this list. The selected
// layout borrows a model until it is replaced. Never append a sixth element.
struct Models
{
    const void* vftable;
    game::Vector<game::SmartPtr<game::CBuildingBranch>>* data;
};

using Model = game::SmartPtr<game::CBuildingBranch>;

void release(Model& model)
{
    if (model.data) {
        game::SmartPointerApi::get().createOrFree(reinterpret_cast<game::SmartPointer*>(&model),
                                                  nullptr);
        model = {};
    }
}

Model* fighterSlot(game::CBuildStructInterf* owner)
{
    const auto models = static_cast<Models*>(owner->data->unknown20);
    if (!models || !models->data || !models->data->bgn || models->data->size() != 5) {
        return nullptr;
    }
    for (auto it = models->data->bgn; it != models->data->end; ++it) {
        const auto branch = it->data;
        if (branch && branch->vftable == game::CBuildingBranchApi::vftable() && branch->data
            && branch->data->branchNumber == game::BuildingBranchNumber::Fighter) {
            return it;
        }
    }
    return nullptr;
}

// One construction screen is active on the UI thread.
struct Screen
{
    game::CBuildStructInterf* owner{};
    game::CDialogInterf* dialog{};
    game::CMidgardID lord{};
    const char* marker{};
    const void* callback{};
    std::set<int> grants;
    Model tree{};
    int treePage{};
    bool switching{};
    bool nativeSelected{};
    game::CBuildingBranch* requested{};
};

thread_local Screen screen;

game::CPhase* currentPhase()
{
    using namespace game;
    const auto midgard = CMidgardApi::get().instance();
    const auto client = midgard && midgard->data ? midgard->data->client : nullptr;
    return client && client->data ? client->data->phase : nullptr;
}

const game::TLordType* currentLord()
{
    using namespace game;
    const auto phase = currentPhase();
    if (!phase || !phase->data) {
        return nullptr;
    }

    const auto& api = CPhaseApi::get();
    const auto id = api.getCurrentPlayerId(phase);
    const auto objects = api.getDataCache(phase);
    const auto player = id && objects ? getPlayer(objects, id) : nullptr;
    return player ? gameFunctions().getLordByPlayer(player) : nullptr;
}

std::set<int> grantedPages(const game::TLordType* lord)
{
    std::set<int> result;
    if (!lord || !lord->data || !lord->data->buildList) {
        return result;
    }
    const auto& api = game::CMidgardIDApi::get();
    for (const auto& id : lord->data->buildList->data) {
        if (api.getType(&id) != game::IdType::Building) {
            continue;
        }
        const auto building = getBuilding(&id);
        if (building && building->data
            && building->vftable == game::TBuildingUnitUpgTypeApi::vftable()) {
            if (const int page = extraBuildingPage(building->data->category.id)) {
                result.insert(page);
            }
        }
    }
    return result;
}

void highlightPage(int page, bool selected)
{
    const auto spec = pageSpec(page);
    if (!spec) {
        return;
    }
    const char* name = spec->caption;
    if (!hasControl(screen.dialog, name)) {
        return;
    }
    const auto text = game::CDialogInterfApi::get().findTextBox(screen.dialog, name);
    if (text && text->data) {
        game::CTextBoxInterfApi::get().setString(text, selected ? spec->selected : spec->label);
    }
}

// Only release the old model after the native callback has replaced its child.
void clearTree()
{
    highlightPage(screen.treePage, false);
    screen.treePage = 0;
    screen.nativeSelected = false;
    release(screen.tree);
}

// New pages borrow the fighter slot only for the synchronous call to the
// game's tab callback. The child keeps a non-owning pointer, so its backing
// model lives until the next layout has finished replacing that child.
struct SlotGuard
{
    Model& slot;
    Model& replacement;
    SlotGuard(Model& current, Model& next) : slot(current), replacement(next)
    {
        std::swap(slot, replacement);
    }
    ~SlotGuard() { std::swap(slot, replacement); }
};

bool canOpen(const Model* slot, int page)
{
    return slot && treeAvailable(static_cast<int>(slot->data->data->raceCategory.id), page,
                                 screen.grants, treeDialogs);
}

void showTree(game::CBuildStructInterf* owner, int page)
{
    using namespace game;
    const auto& dialogs = CDialogInterfApi::get();
    auto radio = dialogs.findRadioButton(owner->dialog, "RAD_BUILDING_TYPE");
    auto slot = fighterSlot(owner);
    if (!slot || !radio || !radio->data || !radio->data->enabled
        || !radio->data->buttons.bgn || radio->data->buttons.size() != 5 || screen.switching) {
        return;
    }
    const auto callback = radio->data->onButtonPressed.data;
    if (!callback || !callback->vftable || !callback->vftable->runCallback) {
        return;
    }
    const int previous = radio->data->selectedButton;
    if (previous < 0 || previous >= 5) {
        return;
    }
    const int oldPage = screen.treePage;
    const auto prior = radio->data->buttons.bgn[previous].first;
    if (oldPage == page) {
        if (prior && prior->data) {
            CToggleButtonApi::get().setChecked(prior, true);
        }
        screen.switching = true;
        callback->vftable->runCallback(callback, previous);
        screen.switching = false;
        clearTree();
        return;
    }

    const auto phase = currentPhase();
    if (!phase || !phase->data || !canOpen(slot, page)) {
        return;
    }
    auto phaseGame = reinterpret_cast<CPhaseGame*>(reinterpret_cast<char*>(phase)
                                                  - offsetof(CPhaseGame, phase));
    auto key = static_cast<BuildingBranchNumber>(page);
    auto raw = static_cast<CBuildingBranch*>(Memory::get().allocate(sizeof(CBuildingBranch)));
    if (!raw) {
        return;
    }
    buildingBranchCtorHooked(raw, 0, phaseGame, &key);
    Model next{};
    SmartPointerApi::get().createOrFree(reinterpret_cast<SmartPointer*>(&next), raw);
    const auto name = treeName(static_cast<int>(raw->data->raceCategory.id), page);
    if (!raw->data->map.length || !treeDialogs.count(name)) {
        release(next);
        spdlog::warn("Capital tree {} is empty or unavailable for this lord", name);
        return;
    }
    StringApi::get().initFromString(&raw->data->branchDialogName, name.c_str());
    spdlog::info("Capital tree {}: {} buildings", name, raw->data->map.length);
    screen.switching = true;
    screen.requested = raw;
    screen.treePage = page;
    {
        SlotGuard temporary(*slot, next);
        callback->vftable->runCallback(callback, static_cast<int>(BuildingBranchNumber::Fighter));
    }
    screen.requested = nullptr;
    screen.switching = false;
    release(screen.tree);
    screen.tree = next;
    if (oldPage) {
        highlightPage(oldPage, false);
    }
    if (prior && prior->data) {
        CToggleButtonApi::get().setChecked(prior, false);
    }
    highlightPage(page, true);
}

template <int Number>
void __fastcall togglePage(game::CBuildStructInterf* owner, int)
{
    if (!screen.callback || screen.owner != owner || owner->dialog != screen.dialog || !owner->data
        || screen.switching) {
        return;
    }
    const auto lord = currentLord();
    if (lord && lord->data && lord->data->buildList && lord->id == screen.lord) {
        showTree(owner, Number);
    }
}

bool sameScreen(game::CBuildStructInterf* owner)
{
    // A freshly opened screen can reuse the previous screen's addresses.
    if (screen.owner != owner || screen.dialog != owner->dialog || !screen.callback
        || !hasControl(owner->dialog, screen.marker)) {
        return false;
    }
    const auto button = game::CDialogInterfApi::get().findButton(owner->dialog, screen.marker);
    return button && button->buttonData
        && button->buttonData->onClickedFunctor.data == screen.callback;
}

void initialize(game::CBuildStructInterf* owner)
{
    release(screen.tree);
    screen = {};
    screen.owner = owner;
    screen.dialog = owner->dialog;
    const auto& api = game::CDialogInterfApi::get();
    static constexpr decltype(&togglePage<6>) callbacks[] = {
        togglePage<6>, togglePage<7>, togglePage<8>, togglePage<9>};
    static_assert(std::size(callbacks) == std::size(specs));
    for (std::size_t i = 0; i < std::size(specs); ++i) {
        const auto name = specs[i].button;
        if (!hasControl(screen.dialog, name)) {
            continue;
        }
        const auto button = api.findButton(screen.dialog, name);
        if (button && button->buttonData) {
            setButtonCallback(button, reinterpret_cast<void*>(callbacks[i]), owner);
            if (!screen.callback) {
                screen.marker = name;
                screen.callback = button->buttonData->onClickedFunctor.data;
            }
        }
    }
}

} // namespace

void registerDialogs(game::CAutoDialog* dialogs)
{
    if (!dialogs || !dialogs->data) {
        return;
    }
    std::set<std::string> names;
    bool construction = false;
    auto& definitions = dialogs->data->dialogs;
    for (auto it = definitions.begin(); it != definitions.end(); ++it) {
        const auto id = dialogId(it->first);
        if (id == "DLG_BUILD_STRUCTURE") {
            construction = true;
        } else if (it->second && isTreeDialog(id)) {
            names.emplace(id);
        }
    }
    if (construction) {
        treeDialogs = std::move(names);
    }
}

char* __fastcall createName(game::CBuildingBranch* branch, int)
{
    if (branch && (branch == screen.requested || branch == screen.tree.data)) {
        return branch->data->branchDialogName.string;
    }
    if (screen.treePage && !screen.switching) {
        screen.nativeSelected = true;
    }
    return originalName(branch);
}

void update(game::CBuildStructInterf* owner)
{
    if (!originalName || screen.switching || !owner || !owner->data || !owner->dialog
        || !owner->dialog->data) {
        return;
    }
    const auto dialog = owner->dialog;
    const auto lord = currentLord();
    const bool validLord = lord && lord->data && lord->data->buildList;
    if (!sameScreen(owner)) {
        initialize(owner);
        if (!screen.callback) {
            return;
        }
    } else {
        if (screen.nativeSelected) {
            clearTree();
        }
        if (validLord && lord->id == screen.lord) {
            return;
        }
        // On a hot-seat handoff, replace the previous lord's tree before releasing it.
        if (screen.treePage && validLord) {
            showTree(owner, screen.treePage);
            if (screen.treePage) {
                return; // Radio temporarily unavailable. Retry on the next update.
            }
        }
    }

    screen.lord = validLord ? lord->id : game::CMidgardID{};
    screen.grants = grantedPages(lord);
    const auto slot = fighterSlot(owner);
    const auto& api = game::CDialogInterfApi::get();
    for (const auto& spec : specs) {
        if (!hasControl(dialog, spec.button)) {
            continue;
        }
        const auto button = api.findButton(dialog, spec.button);
        if (button && button->buttonData) {
            button->vftable->setEnabled(button, canOpen(slot, spec.number));
        }
    }
}

} // namespace hooks::extraBuildingPages
