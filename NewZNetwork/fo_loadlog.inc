// fo_loadlog.inc -- loadout / inventory logging (2026-11-16). Everything that decides what a player is equipped with before a match
// is dumped to the proxy log as "[Loadout]" / "[Inventory]" lines and to C:\fearonline\dump_catalog.txt (the whole shop catalogue).
// Purpose: the data a bot class system needs -- which items exist, how they are typed, how the host's equipment reaches GameServer.
//
// Item record (g_FoItemRecs, 0x84 bytes): +0 serial, +4 itemIndex, +8/+C/+10 value (durability / count / seconds), +0x14 perk slot count (characters),
//   +0x1C/+0x20 perk slot 1 {serial, itemIndex}, +0x24/+0x28 slot 2, +0x2C/+0x30 slot 3, +0x34/+0x38 wear 1 {serial, itemIndex} ... 4 pairs.
// Part record (g_FoPartRecs, 0x18 bytes): +0 serial, +4 parent weapon serial, +8 itemIndex, +0xC type ordinal 1..6, +0x10 value, +0x14 have, +0x15 mounted.
// itemType = 0x0B + (HighGroup-1)*10 + (MiddleGroup-1)  (0x0B ATC character, 0x0C TF character, 0x15..0x19 weapon slots, 0x3D..0x42 custom parts).
#include "fo_catnames.inc"

static const char* FoCatName(uint32_t itemIndex) {
    for (size_t i = 0; i < g_FoCatalogCount; i++) if (g_FoCatalog[i].itemIndex == itemIndex) return g_FoCatNames[i];
    return itemIndex ? "?" : "-";
}
static void FoLogEquipRec(const char* label, uint32_t serial) {
    const uint8_t* rec = serial ? FoItemBySerial(serial) : nullptr;
    if (!rec) { Log("[Loadout]   %-9s (empty)", label); return; }
    const FoCatItem* c = FoCatOfRec(rec);
    const int t = c ? c->itemType : 0;
    Log("[Loadout]   %-9s serial=%u item=%u \"%s\" type=0x%02X (H%d/M%d) func=%u value=%u/%u/%u slots=%u", label, serial, R32(rec, 4), FoCatName(R32(rec, 4)),
        t, (t - 0x0B) / 10 + 1, (t - 0x0B) % 10 + 1, c ? c->functionType : 0, R32(rec, 8), R32(rec, 0xC), R32(rec, 0x10), (unsigned)R8(rec, 0x14));
    if (t == 0x0B || t == 0x0C) {
        for (int p = 0; p < 3; p++) Log("[Loadout]       perk slot %d: serial=%u item=%u \"%s\"", p + 1, R32(rec, 0x1C + p * 8), R32(rec, 0x20 + p * 8), FoCatName(R32(rec, 0x20 + p * 8)));
        for (int w = 0; w < 4; w++) Log("[Loadout]       wear %d:      serial=%u item=%u \"%s\"", w + 1, R32(rec, 0x34 + w * 8), R32(rec, 0x38 + w * 8), FoCatName(R32(rec, 0x38 + w * 8)));
    } else {
        for (size_t i = 0; i < g_FoPartCount; i++) {
            const uint8_t* p = g_FoPartRecs[i];
            if (R32(p, 4) != serial) continue;
            Log("[Loadout]       custom part ord=%u serial=%u item=%u \"%s\" have=%u mounted=%u", R32(p, 0xC), R32(p, 0), R32(p, 8), FoCatName(R32(p, 8)), (unsigned)R8(p, 0x14), (unsigned)R8(p, 0x15));
        }
    }
}
// What the host is equipped with (g_FoEquipped), what GameServer will spawn it with (hostdata room table) and what the client reads (sd+0x130).
static void FoLoadoutDump(const char* why) {
    static const char* const kSlot[7] = { "char ATC", "char TF", "weapon 1", "weapon 2", "weapon 3", "weapon 4", "weapon 5" };
    Log("[Loadout] ===== %s: room side=%d level=%u grade=%u point=%llu cash=%llu =====", why, g_FoMyTeam, g_Me.level, g_Me.grade, (unsigned long long)g_Me.point, (unsigned long long)g_Me.cash);
    for (int o = 0; o < 7; o++) FoLogEquipRec(kSlot[o], g_FoEquipped[o]);
    for (int k = 0; k < 20; k++) {   // GameServer's room table (+0 userIdx, +4 valid, +8 state, +0xD loaded, +0x14 character, +0x18.. weapons, +0x2C wear, +0x3C custom, +0x54 perks)
        const uint8_t* e = g_ServerHostDataBuffer + 0x388 + k * 0x60;
        if (!R8(e, 0x04) && !R32(e, 0)) continue;
        Log("[Loadout]   room table slot %d: userIdx=%u valid=%u state=%u loaded=%u char=%u(%s) weapons=%u/%u/%u/%u/%u wear=%u/%u/%u/%u custom=%u/%u/%u/%u/%u/%u perks=%u(%s)/%u(%s)/%u(%s)",
            k, R32(e, 0), (unsigned)R8(e, 4), R32(e, 8), (unsigned)R8(e, 0xD), R32(e, 0x14), FoCatName(R32(e, 0x14)),
            R32(e, 0x18), R32(e, 0x1C), R32(e, 0x20), R32(e, 0x24), R32(e, 0x28), R32(e, 0x2C), R32(e, 0x30), R32(e, 0x34), R32(e, 0x38),
            R32(e, 0x3C), R32(e, 0x40), R32(e, 0x44), R32(e, 0x48), R32(e, 0x4C), R32(e, 0x50),
            R32(e, 0x54), FoCatName(R32(e, 0x54)), R32(e, 0x58), FoCatName(R32(e, 0x58)), R32(e, 0x5C), FoCatName(R32(e, 0x5C)));
    }
    char line[400]; int n = 0; line[0] = 0;
    for (int o = 0; o < 17; o++) { const uint32_t s = SD32(0x130 + o * 8), ix = SD32(0x134 + o * 8); if (s || ix) n += _snprintf_s(line + n, sizeof(line) - n, _TRUNCATE, " [%d]=%u/%u", o, s, ix); }
    Log("[Loadout]   client equip table sd+0x130 (ordinal=serial/item):%s", line);
}
static void FoInventoryDump(const char* why) {
    Log("[Inventory] ===== %s: %u items, %u custom parts =====", why, (unsigned)g_FoItemCount, (unsigned)g_FoPartCount);
    for (size_t i = 0; i < g_FoItemCount; i++) {
        const uint8_t* r = g_FoItemRecs[i]; const FoCatItem* c = FoCatOfRec(r); const int t = c ? c->itemType : 0;
        Log("[Inventory]   serial=%u item=%u \"%s\" type=0x%02X (H%d/M%d) func=%u use=%u value=%u active=%u", R32(r, 0), R32(r, 4), FoCatName(R32(r, 4)), t,
            (t - 0x0B) / 10 + 1, (t - 0x0B) % 10 + 1, c ? c->functionType : 0, c ? c->useType : 0, R32(r, 8), (unsigned)R8(r, 0x15));
    }
    for (size_t i = 0; i < g_FoPartCount; i++) {
        const uint8_t* p = g_FoPartRecs[i];
        Log("[Inventory]   part serial=%u parent=%u item=%u \"%s\" ord=%u have=%u mounted=%u", R32(p, 0), R32(p, 4), R32(p, 8), FoCatName(R32(p, 8)), R32(p, 0xC), (unsigned)R8(p, 0x14), (unsigned)R8(p, 0x15));
    }
}
// The whole shop catalogue (what a bot class may pick from), tab separated, once per run.
static void FoCatalogDumpFile() {
    static bool s_done = false; if (s_done) return; s_done = true;
    FILE* f = nullptr;
    if (fopen_s(&f, "C:\\fearonline\\dump_catalog.txt", "wb") != 0 || !f) return;
    fprintf(f, "itemIndex\ttype\thigh\tmiddle\tfunc\tslots\tuse\tdefault\town\tpoint\tcash\tname\r\n");
    for (size_t i = 0; i < g_FoCatalogCount; i++) {
        const FoCatItem& c = g_FoCatalog[i]; const int t = c.itemType;
        fprintf(f, "%u\t0x%02X\t%d\t%d\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%s\r\n", c.itemIndex, t, (t - 0x0B) / 10 + 1, (t - 0x0B) % 10 + 1, (unsigned)c.functionType, (unsigned)c.slotCount,
            (unsigned)c.useType, c.defaultValue, (unsigned)c.own, c.pointPrice, c.cashPrice, g_FoCatNames[i]);
    }
    fclose(f);
    Log("[Loadout] shop catalogue (%u rows) written to C:\\fearonline\\dump_catalog.txt", (unsigned)g_FoCatalogCount);
}
// Jobs that change what the player owns / wears: dump the loadout right after them (called from FoRunQueuedJobs).
static bool FoJobChangesLoadout(const char* tag) {
    static const char* const kPrefix[] = { "Item", "Custom", "Perk", "Wear", "Equip", "Break", "Recipe", "Money", "Hangar", "Shop" };
    if (!tag) return false;
    for (size_t i = 0; i < sizeof(kPrefix) / sizeof(kPrefix[0]); i++) if (strncmp(tag, kPrefix[i], strlen(kPrefix[i])) == 0) return true;
    return false;
}
