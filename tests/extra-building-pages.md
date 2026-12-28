# Optional capital building selectors

This experimental UI extension gives a mod two additional groups of building
buttons in `DLG_BUILD_STRUCTURE`. The five original tabs remain usable. A stock
dialog needs no changes. Without either selector the hook returns before looking
up a lord, assigning callbacks or changing the UI.

## Mod setup

1. Back up your dialog and create valid building definitions with the usual
   costs, dependencies and grants to the relevant lords. The selector cannot
   grant access to a building.
2. Reserve empty space in the root construction dialog, clear of all five
   trees, the unit preview and the purchase controls. Leave
   `RAD_BUILDING_TYPE` and its toggles unchanged.
3. Place ordinary `BUTTON` controls **outside** the radio group. Supply the
   images and coordinates for your layout. The following lines illustrate
   the names and use placeholder artwork.

```text
BUTTON BTN_MSS_PAGE6,702,452,740,492,P6_N,P6_H,P6_C,P6_D,"",0,0
BUTTON BTN_MSS_PAGE7,743,452,781,492,P7_N,P7_H,P7_C,P7_D,"",0,0
BUTTON BTN_MSS_6_1AF0,702,501,740,541,B6_N,B6_H,B6_C,B6_D,"",0,0
BUTTON BTN_MSS_7_1AF1,702,501,740,541,B7_N,B7_H,B7_C,B7_D,"",0,0
```

Use one or both selectors. The suffix in `BTN_MSS_6_1AF0` is the building type
index in hexadecimal (one to four digits, 1 to FFFF). It must resolve to one
existing building in the current lord's build list. Avoid aliases such as
`A` and `000A` on the same page. A conflicting suffix or duplicate entry is
skipped. A selector with no usable entries is disabled. Use unique control
names and leave the hotkey field at zero.

Click a selector to open or collapse its group. Only one extra group can be
open. Picking a building updates the existing information panel. Closing the
group restores the previous selection unless the player has already picked
another building in a native tree. The original `BTN_BUILD` handles purchases.
There are no changes to the daily limit, native branch enum, DBF schema,
network messages or save format. These buttons do not draw automatic tree
connections or create new building types.

## Checks

Run `tests\run-extrabuildingpages-test.cmd "<path to vcvarsall.bat>" "<output folder>"`
with an existing writable output folder. This tests the name parser, lord
filter, aliases, conflicting IDs and restoration of the former selection.
The test has no dependency on game files.

Before enabling this in a release, check in game with a disposable save.

- Open a stock capital and build through the normal five tabs.
- Open a modded capital. Verify the selectors on first open, switch pages,
  collapse and reopen. Check a lord with no matching grants.
- Select an extra building. Check the description, cost, disabled purchase
  when prerequisites or funds are missing, and the actual ID purchased.
  Verify the daily limit and reload the save.
- Pick a native building while an extra group is open. Collapsing the
  group should keep the native selection.
- Reopen the screen and switch hot-seat players. Verify that buttons from
  the previous lord are unavailable.
