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

#include "Config.h"
#include "Creature.h"
#include "ObjectMgr.h"
#include "Pet.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "SharedDefines.h"
#include "SpellAuraEffects.h"
#include "SpellMgr.h"
#include "Unit.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <vector>

inline bool _ModifyUInt32(bool apply, uint32& baseValue, int32& amount)
{
    // If amount is negative, change sign and value of apply.
    if (amount < 0)
    {
        apply = !apply;
        amount = -amount;
    }
    if (apply)
        baseValue += amount;
    else
    {
        // Make sure we do not get uint32 overflow.
        if (amount > int32(baseValue))
            amount = baseValue;
        baseValue -= amount;
    }
    return apply;
}

/*#######################################
########                         ########
########    UNIT STAT SYSTEM     ########
########                         ########
#######################################*/

void Unit::UpdateAllResistances()
{
    for (uint8 i = SPELL_SCHOOL_NORMAL; i < MAX_SPELL_SCHOOL; ++i)
        UpdateResistances(i);
}

void Unit::UpdateDamagePhysical(WeaponAttackType attType)
{
    float totalMin = 0.f;
    float totalMax = 0.f;

    float tmpMin, tmpMax;
    for (uint8 i = 0; i < MAX_ITEM_PROTO_DAMAGES; ++i)
    {
        CalculateMinMaxDamage(attType, false, true, tmpMin, tmpMax, i);
        totalMin += tmpMin;
        totalMax += tmpMax;
    }

    switch (attType)
    {
        case BASE_ATTACK:
        default:
            SetStatFloatValue(UNIT_FIELD_MINDAMAGE, totalMin);
            SetStatFloatValue(UNIT_FIELD_MAXDAMAGE, totalMax);
            break;
        case OFF_ATTACK:
            SetStatFloatValue(UNIT_FIELD_MINOFFHANDDAMAGE, totalMin);
            SetStatFloatValue(UNIT_FIELD_MAXOFFHANDDAMAGE, totalMax);
            break;
        case RANGED_ATTACK:
            SetStatFloatValue(UNIT_FIELD_MINRANGEDDAMAGE, totalMin);
            SetStatFloatValue(UNIT_FIELD_MAXRANGEDDAMAGE, totalMax);
            break;
    }
}

/*#######################################
########                         ########
########   PLAYERS STAT SYSTEM   ########
########                         ########
#######################################*/

bool Player::UpdateStats(Stats stat)
{
    if (stat > STAT_SPIRIT)
        return false;

    // value = ((base_value * base_pct) + total_value) * total_pct
    float value  = GetTotalStatValue(stat);

    SetStat(stat, int32(value));

    switch (stat)
    {
        case STAT_STRENGTH:
            UpdateShieldBlockValue();
            break;
        case STAT_AGILITY:
            UpdateArmor();
            UpdateAllCritPercentages();
            UpdateDodgePercentage();
            break;
        case STAT_STAMINA:
            UpdateMaxHealth();
            break;
        case STAT_INTELLECT:
            UpdateMaxPower(POWER_MANA);
            UpdateAllSpellCritChances();
            UpdateArmor();                                  //SPELL_AURA_MOD_RESISTANCE_OF_INTELLECT_PERCENT, only armor currently
            break;
        default:
            break;
    }

    if (stat == STAT_STRENGTH)
    {
        UpdateAttackPowerAndDamage(false);
        // WoW+Allods: Strength of classes 12-20 multiplies the ranged weapon damage too
        if (IsAllodsClass() || HasAuraTypeWithMiscvalue(SPELL_AURA_MOD_RANGED_ATTACK_POWER_OF_STAT_PERCENT, stat))
            UpdateAttackPowerAndDamage(true);
    }
    else if (stat == STAT_AGILITY)
    {
        UpdateAttackPowerAndDamage(false);
        UpdateAttackPowerAndDamage(true);
    }
    else
    {
        // Need update (exist AP from stat auras)
        if (HasAuraTypeWithMiscvalue(SPELL_AURA_MOD_ATTACK_POWER_OF_STAT_PERCENT, stat))
            UpdateAttackPowerAndDamage(false);
        if (HasAuraTypeWithMiscvalue(SPELL_AURA_MOD_RANGED_ATTACK_POWER_OF_STAT_PERCENT, stat))
            UpdateAttackPowerAndDamage(true);
    }

    UpdateSpellDamageAndHealingBonus();
    UpdateManaRegen();

    // Update ratings in exist SPELL_AURA_MOD_RATING_FROM_STAT and only depends from stat
    uint32 mask = 0;
    AuraEffectList const& modRatingFromStat = GetAuraEffectsByType(SPELL_AURA_MOD_RATING_FROM_STAT);
    for (AuraEffectList::const_iterator i = modRatingFromStat.begin(); i != modRatingFromStat.end(); ++i)
        if (Stats((*i)->GetMiscValueB()) == stat)
            mask |= (*i)->GetMiscValue();
    if (mask)
    {
        for (uint8 rating = 0; rating < MAX_COMBAT_RATING; ++rating)
            if (mask & (1 << rating))
                ApplyRatingMod(CombatRating(rating), 0, true);
    }
    return true;
}

void Player::ApplySpellPowerBonus(int32 amount, bool apply)
{
    apply = _ModifyUInt32(apply, m_baseSpellPower, amount);

    // For speed just update for client
    ApplyModUInt32Value(PLAYER_FIELD_MOD_HEALING_DONE_POS, amount, apply);
    for (int i = SPELL_SCHOOL_HOLY; i < MAX_SPELL_SCHOOL; ++i)
        ApplyModInt32Value(PLAYER_FIELD_MOD_DAMAGE_DONE_POS + i, amount, apply);
}

void Player::ApplySpellDamageBonus(int32 amount, bool apply)
{
    apply = _ModifyUInt32(apply, m_baseSpellDamage, amount);

    // For speed just update for client
    for (int i = SPELL_SCHOOL_HOLY; i < MAX_SPELL_SCHOOL; ++i)
        ApplyModInt32Value(PLAYER_FIELD_MOD_DAMAGE_DONE_POS + i, amount, apply);
}

void Player::ApplySpellHealingBonus(int32 amount, bool apply)
{
    apply = _ModifyUInt32(apply, m_baseSpellHealing, amount);

    // For speed just update for client
    ApplyModUInt32Value(PLAYER_FIELD_MOD_HEALING_DONE_POS, amount, apply);
}

void Player::UpdateSpellDamageAndHealingBonus()
{
    // Magic damage modifiers implemented in Unit::SpellDamageBonusDone
    // This information for client side use only
    // Get healing bonus for all schools
    SetStatInt32Value(PLAYER_FIELD_MOD_HEALING_DONE_POS, SpellBaseHealingBonusDone(SPELL_SCHOOL_MASK_ALL));
    // Get damage bonus for all schools
    for (int i = SPELL_SCHOOL_HOLY; i < MAX_SPELL_SCHOOL; ++i)
        SetStatInt32Value(PLAYER_FIELD_MOD_DAMAGE_DONE_POS + i, SpellBaseDamageBonusDone(SpellSchoolMask(1 << i)));
}

bool Player::UpdateAllStats()
{
    for (uint8 i = STAT_STRENGTH; i < MAX_STATS; ++i)
    {
        float value = GetTotalStatValue(Stats(i));
        SetStat(Stats(i), int32(value));
    }

    UpdateArmor();
    // calls UpdateAttackPowerAndDamage() in UpdateArmor for SPELL_AURA_MOD_ATTACK_POWER_OF_ARMOR
    UpdateAttackPowerAndDamage(true);
    UpdateMaxHealth();

    for (uint8 i = POWER_MANA; i < MAX_POWERS; ++i)
        UpdateMaxPower(Powers(i));

    UpdateAllRatings();
    UpdateAllCritPercentages();
    UpdateAllSpellCritChances();
    UpdateDefenseBonusesMod();
    UpdateShieldBlockValue();
    UpdateSpellDamageAndHealingBonus();
    UpdateManaRegen();
    UpdateExpertise(BASE_ATTACK);
    UpdateExpertise(OFF_ATTACK);
    RecalculateRating(CR_ARMOR_PENETRATION);
    UpdateAllResistances();

    return true;
}

void Player::ApplySpellPenetrationBonus(int32 amount, bool apply)
{
    ApplyModInt32Value(PLAYER_FIELD_MOD_TARGET_RESISTANCE, -amount, apply);
    m_spellPenetrationItemMod += apply ? amount : -amount;
}

void Player::UpdateResistances(uint32 school)
{
    if (school > SPELL_SCHOOL_NORMAL)
    {
        // cant use GetTotalAuraModValue because of total pct multiplier :P
        float value = 0.0f;
        UnitMods unitMod = UnitMods(UNIT_MOD_RESISTANCE_START + school);

        value  = GetFlatModifierValue(unitMod, BASE_VALUE);
        value *= GetPctModifierValue(unitMod, BASE_PCT);
        value += GetFlatModifierValue(unitMod, TOTAL_VALUE);

        AuraEffectList const& mResbyIntellect = GetAuraEffectsByType(SPELL_AURA_MOD_RESISTANCE_OF_STAT_PERCENT);
        for(AuraEffectList::const_iterator i = mResbyIntellect.begin(); i != mResbyIntellect.end(); ++i)
        {
            if ((*i)->GetMiscValue() & (1 << (school - 1)))
                value += int32(GetStat(Stats((*i)->GetMiscValueB())) * (*i)->GetAmount() / 100.0f);
        }

        value *= GetPctModifierValue(unitMod, TOTAL_PCT);

        SetResistance(SpellSchools(school), int32(value));
    }
    else
        UpdateArmor();
}

// WoW+Allods (user 2026-12-17): armor per point of Agility of classes 12-20 (half of the plate/mail gap at item level 50-220)
static constexpr float ALLODS_ARMOR_PER_AGILITY = 8.0f;

float Player::AllodsPlateArmor(uint32 itemLevel, uint32 quality, uint32 inventoryType)
{
    // median armor of the plate items of the database by (quality, slot, item level), built once
    using SlotKey = std::pair<uint32, uint32>;                       // quality, inventory type
    static std::map<SlotKey, std::map<uint32, float>> const table = []()
    {
        std::map<SlotKey, std::map<uint32, std::vector<uint32>>> armors;
        for (auto const& [entry, proto] : *sObjectMgr->GetItemTemplateStore())
        {
            if (proto.Class != ITEM_CLASS_ARMOR || proto.SubClass != ITEM_SUBCLASS_ARMOR_PLATE || !proto.Armor || proto.ScalingStatDistribution)
                continue;
            uint32 inv = proto.InventoryType == INVTYPE_ROBE ? uint32(INVTYPE_CHEST) : proto.InventoryType;
            armors[{ proto.Quality, inv }][proto.ItemLevel].push_back(proto.Armor);
        }
        std::map<SlotKey, std::map<uint32, float>> result;
        for (auto& [key, byLevel] : armors)
            for (auto& [level, list] : byLevel)
            {
                std::sort(list.begin(), list.end());
                result[key][level] = float(list[list.size() / 2]);
            }
        return result;
    }();

    if (inventoryType == INVTYPE_ROBE)
        inventoryType = INVTYPE_CHEST;
    auto slot = table.find({ quality, inventoryType });
    if (slot == table.end() || slot->second.empty() || !itemLevel)
        return 0.0f;
    std::map<uint32, float> const& byLevel = slot->second;
    auto upper = byLevel.lower_bound(itemLevel);
    if (upper != byLevel.end() && upper->first == itemLevel)
        return upper->second;
    if (upper == byLevel.begin())                                     // below the lowest known item level: scale down
        return upper->second * float(itemLevel) / float(upper->first);
    auto lower = std::prev(upper);
    if (upper == byLevel.end())                                       // above the highest: scale up
        return lower->second * float(itemLevel) / float(lower->first);
    float t = float(itemLevel - lower->first) / float(upper->first - lower->first);
    return lower->second + (upper->second - lower->second) * t;       // between two known item levels
}

void Player::AllodsApplyAgilityArmorCap(ItemTemplate const* proto, uint32 armor, bool apply)
{
    if (!IsAllodsClass() || proto->Class != ITEM_CLASS_ARMOR
        || (proto->SubClass != ITEM_SUBCLASS_ARMOR_LEATHER && proto->SubClass != ITEM_SUBCLASS_ARMOR_MAIL))
        return;
    float cap = std::max(AllodsPlateArmor(proto->ItemLevel, proto->Quality, proto->InventoryType) - float(armor), 0.0f) / 2.0f;
    m_allodsAgilityArmorCap = std::max(m_allodsAgilityArmorCap + (apply ? cap : -cap), 0.0f);
}

void Player::UpdateArmor()
{
    UnitMods unitMod = UNIT_MOD_ARMOR;

    float value = GetFlatModifierValue(unitMod, BASE_VALUE);   // base armor (from items)
    value *= GetPctModifierValue(unitMod, BASE_PCT);           // armor percent from items
    if (!IsAllodsClass())
        value += GetStat(STAT_AGILITY) * 2.0f;                         // armor bonus from stats
    else                                                        // WoW+Allods (user 2026-12-17): armor from Ловкость, capped
        value += std::min(std::max(GetStat(STAT_AGILITY), 0.0f) * ALLODS_ARMOR_PER_AGILITY, m_allodsAgilityArmorCap);
    value += GetFlatModifierValue(unitMod, TOTAL_VALUE);

    //add dynamic flat mods
    AuraEffectList const& mResbyIntellect = GetAuraEffectsByType(SPELL_AURA_MOD_RESISTANCE_OF_STAT_PERCENT);
    for (AuraEffectList::const_iterator i = mResbyIntellect.begin(); i != mResbyIntellect.end(); ++i)
    {
        if ((*i)->GetMiscValue() & SPELL_SCHOOL_MASK_NORMAL)
            value += CalculatePct(GetStat(Stats((*i)->GetMiscValueB())), (*i)->GetAmount());
    }

    value *= GetPctModifierValue(unitMod, TOTAL_PCT);

    SetArmor(int32(value));

    UpdateAttackPowerAndDamage();                           // armor dependent auras update for SPELL_AURA_MOD_ATTACK_POWER_OF_ARMOR
}

float Player::GetHealthBonusFromStamina()
{
    float stamina = GetStat(STAT_STAMINA);

    float baseStam = stamina < 20 ? stamina : 20;
    float moreStam = stamina - baseStam;

    return baseStam + (moreStam * 10.0f);
}

float Player::GetManaBonusFromIntellect()
{
    float intellect = GetStat(STAT_INTELLECT);

    float baseInt = intellect < 20 ? intellect : 20;
    float moreInt = intellect - baseInt;

    return baseInt + (moreInt * 15.0f);
}

void Player::UpdateMaxHealth()
{
    UnitMods unitMod = UNIT_MOD_HEALTH;

    float value = GetFlatModifierValue(unitMod, BASE_VALUE) + GetCreateHealth();
    value *= GetPctModifierValue(unitMod, BASE_PCT);
    value += GetFlatModifierValue(unitMod, TOTAL_VALUE) + GetHealthBonusFromStamina();
    value *= GetPctModifierValue(unitMod, TOTAL_PCT);

    sScriptMgr->OnPlayerAfterUpdateMaxHealth(this, value);
    SetMaxHealth((uint32)value);
}

void Player::UpdateMaxPower(Powers power)
{
    UnitMods unitMod = UnitMods(static_cast<uint16>(UNIT_MOD_POWER_START) + power);

    float bonusPower = (power == POWER_MANA && GetCreatePowers(power) > 0) ? GetManaBonusFromIntellect() : 0;

    float value = GetFlatModifierValue(unitMod, BASE_VALUE) + GetCreatePowers(power);
    value *= GetPctModifierValue(unitMod, BASE_PCT);
    value += GetFlatModifierValue(unitMod, TOTAL_VALUE) +  bonusPower;
    value *= GetPctModifierValue(unitMod, TOTAL_PCT);

    sScriptMgr->OnPlayerAfterUpdateMaxPower(this, power, value);
    SetMaxPower(power, uint32(value));
}

void Player::ApplyFeralAPBonus(int32 amount, bool apply)
{
    _ModifyUInt32(apply, m_baseFeralAP, amount);
    UpdateAttackPowerAndDamage();
}

void Player::UpdateAttackPowerAndDamage(bool ranged)
{
    float val2 = 0.0f;
    float level = float(GetLevel());

    sScriptMgr->OnPlayerBeforeUpdateAttackPowerAndDamage(this, level, val2, ranged);

    UnitMods unitMod = ranged ? UNIT_MOD_ATTACK_POWER_RANGED : UNIT_MOD_ATTACK_POWER;

    uint16 index = UNIT_FIELD_ATTACK_POWER;
    uint16 index_mod = UNIT_FIELD_ATTACK_POWER_MODS;
    uint16 index_mult = UNIT_FIELD_ATTACK_POWER_MULTIPLIER;

    if (ranged)
    {
        index = UNIT_FIELD_RANGED_ATTACK_POWER;
        index_mod = UNIT_FIELD_RANGED_ATTACK_POWER_MODS;
        index_mult = UNIT_FIELD_RANGED_ATTACK_POWER_MULTIPLIER;

        if (IsClass(CLASS_HUNTER, CLASS_CONTEXT_STATS))
        {
            val2 = level * 2.0f + GetStat(STAT_AGILITY) - 10.0f;
        }
        else if (IsClass(CLASS_ROGUE, CLASS_CONTEXT_STATS) || IsClass(CLASS_WARRIOR, CLASS_CONTEXT_STATS))
        {
            val2 = level + GetStat(STAT_AGILITY) - 10.0f;
        }
        else if (IsClass(CLASS_DRUID, CLASS_CONTEXT_STATS))
        {
            switch (GetShapeshiftForm())
            {
            case FORM_CAT:
            case FORM_BEAR:
            case FORM_DIREBEAR:
                val2 = 0.0f;
                break;
            default:
                val2 = GetStat(STAT_AGILITY) - 10.0f;
                break;
            }
        }
        else
        {
            val2 = GetStat(STAT_AGILITY) - 10.0f;
        }
    }
    else
    {
        if (IsClass(CLASS_PALADIN, CLASS_CONTEXT_STATS) || IsClass(CLASS_DEATH_KNIGHT, CLASS_CONTEXT_STATS) || IsClass(CLASS_WARRIOR, CLASS_CONTEXT_STATS))
        {
            val2 = level * 3.0f + GetStat(STAT_STRENGTH) * 2.0f - 20.0f;
        }
        else if (IsClass(CLASS_HUNTER, CLASS_CONTEXT_STATS) || IsClass(CLASS_SHAMAN, CLASS_CONTEXT_STATS) || IsClass(CLASS_ROGUE, CLASS_CONTEXT_STATS))
        {
            val2 = level * 2.0f + GetStat(STAT_STRENGTH) + GetStat(STAT_AGILITY) - 20.0f;
        }
        else if (IsClass(CLASS_DRUID, CLASS_CONTEXT_STATS))
        {
            // Check if Predatory Strikes is skilled
            float mLevelMult = 0.0f;
            float weapon_bonus = 0.0f;
            if (IsInFeralForm())
            {
                Unit::AuraEffectList const& mDummy = GetAuraEffectsByType(SPELL_AURA_DUMMY);
                for (Unit::AuraEffectList::const_iterator itr = mDummy.begin(); itr != mDummy.end(); ++itr)
                {
                    AuraEffect* aurEff = *itr;
                    if (aurEff->GetSpellInfo()->SpellIconID == 1563)
                    {
                        switch (aurEff->GetEffIndex())
                        {
                        case 0: // Predatory Strikes (effect 0)
                            mLevelMult = CalculatePct(1.0f, aurEff->GetAmount());
                            break;
                        case 1: // Predatory Strikes (effect 1)
                            if (Item* mainHand = m_items[EQUIPMENT_SLOT_MAINHAND])
                            {
                                // also gains % attack power from equipped weapon
                                ItemTemplate const* proto = mainHand->GetTemplate();
                                if (!proto)
                                    continue;

                                uint32 ap = proto->getFeralBonus();
                                // Get AP Bonuses from weapon
                                for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
                                {
                                    if (i >= proto->StatsCount)
                                        break;

                                    if (proto->ItemStat[i].ItemStatType == ITEM_MOD_ATTACK_POWER)
                                        ap += proto->ItemStat[i].ItemStatValue;
                                }

                                // Get AP Bonuses from weapon spells
                                for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
                                {
                                    // no spell
                                    if (!proto->Spells[i].SpellId || proto->Spells[i].SpellTrigger != ITEM_SPELLTRIGGER_ON_EQUIP)
                                        continue;

                                    // check if it is valid spell
                                    SpellInfo const* spellproto = sSpellMgr->GetSpellInfo(proto->Spells[i].SpellId);
                                    if (!spellproto)
                                        continue;

                                    for (uint8 j = 0; j < MAX_SPELL_EFFECTS; ++j)
                                        if (spellproto->Effects[j].ApplyAuraName == SPELL_AURA_MOD_ATTACK_POWER)
                                            ap += spellproto->Effects[j].CalcValue();
                                }

                                weapon_bonus = CalculatePct(float(ap), aurEff->GetAmount());
                            }
                            break;
                        default:
                            break;
                        }
                    }
                }
            }

            switch (GetShapeshiftForm())
            {
            case FORM_CAT:
                val2 = (GetLevel() * mLevelMult) + GetStat(STAT_STRENGTH) * 2.0f + GetStat(STAT_AGILITY) - 20.0f + weapon_bonus + m_baseFeralAP;
                break;
            case FORM_BEAR:
            case FORM_DIREBEAR:
                val2 = (GetLevel() * mLevelMult) + GetStat(STAT_STRENGTH) * 2.0f - 20.0f + weapon_bonus + m_baseFeralAP;
                break;
            case FORM_MOONKIN:
                val2 = (GetLevel() * mLevelMult) + GetStat(STAT_STRENGTH) * 2.0f - 20.0f + m_baseFeralAP;
                break;
            default:
                val2 = GetStat(STAT_STRENGTH) * 2.0f - 20.0f;
                break;
            }
        }
        else if (IsClass(CLASS_MAGE, CLASS_CONTEXT_STATS) || IsClass(CLASS_PRIEST, CLASS_CONTEXT_STATS) || IsClass(CLASS_WARLOCK, CLASS_CONTEXT_STATS))
        {
            val2 = GetStat(STAT_STRENGTH) - 10.0f;
        }
    }

    // WoW+Allods: classes 12-20 have no base attack power (level, Strength, Agility): Strength multiplies the weapon
    // damage (CalculateMinMaxDamage), Agility is the Allods Ловкость; attack power of items and auras adds on top
    if (IsAllodsClass())
        val2 = 0.0f;

    SetStatFlatModifier(unitMod, BASE_VALUE, val2);

    float base_attPower  = GetFlatModifierValue(unitMod, BASE_VALUE) * GetPctModifierValue(unitMod, BASE_PCT);
    float attPowerMod = GetFlatModifierValue(unitMod, TOTAL_VALUE);

    //add dynamic flat mods
    if (ranged)
    {
        if ((getClassMask() & CLASSMASK_WAND_USERS) == 0)
        {
            AuraEffectList const& mRAPbyStat = GetAuraEffectsByType(SPELL_AURA_MOD_RANGED_ATTACK_POWER_OF_STAT_PERCENT);
            for (AuraEffectList::const_iterator i = mRAPbyStat.begin(); i != mRAPbyStat.end(); ++i)
                attPowerMod += CalculatePct(GetStat(Stats((*i)->GetMiscValue())), (*i)->GetAmount());
        }
    }
    else
    {
        AuraEffectList const& mAPbyStat = GetAuraEffectsByType(SPELL_AURA_MOD_ATTACK_POWER_OF_STAT_PERCENT);
        for (AuraEffectList::const_iterator i = mAPbyStat.begin(); i != mAPbyStat.end(); ++i)
            attPowerMod += CalculatePct(GetStat(Stats((*i)->GetMiscValue())), (*i)->GetAmount());

        AuraEffectList const& mAPbyArmor = GetAuraEffectsByType(SPELL_AURA_MOD_ATTACK_POWER_OF_ARMOR);
        for (AuraEffectList::const_iterator iter = mAPbyArmor.begin(); iter != mAPbyArmor.end(); ++iter)
            // always: ((*i)->GetModifier()->m_miscvalue == 1 == SPELL_SCHOOL_MASK_NORMAL)
            attPowerMod += int32(GetArmor() / (*iter)->GetAmount());
    }

    float attPowerMultiplier = GetPctModifierValue(unitMod, TOTAL_PCT) - 1.0f;

    sScriptMgr->OnPlayerAfterUpdateAttackPowerAndDamage(this, level, base_attPower, attPowerMod, attPowerMultiplier, ranged);
    SetInt32Value(index, (uint32)base_attPower);            //UNIT_FIELD_(RANGED)_ATTACK_POWER field
    SetInt32Value(index_mod, (uint32)attPowerMod);          //UNIT_FIELD_(RANGED)_ATTACK_POWER_MODS field
    SetFloatValue(index_mult, attPowerMultiplier);          //UNIT_FIELD_(RANGED)_ATTACK_POWER_MULTIPLIER field

    //automatically update weapon damage after attack power modification
    if (ranged)
    {
        UpdateDamagePhysical(RANGED_ATTACK);
    }
    else
    {
        UpdateDamagePhysical(BASE_ATTACK);
        if (CanDualWield() && HasOffhandWeaponForAttack()) //allow update offhand damage only if player knows DualWield Spec and has equipped offhand weapon
            UpdateDamagePhysical(OFF_ATTACK);
        if (IsClass(CLASS_SHAMAN, CLASS_CONTEXT_STATS) || IsClass(CLASS_PALADIN, CLASS_CONTEXT_STATS))                      // mental quickness
            UpdateSpellDamageAndHealingBonus();
    }
}

void Player::UpdateShieldBlockValue()
{
    SetUInt32Value(PLAYER_SHIELD_BLOCK, GetShieldBlockValue());
}

void Player::CalculateMinMaxDamage(WeaponAttackType attType, bool normalized, bool addTotalPct, float& minDamage, float& maxDamage, uint8 damageIndex)
{
    // Only proto damage, not affected by any mods
    if (damageIndex != 0)
    {
        minDamage = 0.0f;
        maxDamage = 0.0f;

        if (!IsInFeralForm() && CanUseAttackType(attType))
        {
            minDamage = GetWeaponDamageRange(attType, MINDAMAGE, damageIndex);
            maxDamage = GetWeaponDamageRange(attType, MAXDAMAGE, damageIndex);
        }

        return;
    }

    UnitMods unitMod;

    switch (attType)
    {
        case BASE_ATTACK:
        default:
            unitMod = UNIT_MOD_DAMAGE_MAINHAND;
            break;
        case OFF_ATTACK:
            unitMod = UNIT_MOD_DAMAGE_OFFHAND;
            break;
        case RANGED_ATTACK:
            unitMod = UNIT_MOD_DAMAGE_RANGED;
            break;
    }

    float attackSpeedMod = GetAPMultiplier(attType, normalized);

    float baseValue  = GetFlatModifierValue(unitMod, BASE_VALUE) + GetTotalAttackPowerValue(attType) / 14.0f * attackSpeedMod;
    float basePct    = GetPctModifierValue(unitMod, BASE_PCT);
    float totalValue = GetFlatModifierValue(unitMod, TOTAL_VALUE);
    float totalPct   = addTotalPct ? GetPctModifierValue(unitMod, TOTAL_PCT) : 1.0f;

    float weaponMinDamage = GetWeaponDamageRange(attType, MINDAMAGE);
    float weaponMaxDamage = GetWeaponDamageRange(attType, MAXDAMAGE);

    if (IsAttackSpeedOverridenShapeShift()) // forms with no override on attack speed use normal weapon damage
    {
        uint8 lvl = GetLevel();
        if (lvl > 60)
            lvl = 60;

        weaponMinDamage = lvl * 0.85f * attackSpeedMod;
        weaponMaxDamage = lvl * 1.25f * attackSpeedMod;
    }
    else if (!CanUseAttackType(attType)) // check if player not in form but still can't use (disarm case)
    {
        // cannot use ranged/off attack, set values to 0
        if (attType != BASE_ATTACK)
        {
            minDamage = 0.0f;
            maxDamage = 0.0f;
            return;
        }
        weaponMinDamage = BASE_MINDAMAGE;
        weaponMaxDamage = BASE_MAXDAMAGE;
    }
    else if (attType == RANGED_ATTACK) // add ammo DPS to ranged damage
    {
        weaponMinDamage += GetAmmoDPS() * attackSpeedMod;
        weaponMaxDamage += GetAmmoDPS() * attackSpeedMod;
    }

    // WoW+Allods: two one-handers strike as one weapon
    if (attType == BASE_ATTACK && GetAllodsPairDelay() && CanUseAttackType(attType))
        AllodsPairDamage(weaponMinDamage, weaponMaxDamage);

    // WoW+Allods: classes 12-20 - the weapon damage grows with Strength like in Allods (attack power adds on top)
    if (IsAllodsClass())
    {
        float strengthMult = AllodsStrengthMultiplier();
        weaponMinDamage *= strengthMult;
        weaponMaxDamage *= strengthMult;
    }

    minDamage = ((weaponMinDamage + baseValue) * basePct + totalValue) * totalPct;
    maxDamage = ((weaponMaxDamage + baseValue) * basePct + totalValue) * totalPct;

    // pussywizard: crashfix (casting negative to uint => min > max => assertion in urand)
    if (minDamage < 0.0f || minDamage > 1000000000.0f)
        minDamage = 0.0f;
    if (maxDamage < 0.0f || maxDamage > 1000000000.0f)
        maxDamage = 0.0f;
    if (minDamage > maxDamage)
        minDamage = maxDamage;
}

void Player::UpdateDefenseBonusesMod()
{
    UpdateBlockPercentage();
    UpdateParryPercentage();
    UpdateDodgePercentage();
}

void Player::UpdateBlockPercentage()
{
    // No block
    float value = 0.0f;
    if (CanBlock())
    {
        // Base value
        value = 5.0f;
        // Modify value from defense skill
        value += (int32(GetDefenseSkillValue()) - int32(GetMaxSkillValueForLevel())) * 0.04f;
        // Increase from SPELL_AURA_MOD_BLOCK_PERCENT aura
        value += GetTotalAuraModifier(SPELL_AURA_MOD_BLOCK_PERCENT);
        // Increase from rating
        value += GetRatingBonusValue(CR_BLOCK);

        if (sConfigMgr->GetOption<bool>("Stats.Limits.Enable", false))
        {
            value = value > sConfigMgr->GetOption<float>("Stats.Limits.Block", 95.0f) ? sConfigMgr->GetOption<float>("Stats.Limits.Block", 95.0f) : value;
        }

        value = value < 0.0f ? 0.0f : value;
    }
    SetStatFloatValue(PLAYER_BLOCK_PERCENTAGE, value);
}

void Player::UpdateCritPercentage(WeaponAttackType attType)
{
    BaseModGroup modGroup;
    uint16 index;
    CombatRating cr;

    switch (attType)
    {
        case OFF_ATTACK:
            modGroup = OFFHAND_CRIT_PERCENTAGE;
            index = PLAYER_OFFHAND_CRIT_PERCENTAGE;
            cr = CR_CRIT_MELEE;
            break;
        case RANGED_ATTACK:
            modGroup = RANGED_CRIT_PERCENTAGE;
            index = PLAYER_RANGED_CRIT_PERCENTAGE;
            cr = CR_CRIT_RANGED;
            break;
        case BASE_ATTACK:
        default:
            modGroup = CRIT_PERCENTAGE;
            index = PLAYER_CRIT_PERCENTAGE;
            cr = CR_CRIT_MELEE;
            break;
    }

    // flat = bonus from crit auras, pct = bonus from agility, combat rating = mods from items
    float value = GetBaseModValue(modGroup, FLAT_MOD) + GetBaseModValue(modGroup, PCT_MOD) + GetRatingBonusValue(cr);
    // Modify crit from weapon skill and maximized defense skill of same level victim difference
    value += (int32(GetWeaponSkillValue(attType)) - int32(GetMaxSkillValueForLevel())) * 0.04f;
    // WoW+Allods: classes 12-20 - only the crit auras here; Удача (crit rating) against the target's Инстинкт
    // is added when the attack rolls (Unit::SpellTakenCritChance)
    if (IsAllodsClass())
        value = GetBaseModValue(modGroup, FLAT_MOD);

    if (sConfigMgr->GetOption<bool>("Stats.Limits.Enable", false))
    {
        value = value > sConfigMgr->GetOption<float>("Stats.Limits.Crit", 95.0f) ? sConfigMgr->GetOption<float>("Stats.Limits.Crit", 95.0f) : value;
    }

    value = value < 0.0f ? 0.0f : value;
    SetStatFloatValue(index, value);
}

void Player::UpdateAllCritPercentages()
{
    float value = IsAllodsClass() ? 0.0f : GetMeleeCritFromAgility(); // WoW+Allods: no crit from Agility for classes 12-20

    SetBaseModPctValue(CRIT_PERCENTAGE, value);
    SetBaseModPctValue(OFFHAND_CRIT_PERCENTAGE, value);
    SetBaseModPctValue(RANGED_CRIT_PERCENTAGE, value);

    UpdateCritPercentage(BASE_ATTACK);
    UpdateCritPercentage(OFF_ATTACK);
    UpdateCritPercentage(RANGED_ATTACK);
}

const float m_diminishing_k[MAX_CLASSES] =
{
    0.9560f,  // Warrior
    0.9560f,  // Paladin
    0.9880f,  // Hunter
    0.9880f,  // Rogue
    0.9830f,  // Priest
    0.9560f,  // DK
    0.9880f,  // Shaman
    0.9830f,  // Mage
    0.9830f,  // Warlock
    0.0f,     // ??
    0.9720f   // Druid
};

float Player::GetMissPercentageFromDefence() const
{
    float const miss_cap[MAX_CLASSES] =
    {
        16.00f,     // Warrior //correct
        16.00f,     // Paladin //correct
        16.00f,     // Hunter  //?
        16.00f,     // Rogue   //?
        16.00f,     // Priest  //?
        16.00f,     // DK      //correct
        16.00f,     // Shaman  //?
        16.00f,     // Mage    //?
        16.00f,     // Warlock //?
        0.0f,       // ??
        16.00f      // Druid   //?
    };

    float diminishing = 0.0f, nondiminishing = 0.0f;
    // Modify value from defense skill (only bonus from defense rating diminishes)
    nondiminishing += (GetSkillValue(SKILL_DEFENSE) - GetMaxSkillValueForLevel()) * 0.04f;
    diminishing += (int32(GetRatingBonusValue(CR_DEFENSE_SKILL))) * 0.04f;

    // apply diminishing formula to diminishing miss chance
    uint32 pclass = StatClass(getClass()) - 1; // WoW+Allods: an Allods class uses the coefficients of its WoW class
    return nondiminishing + (diminishing * miss_cap[pclass] / (diminishing + miss_cap[pclass] * m_diminishing_k[pclass]));
}

void Player::UpdateParryPercentage()
{
    const float parry_cap[MAX_CLASSES] =
    {
        47.003525f,     // Warrior
        47.003525f,     // Paladin
        145.560408f,    // Hunter
        145.560408f,    // Rogue
        0.0f,           // Priest
        47.003525f,     // DK
        145.560408f,    // Shaman
        0.0f,           // Mage
        0.0f,           // Warlock
        0.0f,           // ??
        0.0f            // Druid
    };

    // No parry
    float value = 0.0f;
    m_realParry = 0.0f;
    uint32 pclass = StatClass(getClass()) - 1; // WoW+Allods: an Allods class uses the coefficients of its WoW class
    if (CanParry() && parry_cap[pclass] > 0.0f)
    {
        float nondiminishing  = 5.0f;
        // Parry from rating
        float diminishing = GetRatingBonusValue(CR_PARRY);
        // Modify value from defense skill (only bonus from defense rating diminishes)
        nondiminishing += (GetSkillValue(SKILL_DEFENSE) - GetMaxSkillValueForLevel()) * 0.04f;
        diminishing += (int32(GetRatingBonusValue(CR_DEFENSE_SKILL))) * 0.04f;
        // Parry from SPELL_AURA_MOD_PARRY_PERCENT aura
        nondiminishing += GetTotalAuraModifier(SPELL_AURA_MOD_PARRY_PERCENT);
        // apply diminishing formula to diminishing parry chance
        m_realParry = nondiminishing + diminishing * parry_cap[pclass] / (diminishing + parry_cap[pclass] * m_diminishing_k[pclass]);
        m_realParry = m_realParry < 0.0f ? 0.0f : m_realParry;

        value = std::max(diminishing + nondiminishing, 0.0f);

        if (sConfigMgr->GetOption<bool>("Stats.Limits.Enable", false))
        {
            value = value > sConfigMgr->GetOption<float>("Stats.Limits.Parry", 95.0f) ? sConfigMgr->GetOption<float>("Stats.Limits.Parry", 95.0f) : value;
        }
    }

    SetStatFloatValue(PLAYER_PARRY_PERCENTAGE, value);
}

void Player::UpdateDodgePercentage()
{
    const float dodge_cap[MAX_CLASSES] =
    {
        88.129021f,     // Warrior
        88.129021f,     // Paladin
        145.560408f,    // Hunter
        145.560408f,    // Rogue
        150.375940f,    // Priest
        88.129021f,     // DK
        145.560408f,    // Shaman
        150.375940f,    // Mage
        150.375940f,    // Warlock
        0.0f,           // ??
        116.890707f     // Druid
    };

    float diminishing = 0.0f, nondiminishing = 0.0f;
    GetDodgeFromAgility(diminishing, nondiminishing);
    // Modify value from defense skill (only bonus from defense rating diminishes)
    nondiminishing += (GetSkillValue(SKILL_DEFENSE) - GetMaxSkillValueForLevel()) * 0.04f;
    diminishing += (int32(GetRatingBonusValue(CR_DEFENSE_SKILL))) * 0.04f;
    // Dodge from SPELL_AURA_MOD_DODGE_PERCENT aura
    nondiminishing += GetTotalAuraModifier(SPELL_AURA_MOD_DODGE_PERCENT);
    // Dodge from rating
    diminishing += GetRatingBonusValue(CR_DODGE);
    // apply diminishing formula to diminishing dodge chance
    uint32 pclass = StatClass(getClass()) - 1; // WoW+Allods: an Allods class uses the coefficients of its WoW class
    m_realDodge = nondiminishing + (diminishing * dodge_cap[pclass] / (diminishing + dodge_cap[pclass] * m_diminishing_k[pclass]));

    m_realDodge = m_realDodge < 0.0f ? 0.0f : m_realDodge;
    float value = std::max(diminishing + nondiminishing, 0.0f);

    if (sConfigMgr->GetOption<bool>("Stats.Limits.Enable", false))
    {
        value = value > sConfigMgr->GetOption<float>("Stats.Limits.Dodge", 95.0f) ? sConfigMgr->GetOption<float>("Stats.Limits.Dodge", 95.0f) : value;
    }

    SetStatFloatValue(PLAYER_DODGE_PERCENTAGE, value);
}

void Player::UpdateSpellCritChance(uint32 school)
{
    // For normal school set zero crit chance
    if (school == SPELL_SCHOOL_NORMAL)
    {
        SetFloatValue(PLAYER_SPELL_CRIT_PERCENTAGE1, 0.0f);
        return;
    }
    // For others recalculate it from:
    float crit = 0.0f;
    // Crit from Intellect
    crit += GetSpellCritFromIntellect();
    // Increase crit from SPELL_AURA_MOD_SPELL_CRIT_CHANCE
    crit += GetTotalAuraModifier(SPELL_AURA_MOD_SPELL_CRIT_CHANCE);
    // Increase crit from SPELL_AURA_MOD_CRIT_PCT
    crit += GetTotalAuraModifier(SPELL_AURA_MOD_CRIT_PCT);
    // Increase crit by school from SPELL_AURA_MOD_SPELL_CRIT_CHANCE_SCHOOL
    crit += GetTotalAuraModifierByMiscMask(SPELL_AURA_MOD_SPELL_CRIT_CHANCE_SCHOOL, 1 << school);
    // Increase crit from spell crit ratings
    crit += GetRatingBonusValue(CR_CRIT_SPELL);

    // Store crit value
    SetFloatValue(PLAYER_SPELL_CRIT_PERCENTAGE1 + school, crit);
}

void Player::UpdateArmorPenetration(int32 amount)
{
    // Store Rating Value
    SetUInt32Value(PLAYER_FIELD_COMBAT_RATING_1 + static_cast<uint16>(CR_ARMOR_PENETRATION), amount);
}

void Player::UpdateMeleeHitChances()
{
    m_modMeleeHitChance = (float)GetTotalAuraModifier(SPELL_AURA_MOD_HIT_CHANCE);
    m_modMeleeHitChance += GetRatingBonusValue(CR_HIT_MELEE);
}

void Player::UpdateRangedHitChances()
{
    m_modRangedHitChance = (float)GetTotalAuraModifier(SPELL_AURA_MOD_HIT_CHANCE);
    m_modRangedHitChance += GetRatingBonusValue(CR_HIT_RANGED);
}

void Player::UpdateSpellHitChances()
{
    m_modSpellHitChance = (float)GetTotalAuraModifier(SPELL_AURA_MOD_SPELL_HIT_CHANCE);
    m_modSpellHitChance += GetRatingBonusValue(CR_HIT_SPELL);
}

void Player::UpdateAllSpellCritChances()
{
    for (int i = SPELL_SCHOOL_NORMAL; i < MAX_SPELL_SCHOOL; ++i)
        UpdateSpellCritChance(i);
}

void Player::UpdateExpertise(WeaponAttackType attack)
{
    if (attack == RANGED_ATTACK)
        return;

    float expertise = GetRatingBonusValue(CR_EXPERTISE);

    Item* weapon = GetWeaponForAttack(attack, true);

    expertise += GetTotalAuraModifier(SPELL_AURA_MOD_EXPERTISE, [weapon](AuraEffect const* aurEff)
    {
        return aurEff->GetSpellInfo()->EquippedItemClass == -1 || // item neutral spell
            (weapon && weapon->IsFitToSpellRequirements(aurEff->GetSpellInfo())); // item dependent spell
    });

    if (expertise < 0)
        expertise = 0;

    switch (attack)
    {
        case BASE_ATTACK:
            m_Expertise = expertise;
            SetUInt32Value(PLAYER_EXPERTISE, int32(expertise));
            break;
        case OFF_ATTACK:
            m_OffhandExpertise = expertise;
            SetUInt32Value(PLAYER_OFFHAND_EXPERTISE, int32(expertise));
            break;
        default:
            break;
    }
}

void Player::ApplyManaRegenBonus(int32 amount, bool apply)
{
    _ModifyUInt32(apply, m_baseManaRegen, amount);
    UpdateManaRegen();
}

void Player::ApplyHealthRegenBonus(int32 amount, bool apply)
{
    _ModifyUInt32(apply, m_baseHealthRegen, amount);
}

void Player::UpdateManaRegen()
{
    if (HasAuraTypeWithMiscvalue(SPELL_AURA_PREVENT_REGENERATE_POWER, POWER_MANA + 1))
    {
        SetStatFloatValue(UNIT_FIELD_POWER_REGEN_INTERRUPTED_FLAT_MODIFIER, 0);
        SetStatFloatValue(UNIT_FIELD_POWER_REGEN_FLAT_MODIFIER, 0);
        return;
    }

    float Intellect = GetStat(STAT_INTELLECT);
    // Mana regen from spirit and intellect
    float power_regen = std::sqrt(Intellect) * OCTRegenMPPerSpirit();
    // Apply PCT bonus from SPELL_AURA_MOD_POWER_REGEN_PERCENT aura on spirit base regen
    power_regen *= GetTotalAuraMultiplierByMiscValue(SPELL_AURA_MOD_POWER_REGEN_PERCENT, POWER_MANA);

    // Mana regen from SPELL_AURA_MOD_POWER_REGEN aura
    float power_regen_mp5 = (GetTotalAuraModifierByMiscValue(SPELL_AURA_MOD_POWER_REGEN, POWER_MANA) + m_baseManaRegen) / 5.0f;

    // Get bonus from SPELL_AURA_MOD_MANA_REGEN_FROM_STAT aura
    AuraEffectList const& regenAura = GetAuraEffectsByType(SPELL_AURA_MOD_MANA_REGEN_FROM_STAT);
    for (AuraEffectList::const_iterator i = regenAura.begin(); i != regenAura.end(); ++i)
    {
        power_regen_mp5 += GetStat(Stats((*i)->GetMiscValue())) * (*i)->GetAmount() / 500.0f;
    }

    // Set regen rate in cast state apply only on spirit based regen
    int32 modManaRegenInterrupt = GetTotalAuraModifier(SPELL_AURA_MOD_MANA_REGEN_INTERRUPT);
    if (modManaRegenInterrupt > 100)
        modManaRegenInterrupt = 100;
    SetStatFloatValue(UNIT_FIELD_POWER_REGEN_INTERRUPTED_FLAT_MODIFIER + AsUnderlyingType(POWER_MANA), power_regen_mp5 + CalculatePct(power_regen, modManaRegenInterrupt));

    SetStatFloatValue(UNIT_FIELD_POWER_REGEN_FLAT_MODIFIER + AsUnderlyingType(POWER_MANA), power_regen_mp5 + power_regen);
}

void Player::UpdateEnergyRegen()
{
    float regenPerSecond = 10.f;   // +10 energy per second
    regenPerSecond *= GetTotalAuraMultiplierByMiscValue(SPELL_AURA_MOD_POWER_REGEN_PERCENT, POWER_ENERGY);
    regenPerSecond += static_cast<float>(GetTotalAuraModifierByMiscValue(SPELL_AURA_MOD_POWER_REGEN, POWER_ENERGY)) / static_cast<float>((5 * IN_MILLISECONDS));

    SetStatFloatValue(UNIT_FIELD_POWER_REGEN_FLAT_MODIFIER + AsUnderlyingType(POWER_ENERGY), regenPerSecond - 10.f);
    SetStatFloatValue(UNIT_FIELD_POWER_REGEN_INTERRUPTED_FLAT_MODIFIER + AsUnderlyingType(POWER_ENERGY), regenPerSecond - 10.f);
}

void Player::UpdateRuneRegen(RuneType rune)
{
    if (rune >= NUM_RUNE_TYPES)
        return;

    uint32 cooldown = 0;

    for (uint32 i = 0; i < MAX_RUNES; ++i)
        if (GetBaseRune(i) == rune)
        {
            cooldown = GetRuneBaseCooldown(i, true);
            break;
        }

    if (cooldown <= 0)
        return;

    float regen = float(1 * IN_MILLISECONDS) / float(cooldown);
    SetFloatValue(PLAYER_RUNE_REGEN_1 + uint8(rune), regen);
}

void Player::_ApplyAllStatBonuses()
{
    SetCanModifyStats(false);

    _ApplyAllAuraStatMods();
    _ApplyAllItemMods();

    SetCanModifyStats(true);

    UpdateAllStats();
}

void Player::_RemoveAllStatBonuses()
{
    SetCanModifyStats(false);

    _RemoveAllItemMods();
    _RemoveAllAuraStatMods();

    SetCanModifyStats(true);

    UpdateAllStats();
}

/*#######################################
########                         ########
########    MOBS STAT SYSTEM     ########
########                         ########
#######################################*/

bool Creature::UpdateStats(Stats /*stat*/)
{
    return true;
}

bool Creature::UpdateAllStats()
{
    UpdateMaxHealth();
    UpdateAttackPowerAndDamage();
    UpdateAttackPowerAndDamage(true);

    for (uint8 i = POWER_MANA; i < MAX_POWERS; ++i)
        UpdateMaxPower(Powers(i));

    UpdateAllResistances();

    return true;
}

void Creature::UpdateResistances(uint32 school)
{
    if (school > SPELL_SCHOOL_NORMAL)
    {
        float value = GetTotalAuraModValue(UnitMods(UNIT_MOD_RESISTANCE_START + school));
        SetResistance(SpellSchools(school), int32(value));
    }
    else
        UpdateArmor();
}

void Creature::UpdateArmor()
{
    float value = GetTotalAuraModValue(UNIT_MOD_ARMOR);
    SetArmor(int32(value));
}

void Creature::UpdateMaxHealth()
{
    float value = GetTotalAuraModValue(UNIT_MOD_HEALTH);
    SetMaxHealth(uint32(value));
}

void Creature::UpdateMaxPower(Powers power)
{
    UnitMods unitMod = UnitMods(static_cast<uint16>(UNIT_MOD_POWER_START) + power);

    float value  = GetTotalAuraModValue(unitMod);
    SetMaxPower(power, uint32(value));
}

void Creature::UpdateAttackPowerAndDamage(bool ranged)
{
    UnitMods unitMod = ranged ? UNIT_MOD_ATTACK_POWER_RANGED : UNIT_MOD_ATTACK_POWER;

    uint16 index = UNIT_FIELD_ATTACK_POWER;
    uint16 indexMod = UNIT_FIELD_ATTACK_POWER_MODS;
    uint16 indexMulti = UNIT_FIELD_ATTACK_POWER_MULTIPLIER;

    if (ranged)
    {
        index = UNIT_FIELD_RANGED_ATTACK_POWER;
        indexMod = UNIT_FIELD_RANGED_ATTACK_POWER_MODS;
        indexMulti = UNIT_FIELD_RANGED_ATTACK_POWER_MULTIPLIER;
    }

    float baseAttackPower       = GetFlatModifierValue(unitMod, BASE_VALUE) * GetPctModifierValue(unitMod, BASE_PCT);
    float attackPowerMod        = GetFlatModifierValue(unitMod, TOTAL_VALUE);
    float attackPowerMultiplier = GetPctModifierValue(unitMod, TOTAL_PCT) - 1.0f;

    SetInt32Value(index, uint32(baseAttackPower));      // UNIT_FIELD_(RANGED)_ATTACK_POWER
    SetInt32Value(indexMod, uint32(attackPowerMod));    // UNIT_FIELD_(RANGED)_ATTACK_POWER_MODS
    SetFloatValue(indexMulti, attackPowerMultiplier);   // UNIT_FIELD_(RANGED)_ATTACK_POWER_MULTIPLIER

    // automatically update weapon damage after attack power modification
    if (ranged)
        UpdateDamagePhysical(RANGED_ATTACK);
    else
    {
        UpdateDamagePhysical(BASE_ATTACK);
        UpdateDamagePhysical(OFF_ATTACK);
    }
}

void Creature::CalculateMinMaxDamage(WeaponAttackType attType, bool normalized, bool addTotalPct, float& minDamage, float& maxDamage, uint8 damageIndex /*= 0*/)
{
    // creatures only have one damage
    if (damageIndex != 0)
    {
        minDamage = 0.f;
        maxDamage = 0.f;
        return;
    }

    UnitMods unitMod;
    float variance = 1.0f;
    switch (attType)
    {
        case BASE_ATTACK:
        default:
            variance = GetCreatureTemplate()->BaseVariance;
            unitMod = UNIT_MOD_DAMAGE_MAINHAND;
            break;
        case OFF_ATTACK:
            variance = GetCreatureTemplate()->BaseVariance;
            unitMod = UNIT_MOD_DAMAGE_OFFHAND;
            break;
        case RANGED_ATTACK:
            variance = GetCreatureTemplate()->RangeVariance;
            unitMod = UNIT_MOD_DAMAGE_RANGED;
            break;
    }

    if (attType == OFF_ATTACK && !HasOffhandWeaponForAttack())
    {
        minDamage = 0.0f;
        maxDamage = 0.0f;
        return;
    }

    float weaponMinDamage = GetWeaponDamageRange(attType, MINDAMAGE);
    float weaponMaxDamage = GetWeaponDamageRange(attType, MAXDAMAGE);

    // Disarm for creatures
    if (HasWeapon(attType) && !HasWeaponForAttack(attType))
    {
        minDamage *= 0.5f;
        maxDamage *= 0.5f;
    }

    float attackPower      = GetTotalAttackPowerValue(attType);
    float attackSpeedMulti = GetAPMultiplier(attType, normalized);
    float baseValue        = GetFlatModifierValue(unitMod, BASE_VALUE) + (attackPower / 14.0f) * variance;
    float basePct          = GetPctModifierValue(unitMod, BASE_PCT) * attackSpeedMulti;
    float totalValue       = GetFlatModifierValue(unitMod, TOTAL_VALUE);
    float totalPct         = addTotalPct ? GetPctModifierValue(unitMod, TOTAL_PCT) : 1.0f;
    float dmgMultiplier    = GetCreatureTemplate()->DamageModifier; // = DamageModifier * _GetDamageMod(rank);

    minDamage = ((weaponMinDamage + baseValue) * dmgMultiplier * basePct + totalValue) * totalPct;
    maxDamage = ((weaponMaxDamage + baseValue) * dmgMultiplier * basePct + totalValue) * totalPct;

    // pussywizard: crashfix (casting negative to uint => min > max => assertion in urand)
    if (minDamage < 0.0f || minDamage > 1000000000.0f)
        minDamage = 0.0f;
    if (maxDamage < 0.0f || maxDamage > 1000000000.0f)
        maxDamage = 0.0f;
    if (minDamage > maxDamage)
        minDamage = maxDamage;
}

/*#######################################
########                         ########
########    PETS STAT SYSTEM     ########
########                         ########
#######################################*/

bool Guardian::UpdateStats(Stats stat)
{
    if (stat >= MAX_STATS)
        return false;

    float value = GetTotalStatValue(stat);
    SetStat(stat, int32(value));

    switch (stat)
    {
        case STAT_STRENGTH:
            UpdateAttackPowerAndDamage();
            break;
        case STAT_AGILITY:
            UpdateArmor();
            break;
        case STAT_STAMINA:
            UpdateMaxHealth();
            break;
        case STAT_INTELLECT:
            UpdateMaxPower(POWER_MANA);
            break;
        case STAT_SPIRIT:
            break;
    }

    return true;
}

bool Guardian::UpdateAllStats()
{
    for (uint8 i = STAT_STRENGTH; i < MAX_STATS; ++i)
        UpdateStats(Stats(i));

    for (uint8 i = POWER_MANA; i < MAX_POWERS; ++i)
        UpdateMaxPower(Powers(i));

    UpdateAllResistances();
    return true;
}

void Guardian::UpdateArmor()
{
    float value = GetFlatModifierValue(UNIT_MOD_ARMOR, BASE_VALUE);
    value *= GetPctModifierValue(UNIT_MOD_ARMOR, BASE_PCT);
    value += std::max<float>(GetStat(STAT_AGILITY) - GetCreateStat(STAT_AGILITY), 0.0f) * 2.0f;
    value += GetFlatModifierValue(UNIT_MOD_ARMOR, TOTAL_VALUE);
    value *= GetPctModifierValue(UNIT_MOD_ARMOR, TOTAL_PCT);
    SetArmor(int32(value));
}

void Guardian::UpdateMaxHealth()
{
    UnitMods unitMod = UNIT_MOD_HEALTH;
    float stamina = std::max<float>(GetStat(STAT_STAMINA) - GetCreateStat(STAT_STAMINA), 0.0f);

    float multiplicator;
    switch (GetEntry())
    {
        case NPC_IMP:
            multiplicator = 8.4f;
            break;
        case NPC_WATER_ELEMENTAL_TEMP:
            multiplicator = 7.5f;
            break;
        case NPC_WATER_ELEMENTAL_PERM:
            multiplicator = 7.5f;
            break;
        case NPC_VOIDWALKER:
            multiplicator = 11.0f;
            break;
        case NPC_SUCCUBUS:
            multiplicator = 9.1f;
            break;
        case NPC_FELHUNTER:
            multiplicator = 9.5f;
            break;
        case NPC_FELGUARD:
            multiplicator = 11.0f;
            break;
        case NPC_BLOODWORM:
            multiplicator = 1.0f;
            break;
        default:
            multiplicator = 10.0f;
            break;
    }

    float value = GetFlatModifierValue(unitMod, BASE_VALUE);// xinef: Do NOT add base health TWICE + GetCreateHealth();
    value *= GetPctModifierValue(unitMod, BASE_PCT);
    value += GetFlatModifierValue(unitMod, TOTAL_VALUE) + stamina * multiplicator;
    value *= GetPctModifierValue(unitMod, TOTAL_PCT);

    SetMaxHealth((uint32)value);
}

void Guardian::UpdateMaxPower(Powers power)
{
    UnitMods unitMod = UnitMods(static_cast<uint16>(UNIT_MOD_POWER_START) + power);

    float addValue = (power == POWER_MANA) ? std::max<float>(GetStat(STAT_INTELLECT) - GetCreateStat(STAT_INTELLECT), 0.0f) : 0.0f;
    float multiplicator = 15.0f;

    switch (GetEntry())
    {
        case NPC_IMP:
        case NPC_WATER_ELEMENTAL_TEMP:
        case NPC_WATER_ELEMENTAL_PERM:
            multiplicator = 4.95f;
            break;
        case NPC_VOIDWALKER:
        case NPC_SUCCUBUS:
        case NPC_FELHUNTER:
        case NPC_FELGUARD:
            multiplicator = 11.5f;
            break;
        default:
            multiplicator = 15.0f;
            break;
    }

    // Do NOT add base mana TWICE
    float value = GetFlatModifierValue(unitMod, BASE_VALUE) + (power != POWER_MANA ? GetCreatePowers(power) : 0);
    value *= GetPctModifierValue(unitMod, BASE_PCT);
    value += GetFlatModifierValue(unitMod, TOTAL_VALUE) + addValue * multiplicator;
    value *= GetPctModifierValue(unitMod, TOTAL_PCT);

    SetMaxPower(power, uint32(value));
}

void Guardian::UpdateAttackPowerAndDamage(bool ranged)
{
    if (ranged)
        return;

    float val = 0.0f;
    UnitMods unitMod = UNIT_MOD_ATTACK_POWER;

    if (GetEntry() == NPC_IMP)                                     // imp's attack power
        val = GetStat(STAT_STRENGTH) - 10.0f;
    else if (IsPetGhoul())                                         // DK's ghoul attack power
        val = 589 /*xinef: base ap!*/ + GetStat(STAT_STRENGTH) + GetStat(STAT_AGILITY);
    else
        val = 2 * GetStat(STAT_STRENGTH) - 20.0f;

    SetStatFlatModifier(unitMod, BASE_VALUE, val);

    //in BASE_VALUE of UNIT_MOD_ATTACK_POWER for creatures we store data of meleeattackpower field in DB
    float base_attPower  = GetFlatModifierValue(unitMod, BASE_VALUE) * GetPctModifierValue(unitMod, BASE_PCT);
    float attPowerMod = GetFlatModifierValue(unitMod, TOTAL_VALUE);
    float attPowerMultiplier = GetPctModifierValue(unitMod, TOTAL_PCT) - 1.0f;

    //UNIT_FIELD_(RANGED)_ATTACK_POWER field
    SetInt32Value(UNIT_FIELD_ATTACK_POWER, (int32)base_attPower);
    //UNIT_FIELD_(RANGED)_ATTACK_POWER_MODS field
    SetInt32Value(UNIT_FIELD_ATTACK_POWER_MODS, (int32)attPowerMod);
    //UNIT_FIELD_(RANGED)_ATTACK_POWER_MULTIPLIER field
    SetFloatValue(UNIT_FIELD_ATTACK_POWER_MULTIPLIER, attPowerMultiplier);

    //automatically update weapon damage after attack power modification
    UpdateDamagePhysical(BASE_ATTACK);
}

void Guardian::UpdateDamagePhysical(WeaponAttackType attType)
{
    if (attType > BASE_ATTACK)
        return;

    UnitMods unitMod = UNIT_MOD_DAMAGE_MAINHAND;

    float att_speed = float(GetAttackTime(BASE_ATTACK)) / 1000.0f;

    float base_value  = GetFlatModifierValue(unitMod, BASE_VALUE) + GetTotalAttackPowerValue(attType) / 14.0f * att_speed;
    float base_pct    = GetPctModifierValue(unitMod, BASE_PCT);
    float total_value = GetFlatModifierValue(unitMod, TOTAL_VALUE);
    float total_pct   = GetPctModifierValue(unitMod, TOTAL_PCT);

    float weapon_mindamage = GetWeaponDamageRange(BASE_ATTACK, MINDAMAGE);
    float weapon_maxdamage = GetWeaponDamageRange(BASE_ATTACK, MAXDAMAGE);

    float mindamage = ((base_value + weapon_mindamage) * base_pct + total_value) * total_pct;
    float maxdamage = ((base_value + weapon_maxdamage) * base_pct + total_value) * total_pct;

    if (mindamage < 0.0f || mindamage > 10000000.0f)
        mindamage = BASE_MINDAMAGE;
    if (maxdamage < 0.0f || maxdamage > 10000000.0f)
        maxdamage = BASE_MAXDAMAGE;
    if (mindamage > maxdamage)
        mindamage = maxdamage;

    //  Pet's base damage changes depending on happiness
    if (IsHunterPet() && attType == BASE_ATTACK)
    {
        switch (ToPet()->GetHappinessState())
        {
            case HAPPY:
                // 125% of normal damage
                mindamage = mindamage * 1.25f;
                maxdamage = maxdamage * 1.25f;
                break;
            case CONTENT:
                // 100% of normal damage, nothing to modify
                break;
            case UNHAPPY:
                // 75% of normal damage
                mindamage = mindamage * 0.75f;
                maxdamage = maxdamage * 0.75f;
                break;
        }
    }

    SetStatFloatValue(UNIT_FIELD_MINDAMAGE, mindamage);
    SetStatFloatValue(UNIT_FIELD_MAXDAMAGE, maxdamage);
}

// ===== WoW+Allods: stats of classes 12-20 like in Allods =====
// Formulas of the Allods 4.0 server (gameMechanics.jar: StatBaseFormulas, formulas.b, world.p), user decisions 2026-12-17:
//  - Сила: the weapon damage x weapon factor of the level x Strength / reference of the level (AllodsStrengthMultiplier);
//    attack power from items and auras adds on top, Strength itself gives none;
//  - Ловкость = Agility, against the Проворство of the target (WoW base Agility of its level);
//  - Удача = Allods level budget raised by the crit rating + hit rating / 2, against the Инстинкт of the target (budget
//    of its level; a player: raised by Stamina from items and by resilience); crit x2 and glancing hit x0.5 like in Allods;
//  - armor penetration rating + expertise rating / 2 works as WoW armor penetration (percent of armor ignored).
// A point weighs less every level: the base values grow with the level.

// WoW crit (resilience) percent that raises Удача (Инстинкт) by one budget: 500 crit rating at level 80 (10.9 %)
// gives Удача 1.35 x the budget of the target = ~37 % crit, user target at the level cap: 35-40 %
static constexpr float ALLODS_LUCK_PCT_PER_BUDGET = 31.0f;
// crit rating points from one point of hit rating (user: 2 points of hit = 1 crit)
static constexpr float ALLODS_LUCK_PER_HIT_RATING = 0.5f;
// armor penetration rating points from one point of expertise rating (user: 2 points of expertise = 1 armor penetration)
static constexpr float ALLODS_ARPEN_PER_EXPERTISE_RATING = 0.5f;
// Инстинкт: Stamina x base Stamina that adds one budget (Stamina 7 x base, level 80 in gear: +20 %)
static constexpr float ALLODS_HARDINESS_STAMINA_PER_BUDGET = 30.0f;
// Инстинкт: resilience counts half (full PvP gear, ~12 % less crit in WoW: +20 %)
static constexpr float ALLODS_HARDINESS_RESILIENCE_FACTOR = 0.5f;
// WoW dodge percent of a player that adds one base Agility to his Проворство
static constexpr float ALLODS_DODGE_PCT_PER_BASE = 8.0f;

float Player::AllodsBudget(uint8 level)
{
    // StatBaseFormulas.n: 6.25 * sqrt(10) * sqrt(1.14 ^ (level - 1))
    return 6.25f * std::sqrt(10.0f) * std::sqrt(std::pow(1.14f, float(std::max<int32>(level, 1) - 1)));
}

float Player::AllodsBaseAgility(uint8 level)
{
    PlayerLevelInfo info;
    sObjectMgr->GetPlayerLevelInfo(RACE_HUMAN, CLASS_WARRIOR, std::max<uint8>(level, 1), &info);
    return std::max<float>(info.stats[STAT_AGILITY], 1.0f);
}

float Player::AllodsTargetAgility(Unit const* victim)
{
    // A player: the WoW dodge chance (agility, dodge rating, defense; without dodge auras, they are added to the roll)
    // raises the Проворство: dodge 8 % = 2 x base. The Allods dodge formula never goes over 33 %, so tanks with
    // 25-30 % WoW dodge are hard to hit but not immune, damage dealers and healers (5-10 %) are not defenceless.
    float agility = AllodsBaseAgility(victim->GetLevel());
    if (victim->IsPlayer())
    {
        float dodge = victim->GetUnitDodgeChance() - victim->GetTotalAuraModifier(SPELL_AURA_MOD_DODGE_PERCENT);
        agility *= 1.0f + std::max(dodge, 0.0f) / ALLODS_DODGE_PCT_PER_BASE;
    }
    return agility;
}

float Player::AllodsTargetHardiness(Unit const* victim)
{
    if (Player const* player = victim->ToPlayer())
        return player->AllodsHardiness();
    return AllodsBudget(victim->GetLevel());
}

// WoW+Allods (user 2026-12-18): Сила multiplies the damage like in Allods (Strength / reference of the level: 20 at level 1,
// 33 at 80, x60 in the best gear at the level cap), the weapon damage is scaled down by a factor of the level so that in the
// gear of its level the hit is ~x2 of the weapon (x2.2 at level 80, attack power from items adds on top), x1.15 at level 1
// (23 Strength). Built from the database (2026-12-18): Human Warrior base stats + median Strength of the gear of a level.
static constexpr std::array<float, 80> ALLODS_STRENGTH_REF = {
    20.00f, 20.14f, 20.14f, 20.28f, 20.42f, 20.56f, 20.56f, 20.70f, 20.84f, 20.84f,
    20.98f, 21.12f, 21.26f, 21.40f, 21.40f, 21.54f, 21.68f, 21.82f, 21.96f, 22.10f,
    22.10f, 22.24f, 22.38f, 22.52f, 22.66f, 22.80f, 22.94f, 23.08f, 23.22f, 23.35f,
    23.49f, 23.63f, 23.77f, 23.91f, 24.05f, 24.19f, 24.33f, 24.47f, 24.61f, 24.75f,
    25.03f, 25.17f, 25.31f, 25.45f, 25.59f, 25.73f, 26.01f, 26.15f, 26.29f, 26.43f,
    26.71f, 26.85f, 26.99f, 27.27f, 27.41f, 27.55f, 27.83f, 27.97f, 28.25f, 28.39f,
    28.53f, 28.81f, 28.95f, 29.23f, 29.51f, 29.65f, 29.92f, 30.06f, 30.34f, 30.62f,
    30.76f, 31.04f, 31.32f, 31.46f, 31.74f, 32.02f, 32.30f, 32.44f, 32.72f, 33.00f
};
static constexpr std::array<float, 80> ALLODS_WEAPON_FACTOR = {
    1.0000f, 0.9375f, 0.8810f, 0.8401f, 0.7828f, 0.7565f, 0.7290f, 0.7098f, 0.6931f, 0.6741f,
    0.6104f, 0.5704f, 0.5376f, 0.5034f, 0.4781f, 0.4593f, 0.4430f, 0.4245f, 0.4124f, 0.3981f,
    0.3897f, 0.3841f, 0.3754f, 0.3703f, 0.3625f, 0.3579f, 0.3507f, 0.3465f, 0.3399f, 0.3336f,
    0.3263f, 0.3172f, 0.3108f, 0.3027f, 0.2951f, 0.2880f, 0.2829f, 0.2765f, 0.2705f, 0.2647f,
    0.2641f, 0.2606f, 0.2572f, 0.2540f, 0.2509f, 0.2479f, 0.2463f, 0.2435f, 0.2408f, 0.2381f,
    0.2287f, 0.2190f, 0.2102f, 0.2032f, 0.1951f, 0.1883f, 0.1830f, 0.1771f, 0.1720f, 0.1670f,
    0.1606f, 0.1551f, 0.1497f, 0.1451f, 0.1412f, 0.1366f, 0.1332f, 0.1291f, 0.1262f, 0.1232f,
    0.1112f, 0.1022f, 0.0947f, 0.0881f, 0.0828f, 0.0783f, 0.0744f, 0.0708f, 0.0678f, 0.0652f
};

float Player::AllodsStrengthMultiplier() const
{
    std::size_t index = std::clamp<std::size_t>(GetLevel(), 1, ALLODS_STRENGTH_REF.size()) - 1;
    return ALLODS_WEAPON_FACTOR[index] * std::max(GetStat(STAT_STRENGTH), 0.0f) / ALLODS_STRENGTH_REF[index];
}

// Two one-handers of classes 12-20 (user 2026-12-19). In Allods a pair is one weapon without off-hand strikes; its DPS is
// that of a two-hander = 4/3 of a lone one-hander (DressSlot.getSlotMult 1.0 / 0.75; WoW items have nearly the same ratio
// of two-handers to one-handers, 1.30). Its speed depends on the weapon type (ItemClass PairOf..., sec): swords and maces
// 2.0, axes 1.8, fists 1.2, daggers 1.0. Different types: the average, as the Allods pair sword + dagger (1.5).
// DPS of the pair = 4/3 x the average DPS of the two weapons. The main hand attack time and damage are set to those of
// the pair, so everything that uses them (abilities, energy cost, cooldowns, character window) follows.
// Mirrored in AllodsTempo.lua.
static constexpr float ALLODS_PAIR_DPS = 4.0f / 3.0f;

static uint32 AllodsPairTypeDelay(Item const* weapon)
{
    if (!weapon || !weapon->GetTemplate()->Delay || weapon->GetTemplate()->InventoryType == INVTYPE_2HWEAPON)
        return 0;
    switch (weapon->GetTemplate()->SubClass)
    {
        case ITEM_SUBCLASS_WEAPON_SWORD:
        case ITEM_SUBCLASS_WEAPON_MACE:   return 2000;
        case ITEM_SUBCLASS_WEAPON_AXE:    return 1800;
        case ITEM_SUBCLASS_WEAPON_FIST:   return 1200;
        case ITEM_SUBCLASS_WEAPON_DAGGER: return 1000;
        default:                          return 0;
    }
}

void Player::AllodsUpdateWeaponPair(Item const* leaving /*= nullptr*/)
{
    if (!IsAllodsClass())
        return;

    Item const* right = GetWeaponForAttack(BASE_ATTACK, true);
    Item const* left = GetWeaponForAttack(OFF_ATTACK, true);
    if (right == leaving)
        right = nullptr;
    if (left == leaving)
        left = nullptr;

    uint32 const rightDelay = AllodsPairTypeDelay(right);
    uint32 const leftDelay = AllodsPairTypeDelay(left);
    uint32 const before = m_allodsPairDelay;
    m_allodsPairDelay = rightDelay && leftDelay ? (rightDelay + leftDelay) / 2 : 0;
    if (!m_allodsPairDelay && !before)
        return;

    if (m_allodsPairDelay)
        SetAttackTime(BASE_ATTACK, m_allodsPairDelay);
    else if (!IsInFeralForm())
        SetAttackTime(BASE_ATTACK, right && right->GetTemplate()->Delay ? right->GetTemplate()->Delay : BASE_ATTACK_TIME);

    if (CanModifyStats())
        UpdateDamagePhysical(BASE_ATTACK);
}

void Player::AllodsPairDamage(float& minDamage, float& maxDamage) const
{
    Item const* right = GetWeaponForAttack(BASE_ATTACK, true);
    Item const* left = GetWeaponForAttack(OFF_ATTACK, true);
    if (!right || !left || !right->GetTemplate()->Delay || !left->GetTemplate()->Delay)
        return;

    float const rightShare = ALLODS_PAIR_DPS / 2.0f * m_allodsPairDelay / right->GetTemplate()->Delay;
    float const leftShare = ALLODS_PAIR_DPS / 2.0f * m_allodsPairDelay / left->GetTemplate()->Delay;
    minDamage = GetWeaponDamageRange(BASE_ATTACK, MINDAMAGE) * rightShare + GetWeaponDamageRange(OFF_ATTACK, MINDAMAGE) * leftShare;
    maxDamage = GetWeaponDamageRange(BASE_ATTACK, MAXDAMAGE) * rightShare + GetWeaponDamageRange(OFF_ATTACK, MAXDAMAGE) * leftShare;
}

float Player::AllodsDexterity(WeaponAttackType /*attType*/) const
{
    return std::max(GetStat(STAT_AGILITY), 0.0f);
}

float Player::AllodsLuck(WeaponAttackType attType) const
{
    CombatRating crit = attType == RANGED_ATTACK ? CR_CRIT_RANGED : CR_CRIT_MELEE;
    CombatRating hit = attType == RANGED_ATTACK ? CR_HIT_RANGED : CR_HIT_MELEE;
    float rating = float(GetUInt32Value(static_cast<uint16>(PLAYER_FIELD_COMBAT_RATING_1) + crit))
        + float(GetUInt32Value(static_cast<uint16>(PLAYER_FIELD_COMBAT_RATING_1) + hit)) * ALLODS_LUCK_PER_HIT_RATING;
    return AllodsBudget(GetLevel()) * (1.0f + rating * GetRatingMultiplier(crit) / ALLODS_LUCK_PCT_PER_BUDGET);
}

float Player::AllodsHardiness() const
{
    // Stamina from items and auras (over the base Stamina of the character) + resilience
    float base = std::max(GetCreateStat(STAT_STAMINA), 1.0f);
    float stamina = std::max(GetStat(STAT_STAMINA) - base, 0.0f) / base / ALLODS_HARDINESS_STAMINA_PER_BUDGET;
    float resilience = GetRatingBonusValue(CR_CRIT_TAKEN_MELEE) * ALLODS_HARDINESS_RESILIENCE_FACTOR / ALLODS_LUCK_PCT_PER_BUDGET;
    return AllodsBudget(GetLevel()) * (1.0f + stamina + resilience);
}

float Player::AllodsArmorPenetrationPct() const
{
    float rating = float(GetUInt32Value(static_cast<uint16>(PLAYER_FIELD_COMBAT_RATING_1) + CR_ARMOR_PENETRATION))
        + float(GetUInt32Value(static_cast<uint16>(PLAYER_FIELD_COMBAT_RATING_1) + CR_EXPERTISE)) * ALLODS_ARPEN_PER_EXPERTISE_RATING;
    return rating * GetRatingMultiplier(CR_ARMOR_PENETRATION);
}

float Player::AllodsDodgePct(Unit const* victim, WeaponAttackType attType) const
{
    // formulas.b.b: 1.5 * c(dex / agi) / 3.8, c(x) = 0.39316 / (0.53 * x^3.1 + 0.47)
    float ratio = AllodsDexterity(attType) / std::max(AllodsTargetAgility(victim), 1.0f);
    float c = 0.39316f / (0.53f * std::pow(ratio, 3.1f) + 0.47f);
    return std::clamp(1.5f * c / 3.8f, 0.0f, 1.0f) * 100.0f;
}

void Player::AllodsCritAndGlance(Unit const* victim, WeaponAttackType attType, float& critPct, float& glancePct) const
{
    // world.p.a: crit f7 = 1 / (1.1 * hard / prec) - 0.8, glancing f12 = 1 / (3.3 - 1.1 * min(hard / prec, 2.95)) - 0.35,
    // the overlap f15 taken from both; two rolls, when both succeed the bigger chance wins
    float prec = std::max(AllodsLuck(attType), 0.01f);
    float hard = std::max(AllodsTargetHardiness(victim), 0.01f);
    float f7 = std::clamp(prec / (1.1f * hard) - 0.8f, 0.0f, 1.0f);
    float f12 = std::clamp(1.0f / (3.3f - 1.1f * std::min(hard / prec, 2.95f)) - 0.35f, 0.0f, 1.0f);
    float f15 = std::min({ f12 / 8.0f + f7 / 8.0f, f7, f12 });
    float crit = f7 - f15;
    float glance = f12 - f15;
    float pCrit = crit * (1.0f - glance) + (crit >= glance ? crit * glance : 0.0f);
    float pGlance = glance * (1.0f - crit) + (glance > crit ? crit * glance : 0.0f);
    critPct = pCrit * 100.0f;
    glancePct = pCrit < 1.0f ? pGlance / (1.0f - pCrit) * 100.0f : 0.0f;
}
