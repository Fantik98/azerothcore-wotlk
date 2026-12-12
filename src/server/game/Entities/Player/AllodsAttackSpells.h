/*
 * This file is part of the AzerothCore Project. See AUTHORS file for Copyright information
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program. If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef _ALLODS_ATTACK_SPELLS_H
#define _ALLODS_ATTACK_SPELLS_H

#include "DataMap.h"
#include "Define.h"
#include <array>

// WoW+Allods: «Атака» variants, used by the core and by mod-allods.
// The same ids carry "attack" in mod-allods/data/spells.json; tools/build.py stops when the two differ.
inline constexpr uint32 ALLODS_ATTACK_FIST     = 90100;
inline constexpr uint32 ALLODS_ATTACK_SWORD    = 90101;
inline constexpr uint32 ALLODS_ATTACK_STAFF    = 90102;
inline constexpr uint32 ALLODS_ATTACK_HAMMER   = 90103;
inline constexpr uint32 ALLODS_ATTACK_DAGGER   = 90104;
inline constexpr uint32 ALLODS_ATTACK_KNUCKLES = 90105;
inline constexpr uint32 ALLODS_ATTACK_AXE      = 90106;
inline constexpr uint32 ALLODS_SHOT_BOW        = 90110;
inline constexpr uint32 ALLODS_SHOT_CROSSBOW   = 90111;
inline constexpr std::array<uint32, 7> ALLODS_MELEE_ATTACKS = { ALLODS_ATTACK_FIST, ALLODS_ATTACK_SWORD, ALLODS_ATTACK_STAFF,
    ALLODS_ATTACK_HAMMER, ALLODS_ATTACK_DAGGER, ALLODS_ATTACK_KNUCKLES, ALLODS_ATTACK_AXE };
inline constexpr std::array<uint32, 2> ALLODS_RANGED_ATTACKS = { ALLODS_SHOT_BOW, ALLODS_SHOT_CROSSBOW };

class Unit;

// WoW+Allods: combat stance and red target circle of an Allods character (the attack state without white hits).
// On = the character has hit somebody in this fight and the selected enemy is in combat with it.
// Called on events: a hit, a unit enters or leaves combat, the target is changed, control is regained.
// Does nothing for units that are not Allods characters. hitUnit: the enemy just hit by the character's own spell.
void AllodsUpdateAttackState(Unit* unit, Unit* hitUnit = nullptr);

// in Player::CustomData: the first hit of the current fight is made; cleared on leaving combat (mod-allods)
inline constexpr char ALLODS_FIGHTING_KEY[] = "allods_fighting";
struct AllodsFighting : public DataMap::Base
{
    bool active = false;
};

#endif
