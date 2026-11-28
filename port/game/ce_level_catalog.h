// SPDX-License-Identifier: GPL-3.0-only
// port/game/ce_level_catalog.h: Unified zero-STL C++14/17 level metadata catalog.
// Usable from both pcxx (host-STL) and qcxx (game-heap) translation units with zero STL.
// All user-visible strings strictly obey the BEA bitmap font ASCII whitelist (no $, @, [, \, ], ^, _, `, {, |, }, ~ or non-ASCII).
#ifndef CE_LEVEL_CATALOG_H
#define CE_LEVEL_CATALOG_H

#include <stddef.h>
#include <stdint.h>

enum CeLevelFamily {
    CE_LEVEL_FAMILY_UNKNOWN = 0,
    CE_LEVEL_FAMILY_COOP_SKIRMISH = 1,
    CE_LEVEL_FAMILY_ARMY_SKIRMISH = 2,
    CE_LEVEL_FAMILY_ARENA_DUEL = 3,
    CE_LEVEL_FAMILY_COOP_DEFENCE = 4,
    CE_LEVEL_FAMILY_CAMPAIGN = 5,
    CE_LEVEL_FAMILY_RACE = 6,
    CE_LEVEL_FAMILY_BONUS = 7
};

enum CeLevelTier {
    CE_LEVEL_TIER_STANDARD = 0,
    CE_LEVEL_TIER_HARD = 1
};

struct CeLevelEntry {
    int level;
    const char *name;
    CeLevelFamily family;
    const char *badge;
    const char *shortBadge;
    const char *wireMode;
    CeLevelTier tier;
    uint8_t minPlayers;
    uint8_t maxPlayers;
    uint8_t isOnlineVerified;
    uint8_t isBonus;
    const char *livesSummary;
    const char *beSummary;
    const char *blurb;
};

static const CeLevelEntry kCeLevelCatalog[] = {
    // -----------------------------------------------------------------------
    // Retail Online Multiplayer: Co-op Missions (wire mode: "coop_skirmish")
    // -----------------------------------------------------------------------
    { 850, "Highlands", CE_LEVEL_FAMILY_COOP_SKIRMISH, "CO-OP", "CO-OP", "coop_skirmish",
      CE_LEVEL_TIER_STANDARD, 2, 4, 1, 0, "Infinite lives", "All BEs",
      "Defend 4 vital Forseti bases against Muspell assault waves." },
    { 853, "Canyon Pass", CE_LEVEL_FAMILY_COOP_SKIRMISH, "CO-OP", "CO-OP", "coop_skirmish",
      CE_LEVEL_TIER_STANDARD, 2, 4, 1, 0, "3 lives", "All BEs",
      "Assault fortified Muspell ocean platforms and island defenses." },
    { 859, "Twin Islands", CE_LEVEL_FAMILY_COOP_SKIRMISH, "CO-OP", "CO-OP", "coop_skirmish",
      CE_LEVEL_TIER_STANDARD, 2, 4, 1, 0, "Infinite lives", "All BEs",
      "Protect allied naval forces and repel Muspell sea raids." },
    { 864, "Highlands (Hard)", CE_LEVEL_FAMILY_COOP_SKIRMISH, "CO-OP", "CO-OP", "coop_skirmish",
      CE_LEVEL_TIER_HARD, 2, 4, 1, 0, "Infinite lives", "All BEs",
      "Hard tier of Highlands with heavier Muspell assault waves." },
    { 865, "Canyon Pass (Hard)", CE_LEVEL_FAMILY_COOP_SKIRMISH, "CO-OP", "CO-OP", "coop_skirmish",
      CE_LEVEL_TIER_HARD, 2, 4, 1, 0, "3 lives", "All BEs",
      "Hard tier of Canyon Pass with reinforced ocean strongholds." },
    { 866, "Twin Islands (Hard)", CE_LEVEL_FAMILY_COOP_SKIRMISH, "CO-OP", "CO-OP", "coop_skirmish",
      CE_LEVEL_TIER_HARD, 2, 4, 1, 0, "Infinite lives", "All BEs",
      "Hard tier of Twin Islands with relentless Muspell waves." },

    // -----------------------------------------------------------------------
    // Retail Online Multiplayer: Army Skirmish (wire mode: "versus_2v2")
    // -----------------------------------------------------------------------
    { 851, "Island Clash", CE_LEVEL_FAMILY_ARMY_SKIRMISH, "ARMY SKIRMISH", "SKIRMISH", "versus_2v2",
      CE_LEVEL_TIER_STANDARD, 2, 4, 1, 0, "Infinite lives", "All BEs",
      "Full Forseti vs Muspell army clash with factories and infinite respawns." },
    { 855, "Volcano Arena", CE_LEVEL_FAMILY_ARMY_SKIRMISH, "ARMY SKIRMISH", "SKIRMISH", "versus_2v2",
      CE_LEVEL_TIER_STANDARD, 2, 4, 1, 0, "Infinite lives", "All BEs",
      "Volcanic island army war with active factories fueling both fronts." },
    { 860, "Fortress Valley", CE_LEVEL_FAMILY_ARMY_SKIRMISH, "ARMY SKIRMISH", "SKIRMISH", "versus_2v2",
      CE_LEVEL_TIER_STANDARD, 2, 4, 1, 0, "Infinite lives", "All BEs",
      "Large valley theater with combined-arms factories and heavy columns." },
    { 861, "Harbor Front", CE_LEVEL_FAMILY_ARMY_SKIRMISH, "ARMY SKIRMISH", "SKIRMISH", "versus_2v2",
      CE_LEVEL_TIER_STANDARD, 2, 4, 1, 0, "Infinite lives", "All BEs",
      "Fortified coastal harbor skirmish with naval and factory pushes." },
    { 862, "Desert Flats", CE_LEVEL_FAMILY_ARMY_SKIRMISH, "ARMY SKIRMISH", "SKIRMISH", "versus_2v2",
      CE_LEVEL_TIER_STANDARD, 2, 4, 1, 0, "Infinite lives", "All BEs",
      "High-intensity volcanic island skirmish with armored factory waves." },
    { 863, "Archipelago", CE_LEVEL_FAMILY_ARMY_SKIRMISH, "ARMY SKIRMISH", "SKIRMISH", "versus_2v2",
      CE_LEVEL_TIER_STANDARD, 2, 4, 1, 0, "Infinite lives", "All BEs",
      "Wide island chain skirmish with amphibious and air factory lines." },

    // -----------------------------------------------------------------------
    // Retail Online Multiplayer: Arena Duel (wire mode: "versus_2v2")
    // -----------------------------------------------------------------------
    { 852, "Forward Base", CE_LEVEL_FAMILY_ARENA_DUEL, "ARENA DUEL", "ARENA", "versus_2v2",
      CE_LEVEL_TIER_STANDARD, 2, 4, 1, 0, "3 lives", "All BEs",
      "Crater Battle Engine arena duel - no AI armies, 3 lives." },
    { 854, "Valley Assault", CE_LEVEL_FAMILY_ARENA_DUEL, "ARENA DUEL", "ARENA", "versus_2v2",
      CE_LEVEL_TIER_STANDARD, 2, 4, 1, 0, "5 lives", "All BEs",
      "Island valley Battle Engine arena duel - no AI armies, 5 lives." },
    { 857, "Citadel Strike", CE_LEVEL_FAMILY_ARENA_DUEL, "ARENA DUEL", "ARENA", "versus_2v2",
      CE_LEVEL_TIER_STANDARD, 2, 4, 1, 0, "3 lives", "All BEs",
      "Ocean citadel Battle Engine duel - no AI armies, 3 lives." },

    // -----------------------------------------------------------------------
    // Retail Online Multiplayer: Co-op Defence (wire mode: "coop_defence")
    // -----------------------------------------------------------------------
    { 856, "Building Defence", CE_LEVEL_FAMILY_COOP_DEFENCE, "CO-OP DEFENCE", "DEFENCE", "coop_defence",
      CE_LEVEL_TIER_STANDARD, 2, 4, 1, 1, "2 respawns", "No Sniper",
      "Defend city buildings against Muspell waves (Sniper BE disabled)." },
    { 858, "Building Defence 2", CE_LEVEL_FAMILY_COOP_DEFENCE, "CO-OP DEFENCE", "DEFENCE", "coop_defence",
      CE_LEVEL_TIER_STANDARD, 2, 2, 0, 1, "2 respawns", "No Sniper",
      "Alternate Building Defence scenario for local and Direct LAN play." },

    // -----------------------------------------------------------------------
    // CE Bonus Levels (non-campaign standalone entries)
    // -----------------------------------------------------------------------
    { 201, "Aquila Prototype", CE_LEVEL_FAMILY_BONUS, "BONUS", "BONUS", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 1, "Single life", "Standard BE",
      "Classic playable demo prototype mission outside career progression." },
    { 788, "Flagship Duel (1P)", CE_LEVEL_FAMILY_BONUS, "BONUS", "BONUS", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 1, "3 lives", "All BEs",
      "Standalone single-player flagship duel over open seas." },
    { 888, "Flagship Duel (2P)", CE_LEVEL_FAMILY_BONUS, "BONUS", "BONUS", "",
      CE_LEVEL_TIER_STANDARD, 2, 2, 0, 1, "3 lives", "All BEs",
      "Two-player split-screen flagship duel over open seas." },

    // -----------------------------------------------------------------------
    // Race Challenges (901-905)
    // -----------------------------------------------------------------------
    { 901, "Race Challenge 1", CE_LEVEL_FAMILY_RACE, "RACE", "RACE", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 1, "Time trial", "Jet race",
      "Three-lap Battle Engine flight race against the clock." },
    { 902, "Race Challenge 2", CE_LEVEL_FAMILY_RACE, "RACE", "RACE", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 1, "Time trial", "Jet race",
      "Three-lap Battle Engine flight race against the clock." },
    { 903, "Race Challenge 3", CE_LEVEL_FAMILY_RACE, "RACE", "RACE", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 1, "Time trial", "Jet race",
      "Three-lap Battle Engine flight race against the clock." },
    { 904, "Race Challenge 4", CE_LEVEL_FAMILY_RACE, "RACE", "RACE", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 1, "Time trial", "Jet race",
      "Three-lap Battle Engine flight race against the clock." },
    { 905, "Race Challenge 5", CE_LEVEL_FAMILY_RACE, "RACE", "RACE", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 1, "Time trial", "Jet race",
      "Three-lap Battle Engine flight race against the clock." },

    // -----------------------------------------------------------------------
    // Retail Campaign Missions (43 career nodes, 100-800)
    // -----------------------------------------------------------------------
    { 100, "1.00 - Training Level", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 2, 0, 0, "Campaign", "Standard BE",
      "Episode 1 training mission. Also playable in 2P Direct LAN co-op." },
    { 110, "1.10 - Blackout", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 1 campaign mission defending Forseti outposts." },
    { 200, "2.00 - Interception", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 2 campaign mission intercepting advancing Muspell forces." },
    { 211, "2.11 - Assault On Apollo", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 2 assault on Muspell installations on Apollo." },
    { 212, "2.12 - Assault On Apollo (Evo)", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_HARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Evo variant of Assault On Apollo with tougher enemy forces." },
    { 221, "2.21 - Escort Duty", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 2 escort operation protecting allied transports." },
    { 222, "2.22 - Escort Duty (Evo)", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_HARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Evo variant of Escort Duty with intensified ambushes." },
    { 231, "2.31 - Counterstrike", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 2 counterattack against Muspell island strongholds." },
    { 232, "2.32 - Counterstrike (Evo)", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_HARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Evo variant of Counterstrike with reinforced enemy defenses." },
    { 300, "3.00 - Liberation of Russo", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 3 campaign mission liberating the Russo sector." },
    { 311, "3.11 - Muspell Counterattack", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 3 defensive stand against a major Muspell push." },
    { 312, "3.12 - Muspell Counterattack (Evo)", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_HARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Evo variant of Muspell Counterattack with heavy armor waves." },
    { 321, "3.21 - The Wake Of The Venturer", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 3 naval operation supporting the Forseti carrier Venturer." },
    { 322, "3.22 - The Wake Of The Venturer (Evo)", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_HARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Evo variant of The Wake Of The Venturer." },
    { 331, "3.31 - Thunderhead!", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 3 climax assault under storm skies." },
    { 332, "3.32 - Thunderhead! (Evo)", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_HARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Evo variant of Thunderhead! with escalated resistance." },
    { 400, "4.00 - Beach Head", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 4 amphibious landing establishing a Forseti beachhead." },
    { 411, "4.11 - Weathering The Storm", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 4 defense holding the landing zone." },
    { 412, "4.12 - Weathering The Storm (Evo)", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_HARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Evo variant of Weathering The Storm." },
    { 421, "4.21 - Naval Ambush", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 4 strike against an enemy naval convoy." },
    { 422, "4.22 - Naval Ambush (Evo)", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_HARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Evo variant of Naval Ambush." },
    { 431, "4.31 - Battle For Yenya", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 4 decisive engagement for Yenya." },
    { 432, "4.32 - Battle For Yenya (Evo)", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_HARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Evo variant of Battle For Yenya." },
    { 500, "5.00 - Split Second", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 5 high-tempo strike mission." },
    { 511, "5.11 - Death From Above", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 5 aerial superiority assault." },
    { 512, "5.12 - Silent Running", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 5 stealth strike mission." },
    { 521, "5.21 - Versus The Hive", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 5 battle against concentrated Muspell swarms." },
    { 522, "5.22 - Versus The Hive (Evo)", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_HARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Evo variant of Versus The Hive." },
    { 523, "5.23 - Enter The Gill-M", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 5 confrontation with Muspell heavy sea armor." },
    { 524, "5.24 - Enter The Gill-M (Evo)", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_HARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Evo variant of Enter The Gill-M." },
    { 600, "6.00 - Back to Castellian", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 6 return campaign to Castellian." },
    { 611, "6.11 - Castellian Assault", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 6 offensive into Castellian territory." },
    { 612, "6.12 - Castellian Assault (Evo)", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_HARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Evo variant of Castellian Assault." },
    { 621, "6.21 - Air Raid", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 6 air-defense engagement over Castellian." },
    { 622, "6.22 - Air Raid (Evo)", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_HARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Evo variant of Air Raid." },
    { 700, "7.00 - Crushing Blow", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 7 opening offensive against Muspell command assets." },
    { 710, "7.10 - Blinding The Enemy", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 7 strike knocking out Muspell radar arrays." },
    { 720, "7.20 - Rescue Attempt", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 7 extraction operation behind enemy lines." },
    { 731, "7.31 - Assault Force Fenrir", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 7 interception of Assault Force Fenrir." },
    { 732, "7.32 - Assault Force Fenrir (Evo)", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_HARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Evo variant of Assault Force Fenrir." },
    { 741, "7.41 - The Fall Of The Fenrir", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 7 flagship battle to bring down the Fenrir." },
    { 742, "7.42 - The Fall Of The Fenrir (Evo)", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_HARD, 1, 1, 0, 1, "Campaign", "Standard BE",
      "Evo flagship duel (also playable standalone as Carrier Clash)." },
    { 800, "8.00 - The Sentinel Awakes", CE_LEVEL_FAMILY_CAMPAIGN, "CAMPAIGN", "CAMPAIGN", "",
      CE_LEVEL_TIER_STANDARD, 1, 1, 0, 0, "Campaign", "Standard BE",
      "Episode 8 campaign finale against the Muspell Sentinel." }
};

static const int kCeLevelCatalogCount =
    (int)(sizeof(kCeLevelCatalog) / sizeof(kCeLevelCatalog[0]));

static inline const CeLevelEntry *CeLevelFind(int level) {
    for (int i = 0; i < kCeLevelCatalogCount; ++i) {
        if (kCeLevelCatalog[i].level == level) return &kCeLevelCatalog[i];
    }
    return NULL;
}

static inline const char *CeLevelName(int level) {
    const CeLevelEntry *e = CeLevelFind(level);
    return e ? e->name : "Custom Mission";
}

static inline const char *CeLevelFamilyBadge(CeLevelFamily family) {
    switch (family) {
    case CE_LEVEL_FAMILY_COOP_SKIRMISH: return "CO-OP";
    case CE_LEVEL_FAMILY_ARMY_SKIRMISH: return "ARMY SKIRMISH";
    case CE_LEVEL_FAMILY_ARENA_DUEL:    return "ARENA DUEL";
    case CE_LEVEL_FAMILY_COOP_DEFENCE:  return "CO-OP DEFENCE";
    case CE_LEVEL_FAMILY_CAMPAIGN:      return "CAMPAIGN";
    case CE_LEVEL_FAMILY_RACE:          return "RACE";
    case CE_LEVEL_FAMILY_BONUS:         return "BONUS";
    default:                            return "CUSTOM";
    }
}

static inline const char *CeLevelFamilyShortBadge(CeLevelFamily family) {
    switch (family) {
    case CE_LEVEL_FAMILY_COOP_SKIRMISH: return "CO-OP";
    case CE_LEVEL_FAMILY_ARMY_SKIRMISH: return "SKIRMISH";
    case CE_LEVEL_FAMILY_ARENA_DUEL:    return "ARENA";
    case CE_LEVEL_FAMILY_COOP_DEFENCE:  return "DEFENCE";
    case CE_LEVEL_FAMILY_CAMPAIGN:      return "CAMPAIGN";
    case CE_LEVEL_FAMILY_RACE:          return "RACE";
    case CE_LEVEL_FAMILY_BONUS:         return "BONUS";
    default:                            return "CUSTOM";
    }
}

static inline const char *CeLevelTierLabel(CeLevelTier tier) {
    return (tier == CE_LEVEL_TIER_HARD) ? "HARD" : "STD";
}

static inline int CeLevelOnlineCount() {
    int n = 0;
    for (int i = 0; i < kCeLevelCatalogCount; ++i) {
        if (kCeLevelCatalog[i].isOnlineVerified) ++n;
    }
    return n;
}

static inline const CeLevelEntry *CeLevelOnlineAt(int index) {
    if (index < 0) return NULL;
    int seen = 0;
    for (int i = 0; i < kCeLevelCatalogCount; ++i) {
        if (kCeLevelCatalog[i].isOnlineVerified) {
            if (seen == index) return &kCeLevelCatalog[i];
            ++seen;
        }
    }
    return NULL;
}

static inline int CeLevelOnlineCountForFamily(CeLevelFamily family) {
    int n = 0;
    for (int i = 0; i < kCeLevelCatalogCount; ++i) {
        if (kCeLevelCatalog[i].isOnlineVerified && kCeLevelCatalog[i].family == family) ++n;
    }
    return n;
}

static inline const CeLevelEntry *CeLevelOnlineAtForFamily(CeLevelFamily family, int index) {
    if (index < 0) return NULL;
    int seen = 0;
    for (int i = 0; i < kCeLevelCatalogCount; ++i) {
        if (kCeLevelCatalog[i].isOnlineVerified && kCeLevelCatalog[i].family == family) {
            if (seen == index) return &kCeLevelCatalog[i];
            ++seen;
        }
    }
    return NULL;
}

static inline int CeLevelOnlineIndexForFamily(CeLevelFamily family, int level) {
    int seen = 0;
    for (int i = 0; i < kCeLevelCatalogCount; ++i) {
        if (kCeLevelCatalog[i].isOnlineVerified && kCeLevelCatalog[i].family == family) {
            if (kCeLevelCatalog[i].level == level) return seen;
            ++seen;
        }
    }
    return -1;
}

#endif // CE_LEVEL_CATALOG_H
