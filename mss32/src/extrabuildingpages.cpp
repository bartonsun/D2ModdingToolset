#include "extrabuildingpages.h"
#include "buildstructinterf.h"
#include "buildingtype.h"
#include "button.h"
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

namespace hooks::extraBuildingPages {
namespace {

// One construction screen is active on the UI thread. Keep the names even when
// hideControl removes a widget. A subsequent showControl can create a new button.
struct Screen
{
    game::CBuildStructInterf* owner{};
    game::CDialogInterf* dialog{};
    game::CMidgardID lord{};
    std::vector<std::string> controls;
    std::string marker;
    const void* callback{};
    bool ready{};
    std::vector<Page> pages;
    Selection selection;
    int openPage{};
    std::map<game::CButtonInterf*, int> visible;
};

thread_local Screen screen;

const game::TLordType* currentLord()
{
    using namespace game;
    const auto midgard = CMidgardApi::get().instance();
    const auto client = midgard && midgard->data ? midgard->data->client : nullptr;
    const auto phase = client && client->data ? client->data->phase : nullptr;
    if (!phase || !phase->data) {
        return nullptr;
    }

    const auto& api = CPhaseApi::get();
    const auto id = api.getCurrentPlayerId(phase);
    const auto objects = api.getDataCache(phase);
    const auto player = id && objects ? getPlayer(objects, id) : nullptr;
    return player ? gameFunctions().getLordByPlayer(player) : nullptr;
}

std::vector<Building> allowedBuildings(const game::TLordType* lord)
{
    std::vector<Building> result;
    if (lord && lord->data && lord->data->buildList) {
        const auto& api = game::CMidgardIDApi::get();
        for (const auto& id : lord->data->buildList->data) {
            if (api.getType(&id) == game::IdType::Building && getBuilding(&id)) {
                result.push_back({api.getTypeIndex(&id), id.value});
            }
        }
    }
    return result;
}

void __fastcall selectBuilding(game::CButtonInterf* button, int)
{
    const auto it = screen.visible.find(button);
    if (it == screen.visible.end() || !button->vftable->isEnabled(button)) {
        return;
    }

    const auto lord = currentLord();
    const game::CMidgardID id{it->second};
    if (!lord || !lord->data || !lord->data->buildList || lord->id != screen.lord
        || !lordHasBuilding(&lord->id, &id) || !getBuilding(&id)) {
        return;
    }

    // Select only. The native screen still owns BTN_BUILD, cost, turn,
    // prerequisites, construction requests and the resulting notifications.
    const auto owner = screen.owner;
    if (owner && owner->dialog == screen.dialog && owner->data) {
        screen.selection.choose(owner->data->buildingId.value, id.value);
        owner->data->buildingId = id;
        game::CBuildStructInterfApi::get().updateBuildingInfo(owner);
    }
}

bool hide(const std::string& name)
{
    const auto& api = game::CDialogInterfApi::get();
    if (api.hideControl(screen.dialog, name.c_str())) {
        return true;
    }
    const auto button = api.findButton(screen.dialog, name.c_str());
    if (button && button->buttonData) {
        button->vftable->setEnabled(button, false);
    }
    return false;
}

void closePage()
{
    // The game can remove a control when hiding it. Never reuse its address.
    for (const auto& page : screen.pages) {
        if (page.number == screen.openPage) {
            for (const auto& entry : page.entries) {
                if (!hide(entry.name)) {
                    screen.ready = false;
                }
            }
        }
    }
    screen.visible.clear();
    screen.openPage = 0;
}

template <int Number>
void __fastcall togglePage(game::CBuildStructInterf* owner, int)
{
    if (!screen.ready || screen.owner != owner || owner->dialog != screen.dialog || !owner->data) {
        return;
    }
    const auto lord = currentLord();
    if (!lord || lord->id != screen.lord) {
        return;
    }

    const bool collapse = screen.openPage == Number;
    closePage();
    if (const auto restore = screen.selection.close(owner->data->buildingId.value)) {
        owner->data->buildingId = game::CMidgardID{*restore};
        game::CBuildStructInterfApi::get().updateBuildingInfo(owner);
    }
    if (collapse || !screen.ready || screen.owner != owner || owner->dialog != screen.dialog) {
        return;
    }

    const auto dialog = screen.dialog;
    const auto& api = game::CDialogInterfApi::get();
    for (const auto& page : screen.pages) {
        if (page.number != Number) {
            continue;
        }
        screen.openPage = Number;
        for (const auto& entry : page.entries) {
            const auto name = entry.name.c_str();
            if (!api.showControl(dialog, dialog->data->dialogName, name)) {
                continue;
            }
            const auto button = api.findButton(dialog, name);
            if (button && button->buttonData) {
                setButtonCallback(button, reinterpret_cast<void*>(selectBuilding), button);
                screen.visible.emplace(button, entry.id);
            }
        }
    }
}

bool sameScreen(game::CBuildStructInterf* owner)
{
    // A freshly opened screen can reuse the previous screen's addresses.
    if (screen.owner != owner || screen.dialog != owner->dialog || !screen.callback
        || !hasControl(owner->dialog, screen.marker.c_str())) {
        return false;
    }
    const auto button = game::CDialogInterfApi::get().findButton(owner->dialog, screen.marker.c_str());
    return button && button->buttonData
        && button->buttonData->onClickedFunctor.data == screen.callback;
}

void initialize(game::CBuildStructInterf* owner)
{
    screen = {};
    screen.owner = owner;
    screen.dialog = owner->dialog;
    const auto& api = game::CDialogInterfApi::get();
    auto& controls = screen.dialog->data->childControls;
    for (auto it = controls.begin(); it != controls.end(); ++it) {
        const auto name = it->first;
        const auto control = parseControl(name);
        if (!control) {
            continue;
        }
        const auto button = api.findButton(screen.dialog, name);
        if (!button || !button->buttonData) {
            continue;
        }
        screen.controls.emplace_back(name);
        if (!control->index) {
            const auto callback = control->page == 6 ? togglePage<6> : togglePage<7>;
            setButtonCallback(button, reinterpret_cast<void*>(callback), owner);
            screen.marker = name;
            screen.callback = button->buttonData->onClickedFunctor.data;
        }
    }

    screen.ready = screen.callback != nullptr;
    // Hide only after enumeration. Always keep both selectors present so a
    // hot-seat lord change can re-enable them and recover the original names.
    for (const auto& name : screen.controls) {
        if (parseControl(name)->index && !hide(name)) {
            screen.ready = false;
        }
    }
}

} // namespace

void update(game::CBuildStructInterf* owner)
{
    const auto dialog = owner->dialog;
    // Look up only existing controls. Stock dialogs have neither selector.
    if (!hasControl(dialog, "BTN_MSS_PAGE6") && !hasControl(dialog, "BTN_MSS_PAGE7")) {
        return;
    }

    const auto lord = currentLord();
    if (!sameScreen(owner)) {
        initialize(owner);
    } else if (lord && lord->data && lord->data->buildList && lord->id == screen.lord) {
        screen.selection.observe(owner->data->buildingId.value);
        return;
    } else {
        closePage();
        screen.selection = {};
    }

    screen.lord = lord && lord->data && lord->data->buildList ? lord->id : game::CMidgardID{};
    screen.pages = selectPages(screen.controls, allowedBuildings(lord));
    for (const auto& name : screen.controls) {
        if (parseControl(name)->index) {
            continue;
        }
        const auto button = game::CDialogInterfApi::get().findButton(dialog, name.c_str());
        if (button && button->buttonData) {
            const bool available = std::any_of(screen.pages.begin(), screen.pages.end(),
                                               [&](const Page& page) { return page.button == name; });
            button->vftable->setEnabled(button, screen.ready && available);
        }
    }
}

} // namespace hooks::extraBuildingPages
