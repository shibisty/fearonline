// fo_botclass.inc -- bot class system (2026-11-16).
// A class is a named loadout: 5 weapons (primary / sidearm / melee / grenade / heavy), 4 wear slots (head, goggles, mask, face) -- bots wear NO helmets,
// masks or full sets (they look bad and their parts float after a death): only goggles and shop headsets / ears (Pelter Headset, Pelter XS, XmasHorn Helmet),
// up to 6 custom parts (ordinal 1..6 = suppressor / optic / laser / light / WOA-18 / HiperTouch) and 3 perks. Items are written as SHOP NAMES
// and resolved against the full shop catalogue (g_FoCatalog / g_FoCatNames) -- every shop item and perk can be used, nothing is random.
// The resolved itemIndexes go straight into the bot's row of GameServer's room table (+0x14 character, +0x18 weapons, +0x2C wear,
// +0x3C custom parts, +0x54 perks), exactly where the host's own equipment goes.
// Adding a class = adding one line to kFoClasses; bots.ini "classes=0" switches back to copying the host's loadout.
//
// Item name = catalogue base name (text before the first '_' suffix, e.g. "M4A1", "Mich-2000", "Featherfall"); the best variant is chosen:
//   Permanent > Primary (default item) > Durability > Period_720 > Period_168 > Period_24 > anything else > NoItem.
struct FoBotClassDef {
    const char* name;
    const char* weapon[5];
    const char* wear[4];
    const char* custom[6];
    const char* perk[3];
};
static const FoBotClassDef kFoClasses[] = {
    // name        primary             sidearm           melee      grenade               heavy
    { "Assault",   { "M4A1",           "Glock 17C",      "Knife",   "M67 Frag Grenade",   "Laser FL-3"    },
      { "Pelter Headset", "Ranger Glass", nullptr, nullptr }, { "KAC Suppressor", "x4 ACOG", nullptr, nullptr, nullptr, nullptr },
      { "Beefcake", "Swift Vengeance", "Bottled Rage" } },
    { "Rifleman",  { "AK47 SOPMOD",    "Desert Eagle",   "Kukuri",  "M67 Frag Grenade",   "Missle Launcher" },
      { "Pelter XS", "Tiger Glass", nullptr, nullptr }, { nullptr, "x1 EO-XPS", "Laser PEQ-15", nullptr, nullptr, nullptr },
      { "Deathgrip", "Fleet foot", "Icepack" } },
    { "Sniper",    { "M40A3",          "Python",         "Knife",   "M84 Flashbang",      "Laser FL-3"    },
      { "Pelter Headset", "Cycle Glass", nullptr, nullptr }, { "SOCOM Suppressor", "x4-8 SR MST100", nullptr, nullptr, nullptr, nullptr },
      { "Echolocation", "Phantom Hand", "Featherfall" } },
    { "Marksman",  { "Dragunov SVD",   "Glock 17C",      "Axe",     "M18 Smoke Grenade",  "FlameThrower"  },
      { "XmasHorn Helmet", "Sun Glass", nullptr, nullptr }, { nullptr, "x4 Nightforce NXS", nullptr, "Lumen-90", nullptr, nullptr },
      { "Silent", "Deathproof", "Snatching" } },
    { "Shotgunner",{ "M1014",          "Desert Eagle",   "Axe",     "M18 Smoke Grenade",  "FlameThrower"  },
      { "Pelter XS", "Wind Goggle", nullptr, nullptr }, { nullptr, nullptr, nullptr, "Lumen-90", nullptr, nullptr },
      { "Fragproof", "MeleeMaster", "Bottled Rage" } },
    { "CQB",       { "KSG-15",         "Glock 17C",      "Sickle",  "M84 Flashbang",      "Laser FL-3"    },
      { "Pelter Headset", "A01-Night Vision", nullptr, nullptr }, { nullptr, nullptr, "Laser PEQ-15", nullptr, nullptr, nullptr },
      { "Swift Vengeance", "Fleet foot", "Silent" } },
    { "Scout",     { "KAC-PDW",        "Python",         "Kukuri",  "M67 Frag Grenade",   "Laser FL-3"    },
      { "Pelter XS", "Ranger Glass", nullptr, nullptr }, { "KAC Suppressor", "x1 TruGl", nullptr, nullptr, nullptr, nullptr },
      { "Fleet foot", "Featherfall", "Phantom Hand" } },
    { "Gunner",    { "Patten PK470(H)","Desert Eagle",   "Sickle",  "M67 Frag Grenade",   "Missle Launcher" },
      { "Pelter Headset", "Tiger Glass", nullptr, nullptr }, { nullptr, "x2 EOTech", nullptr, nullptr, nullptr, nullptr },
      { "Beefcake", "Icepack", "Deathproof" } },
    { "Support",   { "HK416 SOPMOD",   "Glock 17C",      "Knife",   "M18 Smoke Grenade",  "FlameThrower"  },
      { "Pelter XS", "Cycle Glass", nullptr, nullptr }, { "SOCOM Suppressor", "x4 ACOG", nullptr, nullptr, nullptr, nullptr },
      { "Echolocation", "Fragproof", "Amplified Rage" } },
};
static const int kFoClassCount = (int)(sizeof(kFoClasses) / sizeof(kFoClasses[0]));
// Character pools per faction (ATC = room side 1, TF = room side 2). Skins differ from bot to bot; perk slots of the character limit the perk list.
static const char* const kFoCharsATC[] = { "Benedict", "Fernando Silva", "Bill Walker", "Crimson", "Dominic Jarvis", "Valentina Dario", "Natalie" };
static const char* const kFoCharsTF[]  = { "Jack Conrad", "Mark Edwin", "Jason Blair", "Vincent", "Eric Roth", "Erica Lin", "Emily Roth", "Manon Petit" };
// The character (skin) of bot `ui` on room side `side` -- the one FoApplyBotClass puts into the room table (declared in fo_botnet.inc for the names).
static const char* FoBotCharName(int ui, int side) {
    const bool tf = (side == 2);
    const char* const* pool = tf ? kFoCharsTF : kFoCharsATC;
    const int poolN = tf ? (int)(sizeof(kFoCharsTF) / sizeof(kFoCharsTF[0])) : (int)(sizeof(kFoCharsATC) / sizeof(kFoCharsATC[0]));
    return pool[(ui * 3 + (ui >> 2)) % poolN];
}
// 0 = male, 1 = female, 2 = not known (neutral name)
static int FoBotCharGender(const char* ch) {
    static const char* const kF[] = { "Valentina Dario", "Natalie", "Erica Lin", "Emily Roth", "Manon Petit" };
    static const char* const kM[] = { "Benedict", "Fernando Silva", "Bill Walker", "Dominic Jarvis", "Jack Conrad", "Mark Edwin", "Jason Blair", "Vincent", "Eric Roth" };
    for (size_t i = 0; i < sizeof(kF) / sizeof(kF[0]); i++) if (strcmp(ch, kF[i]) == 0) return 1;
    for (size_t i = 0; i < sizeof(kM) / sizeof(kM[0]); i++) if (strcmp(ch, kM[i]) == 0) return 0;
    return 2;
}

static int FoNameScore(const char* name, const char* base) {
    const size_t n = strlen(base);
    if (strncmp(name, base, n) != 0 || (name[n] != '\0' && name[n] != '_')) return -1;
    const char* sfx = name + n;
    const bool noItem = strstr(sfx, "_NoItem") != nullptr;
    int s = 20;
    if (strstr(sfx, "_Permanent")) s = 100;
    else if (strstr(sfx, "_Primary")) s = 90;
    else if (strstr(sfx, "_Durability")) s = 80;
    else if (strstr(sfx, "_Period_720")) s = 70;
    else if (strstr(sfx, "_Period_168")) s = 60;
    else if (strstr(sfx, "_Period_24")) s = 50;
    return noItem ? (s > 10 ? 10 + s / 100 : 10) : s;
}
// itemIndex of the best catalogue variant of `base` among items of type `type` (0 = none found). *slots = perk slots of a character.
static uint32_t FoResolveItem(int type, const char* base, int* slots = nullptr) {
    int best = -1; uint32_t idx = 0;
    for (size_t i = 0; i < g_FoCatalogCount; i++) {
        if ((int)g_FoCatalog[i].itemType != type) continue;
        const int s = FoNameScore(g_FoCatNames[i], base);
        if (s > best) { best = s; idx = g_FoCatalog[i].itemIndex; if (slots) *slots = g_FoCatalog[i].slotCount; }
    }
    return idx;
}

// Fill a room-table row (0x60 bytes) with the class loadout of bot `ui` on room side `side`. Returns false when classes are off.
static bool FoApplyBotClass(uint8_t* e, int ui, int side) {
    if (!g_FoBotClassesIni || kFoClassCount <= 0) return false;
    const FoBotClassDef& c = kFoClasses[(ui - 2 + kFoClassCount * 4) % kFoClassCount];
    const bool tf = (side == 2);
    const char* const* pool = tf ? kFoCharsTF : kFoCharsATC;
    const int poolN = tf ? (int)(sizeof(kFoCharsTF) / sizeof(kFoCharsTF[0])) : (int)(sizeof(kFoCharsATC) / sizeof(kFoCharsATC[0]));
    int slots = 0;
    const uint32_t ch = FoResolveItem(tf ? 0x0C : 0x0B, FoBotCharName(ui, side), &slots);
    if (ch) R32(e, 0x14) = ch;
    static const int kWeaponType[5] = { 0x15, 0x16, 0x17, 0x18, 0x19 };
    static const int kWearType[4]   = { 0x1F, 0x20, 0x21, 0x22 };
    static const int kCustomType[6] = { 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42 };
    uint32_t w[5], wr[4], cu[6], pk[3];
    // Test variants (the weapons of the first class build were missing in game; which part of the row breaks them is not known yet):
    //   0 = everything, 1 = no custom parts, 2 = no perks, 3 = weapons + helmet/goggles only (what the host row has). bots.ini "classVariant=N" forces one.
    const int variant = (g_FoBotClassVariant >= 0) ? g_FoBotClassVariant : (ui & 3);
    for (int i = 0; i < 5; i++) { w[i] = c.weapon[i] ? FoResolveItem(kWeaponType[i], c.weapon[i]) : 0; if (w[i]) R32(e, 0x18 + i * 4) = w[i]; }
    for (int i = 0; i < 4; i++) { wr[i] = (c.wear[i] && !(variant == 3 && i >= 2)) ? FoResolveItem(kWearType[i], c.wear[i]) : 0; R32(e, 0x2C + i * 4) = wr[i]; }
    for (int i = 0; i < 6; i++) { cu[i] = (c.custom[i] && variant != 1 && variant != 3) ? FoResolveItem(kCustomType[i], c.custom[i]) : 0; R32(e, 0x3C + i * 4) = cu[i]; }
    for (int i = 0; i < 3; i++) { pk[i] = (c.perk[i] && i < slots && variant != 2 && variant != 3) ? FoResolveItem(0x51, c.perk[i]) : 0; R32(e, 0x54 + i * 4) = pk[i]; }
    Log("[Class] bot userIdx=%d side=%d variant=%d -> %s: char=%u(%s, %d perk slots) weapons=%u/%u/%u/%u/%u wear=%u/%u/%u/%u custom=%u/%u/%u/%u/%u/%u perks=%u/%u/%u",
        ui, side, variant, c.name, ch, pool[(ui * 3 + (ui >> 2)) % poolN], slots, w[0], w[1], w[2], w[3], w[4], wr[0], wr[1], wr[2], wr[3],
        cu[0], cu[1], cu[2], cu[3], cu[4], cu[5], pk[0], pk[1], pk[2]);
    for (int i = 0; i < 5; i++) if (c.weapon[i] && !w[i]) Log("[Class]   WARNING: weapon \"%s\" (slot %d) not found in the catalogue", c.weapon[i], i + 1);
    for (int i = 0; i < 4; i++) if (c.wear[i] && !wr[i]) Log("[Class]   WARNING: wear \"%s\" (slot %d) not found in the catalogue", c.wear[i], i + 1);
    for (int i = 0; i < 6; i++) if (c.custom[i] && !cu[i]) Log("[Class]   WARNING: custom part \"%s\" (ordinal %d) not found in the catalogue", c.custom[i], i + 1);
    for (int i = 0; i < 3 && i < slots; i++) if (c.perk[i] && !pk[i]) Log("[Class]   WARNING: perk \"%s\" not found in the catalogue", c.perk[i]);
    return true;
}
