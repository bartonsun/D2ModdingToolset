# Optional capital trees VI to IX

A mod can add up to four construction trees to the left side of the capital
screen. This is experimental. Use a separate game directory and new saves.
The changes to the dialog, graphics and game tables belong to the same mod
revision. Use matching data and DLLs on all clients.

## Opt in

1. For each page N (6, 7, 8 or 9), reserve a distinct free ID with TEXT
   `L_MSS_PAGEN` in LBuild.dbf. For example, `L_MSS_PAGE9` works even if
   the earlier extra pages are absent. Numeric category
   IDs can differ between mods. In GBuild.dbf use the corresponding CATEGORY,
   legal BRANCH and LEVEL values, a valid COST and the previous building's
   BUILD_ID in REQUIRED. Give each root the empty ID `G000000000`.
   Grant **each stage** to the intended lords in GBuiList.dbf.
2. In Interf.dlg leave `RAD_BUILDING_TYPE` and its five toggles alone. Add
   one ordinary `BTN_MSS_PAGEN` button per enabled page to
   `DLG_BUILD_STRUCTURE`, outside the radio group. Use available space
   clear of the preview, purchase button and the five original trees.
   Optional TXT_MSS_PAGEN boxes show the Roman numeral. MSS adds brackets
   when the page is selected. Use the native short format for literal
   captions, for example `TEXT TXT_MSS_PAGE8,696,497,734,517,\hC;\vC;,"VIII",""`.
   For a standard 800x600 layout use this guide. Always check controls in
   the actual mod for overlaps.

   | Page | Selector | Optional caption | Empire tree | Button bounds |
   | --- | --- | --- | --- | --- |
   | VI | BTN_MSS_PAGE6 | TXT_MSS_PAGE6 | DLG_H_PAGE6 | 696,456,734,496 |
   | VII | BTN_MSS_PAGE7 | TXT_MSS_PAGE7 | DLG_H_PAGE7 | 740,456,778,496 |
   | VIII | BTN_MSS_PAGE8 | TXT_MSS_PAGE8 | DLG_H_PAGE8 | 696,518,734,558 |
   | IX | BTN_MSS_PAGE9 | TXT_MSS_PAGE9 | DLG_H_PAGE9 | 740,518,778,558 |

   Use y=434..455 and y=497..517 for the top and bottom captions. The
   bottom row ends before the close button at y=560. For hover text, set
   the button's native help ID to a matching entry in Interf/TApp.dbf.
   Any four suitable Interf.ff sprites can supply the normal, highlighted,
   clicked and disabled button states.
3. Make a separate left-hand dialog per race and page, e.g. `DLG_H_PAGE6`
   and `DLG_H_PAGE7` for the Empire. Use the race prefix from a working
   stock dialog. Keep its frame dimensions and write native IMAGE and TEXT
   pairs using the same numbering convention as that mod. For example,
   `G000BB0201` uses `IMG_201` and `TXT_201`. Put matching building
   icons in Imgs/IconBld.ff. Give each dialog its own indexed background
   in Interf/Interf.ff, e.g. `DLG_H_PAGE6_MAIN`. Draw frames and chains
   on that background at the positions of the new nodes. The game draws
   the building images and captions in the corresponding controls.
4. Check that every chain on the background agrees with REQUIRED. Check
   prices, grants, scenario level limits and sibling exclusions in game.
   The layout does not change construction rules.

## Runtime

The native radio and five-entry model array retain their original size.
The selector builds a separate native model from the chosen category and
the current lord's grants. During the normal tree-selection callback it
temporarily borrows the fighter slot. The original model is restored as
soon as the callback returns. The new layout retains the extra model.
The native selection panel and `BTN_BUILD` handle purchases. The DLL does
not introduce an extra save field or a new network message.

Keep existing mods unchanged. The extra dialog name hook is gated on the
LBuild markers. A screen with no extra selectors needs no callback setup.
A race without a matching dialog or grants cannot use that extra tree.
On the verified Russobit client, two different upgrades on the same extra
page conflict only when both BRANCH and LEVEL match. This lets a player
buy consecutive stages. The hook checks the client version and the code
signature. Other builds retain the original conflict check and may block
later stages. No changes are required to mods with just the native trees.

## Example of inserting a stage

For an Empire chain on VII, use the category assigned to `L_MSS_PAGE7`
and the same BRANCH for all three rows. These IDs are examples. Use free
IDs in your mod.

| Building | LEVEL | REQUIRED |
| --- | --- | --- |
| G000BB0203 | 2 | G000000000 |
| G000BB0209 (new) | 3 | G000BB0203 |
| G000BB0204 | 4 | G000BB0209 |

Move the former endpoint to level 4, grant the inserted stage to each
eligible lord, and update the icons, captions and chain artwork. A scenario
with a level 3 cap will still block the endpoint.

## Checks

Run `tests\run-extrabuildingpages-test.cmd "<path to vcvarsall.bat>" "<output folder>"`
with an existing writable output folder. The standalone tests cover dialog
names, sparse page access and conflict rules without game data.

1. Start a new game with sufficient gold and a scenario allowing level 4.
   Check that later stages are blocked until their prerequisites are built.
2. Buy the root, check the bank and daily limit, then save and reload.
   Advance a day between purchases. Buy the middle and final stages.
   Return to the menu, reload and verify all three buildings.
3. Switch between extra and native trees. Try only IX, then a hot-seat
   lord without the grants. Check a race without a matching layout.
4. Repeat with an unmodified mod and verify the five original trees.
