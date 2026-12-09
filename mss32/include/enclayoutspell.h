/*
 * This file is part of the modding toolset for Disciples 2.
 * (https://github.com/VladimirMakeev/D2ModdingToolset)
 * Copyright (C) 2021 Vladimir Makeev.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef ENCLAYOUTSPELL_H
#define ENCLAYOUTSPELL_H

namespace game {

struct CEncLayoutSpell;
struct IMidgardObjectMap;
struct CMidgardID;
struct CEncParamBase;
struct CMqRect;
struct CDialogInterf;
struct TStrategicSpell;

template <typename T>
struct CInterfaceT;
struct CInterfaceVftable;
using CInterface = CInterfaceT<CInterfaceVftable>;

namespace CEncLayoutSpellApi {

struct Api
{
    /** Retail spell-book layout constructor (the game uses a separate ABI). */
    using RetailConstructor = CEncLayoutSpell*(__thiscall*)(CEncLayoutSpell* thisptr,
                                                            CInterface* parent,
                                                            const CMqRect* area);
    RetailConstructor retailConstructor;

    /** Retail spell-book renderer; the stack argument is the selected entry index. */
    using RetailRender = void(__thiscall*)(void* thisptr,
                                           int spellIndex);
    RetailRender retailRender;

    using Constructor = CEncLayoutSpell*(__thiscall*)(CEncLayoutSpell* thisptr,
                                                      IMidgardObjectMap* objectMap,
                                                      CInterface* interf,
                                                      void* a2,
                                                      CMidgardID* spellId,
                                                      CEncParamBase* encParam,
                                                      const CMidgardID* playerId);
    Constructor constructor;
};

Api& get();

} // namespace CEncLayoutSpellApi

} // namespace game

#endif // ENCLAYOUTSPELL_H
