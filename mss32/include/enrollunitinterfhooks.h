/*
 * This file is part of the modding toolset for Disciples 2.
 * (https://github.com/VladimirMakeev/D2ModdingToolset)
 * Copyright (C) 2026 Alexey Voskresensky.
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

#ifndef ENROLLUNITINTERF_HOOKS_H
#define ENROLLUNITINTERF_HOOKS_H

#include "idlist.h"
#include "idvector.h"
#include "d2vector.h"

namespace game {

struct Bank;
struct CEnrollUnitInterf;
struct CTextBoxInterf;
struct CImage2Text;
struct CDialogInterf;

} // namespace game

namespace hooks {

game::CEnrollUnitInterf* __fastcall enrollUnitInterfCtorHooked(game::CEnrollUnitInterf* thisptr,
                                                               int /*edx*/,
                                                               int a2,
                                                               int functor,
                                                               int a4,
                                                               int vfDelta,
                                                               game::IdVector* unitsVector,
                                                               bool isHireUnit);

void updateMercenaryPriceFromTextBox(game::CTextBoxInterf* textBox,
                                     const char* nativeValue);

void rememberMercenaryDialogForResourceHook(game::CDialogInterf* dialog);

/**
 * Adds the non-gold part of a mercenary price to image-backed detail rows.
 *
 * DLG_MERCENARIES renders the selected-unit details through an Image2Text
 * surface rather than a named TXT_* control.  Returning true means the
 * original setter has already been called with the augmented value.
 */
bool tryUpdateMercenaryImageText(game::CImage2Text* image,
                                 const char* nativeValue);

bool getCachedMercenaryCostForText(const char* nativeValue, game::Bank& result);

/** Rechecks the visible selected-unit detail card after a strategic page switch. */
void refreshMercenaryDetailForResourceHook(game::CDialogInterf* dialog);

} // namespace hooks

#endif // ENROLLUNITINTERF_HOOKS_H
