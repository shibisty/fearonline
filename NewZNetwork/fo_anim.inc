// fo_anim.inc -- player animations of the bots, taken from the GAME DATA (2026-12). Nothing is copied from the host any more.
//
// What the client sends (player update gid 0x64, flag 0x10; reader = GameServer 0x1016CB90): per animation tracker the HMODELANIM =
// index into the model's animation list. The list of a player model is its own animations followed, depth first, by the lists of its
// child models (the names of the child .mdl files are stored in the .mdl with a u16 length prefix):
//   charf\mplayer\player\tf_m_01.mdl (1: "base")
//     anim\3rd\mp_player.mdl (1) -> mp_weapons (334), mp_new_weapons (21), mp_firstperson (1 + 22 first-person sets), fp_lowerf (44),
//                                   fp_upperf (801), mp_lowerf (84), mp_upperf (3154), shop_animation (59), mp_helicopter (2)
//     anim\scenario\scenario_act1.mdl (13) -> pve_cutscene (12)
// = 5130 animations for every male model; the female models use mp_w_player.mdl (other sets) = 4859, so the indices differ by gender.
// Checked against the host's own updates: tracker 24 anim 1879 = "MP_Aim", 1881 = "MP_RunF", 1831 = "MP_Jump_Start" (legs, mp_lowerf);
// tracker 28 anim 3692 = "MP_M16_Aim", 3707 = "MP_M16_RunF" (upper body with the weapon, mp_upperf).
//   tracker 24 (weight set 2) = lower body:  MP_Aim, MP_Cr_Aim, MP_Run<dir>, MP_Walk<dir>, MP_Cr_Walk<dir>, MP_Sprint<F|L|R>, MP_Jump_Start/Fall/Land
//   tracker 28 (weight set 3) = upper body:  MP_<weapon>_Aim, _Cr_Aim, _Run<dir>, _Jump_Start/Fall/Land, ...   <dir> = F B L R LF RF BL BR
// <weapon> comes from the weapon record: Arsenal/Weapons/Multiplayer/<name> has the animation property WEAP_x, and the animation tree
// Player_Upper (database_anim\Anim.gamedb) maps WEAP_x to the animation names ("mpAim" record -> "MP_<weapon>_Aim"). That table is
// generated from the two databases (tools\gen_animweap.mjs) into fo_animweap.inc.
//
// The .mdl files are read from <game>\Game\charf\... once per match start (they are loose files, not inside the archives).
#include <unordered_map>
#include <vector>
#include <string>

struct FoAnimTab { int state; std::unordered_map<std::string, uint16_t> idx; std::vector<std::string> names; unsigned count; };   // state: 0 not loaded, 1 ok, 2 failed
static FoAnimTab g_FoAnimTab[2];                 // 0 = male models, 1 = female models
static char g_FoGameDir[320] = "";               // "<game>\Game\"
static const char* const kFoAnimModel[2] = { "charf\\mplayer\\player\\tf_m_01.mdl", "charf\\mplayer\\player\\tf_w_01.mdl" };
static const int kFoTrkLower = 24, kFoWsLower = 2, kFoTrkUpper = 28, kFoWsUpper = 3;

struct FoAnimWeap { const char* weapon; const char* prefix; };   // weapon record name (lower case) -> animation name part
static const FoAnimWeap kFoAnimWeap[] = {
#include "fo_animweap.inc"
};

static std::string FoAnimLower(const char* s) { std::string r(s ? s : ""); for (size_t i = 0; i < r.size(); i++) if (r[i] >= 'A' && r[i] <= 'Z') r[i] = (char)(r[i] + 32); return r; }
static bool FoMdlRead(const char* rel, std::vector<uint8_t>& out) {
    char p[700]; _snprintf_s(p, sizeof(p), _TRUNCATE, "%s%s", g_FoGameDir, rel);
#ifdef FO_HARNESS
    for (char* c = p; *c; c++) { if (*c == '\\') *c = '/'; else if (c >= p + strlen(g_FoGameDir) && *c >= 'A' && *c <= 'Z') *c = (char)(*c + 32); }
#endif
    FILE* f = nullptr; if (fopen_s(&f, p, "rb") != 0 || !f) return false;
    fseek(f, 0, SEEK_END); const long n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < 80 || n > (64L << 20)) { fclose(f); return false; }
    out.resize((size_t)n); const size_t r = fread(&out[0], 1, (size_t)n, f); fclose(f);
    return r == (size_t)n;
}
static uint32_t FoMdlU32(const std::vector<uint8_t>& u, size_t o) { uint32_t v = 0; if (o + 4 <= u.size()) memcpy(&v, &u[o], 4); return v; }
// MODL version 42: header 80 bytes (+12 animations, +16 nodes, +36 string table size, +76 number of u32 after the string table), string
// table, nodes (37 bytes each), then the animation headers: 12 bytes, u32 name offset, ..., u32 key count at +20, 24 bytes, key times.
// Appends the animation names of `rel` and then those of its child models (depth first), exactly the order of the engine's list.
static bool FoMdlCollect(const char* rel, std::vector<std::string>& names, int depth) {
    std::vector<uint8_t> u;
    if (depth > 6 || !FoMdlRead(rel, u)) { Log("[Anim] cannot read %s%s", g_FoGameDir, rel); return false; }
    if (memcmp(&u[0], "MODL", 4) != 0 || FoMdlU32(u, 4) != 42) { Log("[Anim] %s is not a MODL v42 file", rel); return false; }
    const uint32_t nAnims = FoMdlU32(u, 12), nNodes = FoMdlU32(u, 16), ss = FoMdlU32(u, 36);
    const size_t S = 80; size_t a = S + (size_t)ss + 4 * (size_t)FoMdlU32(u, 76) + (size_t)nNodes * 37 + 4;
    for (uint32_t k = 0; k < nAnims; k++) {
        a += 12; if (a + 24 > u.size()) { Log("[Anim] %s: animation table is cut off", rel); return false; }
        const uint32_t no = FoMdlU32(u, a), nk = FoMdlU32(u, a + 20);
        a += 24; if (nk > 100000 || a + (size_t)nk * 4 > u.size()) { Log("[Anim] %s: animation %u is cut off", rel, k); return false; }
        a += (size_t)nk * 4;
        std::string s; for (size_t q = S + no; q < S + ss && q < u.size() && u[q]; q++) s += (char)u[q];
        names.push_back(s);
    }
    // child models: "....mdl" strings with a u16 length in front
    for (size_t i = a; i + 4 <= u.size(); i++) {
        if (u[i] != '.' || u[i + 1] != 'm' || u[i + 2] != 'd' || u[i + 3] != 'l') continue;
        const size_t end = i + 4;
        for (size_t L = 8; L < 200 && L + 2 <= end; L++) {
            const size_t st = end - L; if ((size_t)(u[st - 2] | (u[st - 1] << 8)) != L) continue;
            bool text = true; for (size_t q = st; q < end; q++) if (u[q] < 32 || u[q] > 126) { text = false; break; }
            if (!text) continue;
            const std::string child((const char*)&u[st], L);
            if (!FoMdlCollect(child.c_str(), names, depth + 1)) return false;
            break;
        }
        i = end - 1;
    }
    return true;
}
static void FoAnimLoad() {
    if (!g_FoGameDir[0]) {
#ifndef FO_HARNESS
        char exe[300]; exe[0] = 0; GetModuleFileNameA(nullptr, exe, sizeof(exe)); char* s = strrchr(exe, '\\'); if (s) s[1] = 0;
        _snprintf_s(g_FoGameDir, sizeof(g_FoGameDir), _TRUNCATE, "%sGame\\", exe);
#endif
    }
    for (int g = 0; g < 2; g++) {
        FoAnimTab& t = g_FoAnimTab[g]; if (t.state) continue;
        std::vector<std::string> names; t.idx.clear();
        if (!FoMdlCollect(kFoAnimModel[g], names, 0) || names.size() < 100 || names.size() > 65000) { t.state = 2; Log("[Anim] no animation table for the %s models -- those bots send no animations", g ? "female" : "male"); continue; }
        for (size_t i = 0; i < names.size(); i++) { const std::string k = FoAnimLower(names[i].c_str()); if (t.idx.find(k) == t.idx.end()) t.idx[k] = (uint16_t)i; }   // the first one wins, like the engine's lookup by name
        t.count = (unsigned)names.size(); t.names.swap(names); t.state = 1;
        Log("[Anim] %s models: %u animations read from the game files (MP_Aim=%d MP_RunF=%d MP_M16_Aim=%d MP_M16_RunF=%d)", g ? "female" : "male", t.count,
            t.idx.count("mp_aim") ? (int)t.idx["mp_aim"] : -1, t.idx.count("mp_runf") ? (int)t.idx["mp_runf"] : -1,
            t.idx.count("mp_m16_aim") ? (int)t.idx["mp_m16_aim"] : -1, t.idx.count("mp_m16_runf") ? (int)t.idx["mp_m16_runf"] : -1);
    }
}
static int FoAnimFind(int g, const std::string& name) {
    const FoAnimTab& t = g_FoAnimTab[g & 1]; if (t.state != 1) return -1;
    std::unordered_map<std::string, uint16_t>::const_iterator it = t.idx.find(FoAnimLower(name.c_str()));
    return it == t.idx.end() ? -1 : (int)it->second;
}
// animation name part of a weapon record ("1_AR_AK47_Tiger" -> "AK47"); nullptr when the weapon has no third-person set of its own
static const char* FoAnimWeaponPrefix(const char* weapon) {
    const std::string w = FoAnimLower(weapon);
    for (size_t i = 0; i < sizeof(kFoAnimWeap) / sizeof(kFoAnimWeap[0]); i++) if (w == kFoAnimWeap[i].weapon) return kFoAnimWeap[i].prefix;
    return nullptr;
}
// What the bot's body is doing, decided by the bot itself (fo_ai.inc)
struct FoAnimState { int move;      // 0 standing, 1 walking, 2 running, 3 sprinting
                     int dir;       // movement direction relative to where the bot looks: 0 F, 1 RF, 2 R, 3 BR, 4 B, 5 BL, 6 L, 7 LF
                     int crouch;    // 1 = crouched
                     int air;       // 0 on the ground, 1 jump start, 2 falling, 3 landing
                     int act; };    // upper body: 0 nothing special, 1 firing, 2 reloading
static const char* const kFoAnimDir[8] = { "F", "RF", "R", "BR", "B", "BL", "L", "LF" };
struct FoAnimPick { int lower, lowerLoop, upper, upperLoop; };   // -1 = not found
static void FoAnimChoose(int g, const char* prefix, const FoAnimState& s, FoAnimPick* out) {
    const std::string d = kFoAnimDir[s.dir & 7];
    std::string lo, loAlt; int loop = 1;
    if (s.air == 1) { lo = "MP_Jump_Start"; loop = 0; }
    else if (s.air == 2) lo = "MP_Jump_Fall";
    else if (s.air == 3) { lo = "MP_Jump_Land"; loop = 0; }
    else if (s.crouch) lo = s.move ? "MP_Cr_Walk" + d : std::string("MP_Cr_Aim");
    else if (s.move == 0) lo = "MP_Aim";
    else if (s.move == 1) { lo = "MP_Walk" + d; loAlt = "MP_Run" + d; }
    else if (s.move == 3 && (s.dir == 0 || s.dir == 2 || s.dir == 6)) { lo = "MP_Sprint" + d; loAlt = "MP_Run" + d; }
    else lo = "MP_Run" + d;
    int li = FoAnimFind(g, lo); if (li < 0 && !loAlt.empty()) li = FoAnimFind(g, loAlt);
    if (li < 0 && s.move && !s.air) li = FoAnimFind(g, s.crouch ? "MP_Cr_WalkF" : "MP_RunF");
    if (li < 0) { li = FoAnimFind(g, s.crouch ? "MP_Cr_Aim" : "MP_Aim"); loop = 1; }
    if (li < 0) { li = FoAnimFind(g, "MP_Aim"); loop = 1; }
    out->lower = li; out->lowerLoop = loop;
    // upper body: the same state with the weapon's own set; what a set lacks falls back to its standing pose
    out->upper = -1; out->upperLoop = 1;
    const char* tries[3] = { prefix, "AssaultN", "M16" };
    for (int t = 0; t < 3 && out->upper < 0; t++) {
        if (!tries[t] || !tries[t][0]) continue;
        const std::string P = std::string("MP_") + tries[t] + "_";
        if (FoAnimFind(g, P + "Aim") < 0) continue;                 // this set does not exist for the model
        std::string up; int ul = 1;
        if (s.air == 1) { up = P + "Jump_Start"; ul = 0; }
        else if (s.air == 2) up = P + "Jump_Fall";
        else if (s.air == 3) { up = P + "Jump_Land"; ul = 0; }
        else if (s.crouch) up = P + "Cr_Aim";
        else if (s.move == 0) up = P + "Aim";
        else if (s.move == 1) up = P + "Walk" + d;
        else if (s.move == 3 && (s.dir == 0 || s.dir == 2 || s.dir == 6)) up = P + "Sprint" + d;
        else up = P + "Run" + d;
        if (!s.air && s.act == 2 && FoAnimFind(g, P + "Reload") >= 0) { up = P + "Reload"; ul = 0; }
        else if (!s.air && s.act == 1) { if (s.crouch && FoAnimFind(g, P + "Cr_Fire") >= 0) up = P + "Cr_Fire"; else if (FoAnimFind(g, P + "Fire") >= 0) up = P + "Fire"; }
        int ui = FoAnimFind(g, up);
        if (ui < 0 && s.move && !s.air && !s.crouch) ui = FoAnimFind(g, P + "Run" + d);
        if (ui < 0 && s.move && !s.air && !s.crouch) ui = FoAnimFind(g, P + "RunF");
        if (ui < 0) { ui = FoAnimFind(g, P + "Aim"); ul = 1; }
        out->upper = ui; out->upperLoop = ul;
    }
}

// ------------------------------------------------------------------ what the players hold (game thread)
// Server side the weapons of a player live in its arsenal (CArsenal = CPlayerObj + 0x160): +0x2C current weapon record (CPlayerObj+0x18C),
// +0x34 CWeapon* array indexed by the weapon record index (CPlayerObj+0x194), CWeapon+0x54 = "the player has it". The number of weapon
// records is the u16 at g_pWeaponDB+0x14C (g_pWeaponDB = *(GameServer+0x655A1C)), the weapons category handle is at +0x114.
// g_pLTDatabase = *(GameServer+0x652590): vtable +0x4C GetRecordByIndex(hCategory, index), +0x54 GetRecordIndex(hRecord),
// +0x58 GetRecordName(hRecord) (all thiscall, the callee removes the arguments).
// A weapon is put into the hands by the CLIENT: message 0x81 = [u16 weapon record index][u16 ammo record index, 0xFFFF = default]
// (GameServer 0x100DE110 -> CPlayerObj 0x10147510 -> CArsenal::ChangeWeapon 0x100403E0, which attaches the model to "RightHandWeapon").
// A bot never sent it, so its hands stayed empty. Now the game thread looks up what the bot owns, picks the primary weapon and the bot
// thread sends 0x81 until the server reports that weapon as the current one.
// Hit points: CCharacter keeps them at +0x38 (armour at +0x7C) -- GameServer 0x102C2CD0 prints them as "HitPoints : %.0f Armor : %.0f".
enum { kWcRifle = 0, kWcSmg = 1, kWcShotgun = 2, kWcSniper = 3, kWcMg = 4, kWcPistol = 5, kWcMelee = 6 };
struct FoWeapFire { int ms, clip, reloadMs, pellets; float acc; };   // per weapon class: time between shots, rounds per clip, reload time, hit reports per shot, hit chance per report at a good distance
static const FoWeapFire kFoWeapFire[7] = { {110, 30, 2300, 1, 0.22f}, {90, 30, 2100, 1, 0.20f}, {850, 7, 2800, 3, 0.35f}, {1500, 5, 3000, 1, 0.55f}, {100, 100, 4500, 1, 0.17f}, {330, 12, 1800, 1, 0.25f}, {700, 1000, 1000, 1, 0.80f} };
static const float kFoWeapRange[7][2] = { {450.f, 1700.f}, {300.f, 1100.f}, {150.f, 650.f}, {1300.f, 4000.f}, {500.f, 1800.f}, {250.f, 900.f}, {0.f, 160.f} };   // distance a weapon class likes
static int FoWeaponClass(const char* name) {
    const std::string w = FoAnimLower(name);
    if (w.find("sniper") != std::string::npos) return kWcSniper;
    if (w.find("shotgun") != std::string::npos) return kWcShotgun;
    if (w.find("smg") != std::string::npos) return kWcSmg;
    if (w.find("_mg_") != std::string::npos) return kWcMg;
    if (w.find("pistol") != std::string::npos) return kWcPistol;
    if (w.find("melee") != std::string::npos || w.find("knife") != std::string::npos) return kWcMelee;
    return kWcRifle;
}
struct FoPlWeap { uint32_t obj; int want; int cur; int cls; char name[48]; const char* prefix; DWORD next; int logged; };
static FoPlWeap g_FoPlWeap[40];                  // by userIdx: want = record index of the weapon a bot should hold (-1 = none found yet)
#ifndef FO_HARNESS
static uint32_t FoGsDbCall1(uint32_t vDbm, uint32_t vFunc, uint32_t vArg1) {
    uint32_t vRet = 0;
    __try { __asm { push vArg1
                    mov ecx, vDbm
                    call vFunc
                    mov vRet, eax } }
    __except (EXCEPTION_EXECUTE_HANDLER) { vRet = 0; }
    return vRet;
}
static uint32_t FoGsDbCall2(uint32_t vDbm, uint32_t vFunc, uint32_t vArg1, uint32_t vArg2) {
    uint32_t vRet = 0;
    __try { __asm { push vArg2
                    push vArg1
                    mov ecx, vDbm
                    call vFunc
                    mov vRet, eax } }
    __except (EXCEPTION_EXECUTE_HANDLER) { vRet = 0; }
    return vRet;
}
static uint32_t FoGsDbCall3(uint32_t vDbm, uint32_t vFunc, uint32_t vArg1, uint32_t vArg2, uint32_t vArg3) {
    uint32_t vRet = 0xFFFFFFFFu;
    __try { __asm { push vArg3
                    push vArg2
                    push vArg1
                    mov ecx, vDbm
                    call vFunc
                    mov vRet, eax } }
    __except (EXCEPTION_EXECUTE_HANDLER) { vRet = 0xFFFFFFFEu; }
    return vRet;
}
static bool FoGsCopyStr(uint32_t addr, char* out, size_t cap) {
    out[0] = 0; if (addr < 0x10000) return false;
    __try { const char* s = (const char*)(uintptr_t)addr; size_t i = 0; for (; i + 1 < cap && s[i]; i++) { if ((unsigned char)s[i] < 32 || (unsigned char)s[i] > 126) { out[0] = 0; return false; } out[i] = s[i]; } out[i] = 0; }
    __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return false; }
    return out[0] != 0;
}
// How the network names an object (needed to report a hit on it): the engine's object table = vector of 16-byte entries at +0x24 / +0x28
// of the object manager (*(*(Engine 0x7736B4) + 0x7FC)): +0 state (0 = in use), +4 HOBJECT, +0xE u16 serial; the index is the id
// (Engine 0x4529AB reads a reference: 1 bit, the id, the serial -- and gives the object only when the serial matches).
static bool FoGsObjectId(uint32_t hObj, int hint, int* id, int* serial) {
    uint32_t g = 0, m = 0, b = 0, e = 0;
    if (!hObj || !FoRd32(0x007736B4, &g) || !g || !FoRd32(g + 0x7FC, &m) || !m || !FoRd32(m + 0x24, &b) || !FoRd32(m + 0x28, &e) || !b || e <= b) return false;
    const uint32_t n = (e - b) / 16; if (n > 20000) return false;
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 0 && (hint < 0 || (uint32_t)hint >= n)) continue;
        const uint32_t i0 = (pass == 0) ? (uint32_t)hint : 0, i1 = (pass == 0) ? (uint32_t)hint + 1 : n;
        for (uint32_t i = i0; i < i1; i++) {
            uint32_t h = 0, st = 1, w = 0;
            if (!FoRd32(b + i * 16 + 4, &h) || h != hObj || !FoRd32(b + i * 16, &st) || st != 0 || !FoRd32(b + i * 16 + 12, &w)) continue;
            *id = (int)i; *serial = (int)(w >> 16); return true;
        }
    }
    return false;
}
// Called from FoPlayersFastSync for every player; does its work twice a second per player.
static void FoGsPlayerInfoTick(int uidx, uint32_t obj, bool alive, bool isBot) {
    if (uidx < 1 || uidx >= 32) return;
    FoPlWeap& pw = g_FoPlWeap[uidx]; FoBotSh& sh = g_FoBotSh[uidx]; const DWORD now = GetTickCount();
    if (pw.next && (int)(now - pw.next) < 0) return;
    pw.next = (now + 500) | 1;
    if (!alive || !obj) { pw.cur = -1; InterlockedExchange(&sh.weapCur, -1); return; }
    { uint32_t raw = 0; float hp = 0; if (FoRd32(obj + 0x38, &raw)) memcpy(&hp, &raw, 4); sh.hp = (hp > 0.f && hp <= 2000.f) ? hp : 0.f; }
    {   // the player's object id + serial for hit reports
        uint32_t hObj = 0; int oid = -1, ser = 0; FoRd32(obj + 4, &hObj);
        if (FoGsObjectId(hObj, (int)sh.objId, &oid, &ser)) {
            if (sh.objId != oid || sh.objSer != ser) { static int s_n = 0; if (s_n++ < 40) Log("[Attack] player userIdx=%d is network object %d (serial %d)", uidx, oid, ser); }
            InterlockedExchange(&sh.objSer, ser); InterlockedExchange(&sh.objId, oid);
        } else InterlockedExchange(&sh.objId, -1);
    }
    HMODULE gs = GetModuleHandleA("GameServer.dll"); if (!gs) return;
    uint32_t wdb = 0, dbm = 0, vt = 0, fnByIdx = 0, fnIndex = 0, fnName = 0, hCat = 0, nRaw = 0, arr = 0, cur = 0;
    if (!FoRd32((uintptr_t)gs + 0x655A1C, &wdb) || !wdb || !FoRd32((uintptr_t)gs + 0x652590, &dbm) || !dbm || !FoRd32(dbm, &vt) || !vt) return;
    if (!FoRd32(vt + 0x4C, &fnByIdx) || !FoRd32(vt + 0x54, &fnIndex) || !FoRd32(vt + 0x58, &fnName) || !fnByIdx || !fnIndex || !fnName) return;
    if (!FoRd32(wdb + 0x114, &hCat) || !hCat || !FoRd32(wdb + 0x14C, &nRaw) || !FoRd32(obj + 0x194, &arr) || !arr || !FoRd32(obj + 0x18C, &cur)) return;
    const int nW = (int)(nRaw & 0xFFFF); if (nW < 1 || nW > 2000) return;
    int curIdx = -1; char curName[48]; curName[0] = 0;
    if (cur) { curIdx = (int)(FoGsDbCall1(dbm, fnIndex, cur) & 0xFFFF); if (curIdx >= nW) curIdx = -1; else FoGsCopyStr(FoGsDbCall1(dbm, fnName, cur), curName, sizeof(curName)); }
    if (!isBot) {   // a real player: only what it holds now (the bots judge the danger by it)
        pw.cur = curIdx; if (curName[0]) pw.cls = FoWeaponClass(curName);
        if (pw.logged < 3 && curName[0] && strcmp(pw.name, curName) != 0) { pw.logged++; strcpy_s(pw.name, sizeof(pw.name), curName); Log("[Weapon] player userIdx=%d holds %s (record %d), hit points %.0f", uidx, curName, curIdx, sh.hp); }
        return;
    }
    if (pw.obj != obj || pw.want < 0) {   // a new server object (first spawn / respawn) or nothing found yet: look through the arsenal
        int best = -1, bestRank = 99; char bestName[48]; bestName[0] = 0; char list[400]; list[0] = 0; int found = 0;
        for (int i = 0; i < nW; i++) {
            uint32_t w = 0; uint8_t have = 0; if (!FoRd32(arr + 4u * (uint32_t)i, &w) || !w || !FoRd8(w + 0x54, &have) || !have) continue;
            char nm[48]; if (!FoGsCopyStr(FoGsDbCall1(dbm, fnName, FoGsDbCall2(dbm, fnByIdx, hCat, (uint32_t)i)), nm, sizeof(nm))) continue;
            found++;
            if (strlen(list) + strlen(nm) + 3 < sizeof(list)) { if (list[0]) strcat_s(list, sizeof(list), ", "); strcat_s(list, sizeof(list), nm); }
            // record names start with the slot: 1_ primary, 2_ sidearm, 3_ melee, 4_ grenade, 5_ equipment, N_ heavy
            const int rank = (nm[0] == '1') ? 0 : (nm[0] == '2') ? 1 : (nm[0] == 'N' || nm[0] == 'n') ? 2 : (nm[0] == '3') ? 3 : (nm[0] == '4' || nm[0] == '5') ? 50 : 10;
            if (rank < bestRank) { bestRank = rank; best = i; strcpy_s(bestName, sizeof(bestName), nm); }
        }
        if (best >= 0 && bestRank < 50) {
            pw.obj = obj; pw.want = best; strcpy_s(pw.name, sizeof(pw.name), bestName); pw.prefix = FoAnimWeaponPrefix(bestName); pw.cls = FoWeaponClass(bestName);
            if (pw.logged < 4) { pw.logged++; Log("[Weapon] bot userIdx=%d owns: %s -> takes %s (record %d, animation set %s), hit points %.0f", uidx, list, bestName, best, pw.prefix ? pw.prefix : "(default)", sh.hp); }
        } else { pw.want = -1; if (pw.logged < 2) { pw.logged++; Log("[Weapon] bot userIdx=%d: no usable weapon in its arsenal yet (%d weapons: %s)", uidx, found, list); } }
    }
    if (pw.cur != curIdx && curIdx >= 0 && curIdx == pw.want) { static int s_n = 0; if (s_n++ < 30) Log("[Weapon] bot userIdx=%d: the server put %s into its hands", uidx, curName[0] ? curName : pw.name); }
    pw.cur = curIdx;
    if (pw.want >= 0) {   // the ammo record of the chosen weapon (CWeapon + 0x64), for the reload message
        uint32_t cw = 0, hAmmo = 0; int ai = -1;
        if (FoRd32(arr + 4u * (uint32_t)pw.want, &cw) && cw && FoRd32(cw + 0x64, &hAmmo) && hAmmo) { ai = (int)(FoGsDbCall1(dbm, fnIndex, hAmmo) & 0xFFFF); if (ai >= 4000) ai = -1; }
        InterlockedExchange(&sh.ammoIdx, ai);
    }
    InterlockedExchange(&sh.weapCur, curIdx); InterlockedExchange(&sh.weapWant, pw.want);
    {   // check: what does the SERVER have on the bot's two animation trackers 4 s into each life? (g_pModelLT = *(GameServer+0x6526BC),
        // vtable +0xB4 = GetCurAnim(hObject, tracker, &animation), result 0 = ok). Tells whether lost animations are lost on the way
        // to the server or between the server and the other clients.
        static uint32_t s_obj[40]; static DWORD s_since[40]; static uint8_t s_done[40]; static int s_life[40], s_n = 0;
        if (s_obj[uidx] != obj || !s_since[uidx]) { s_obj[uidx] = obj; s_since[uidx] = now | 1; s_done[uidx] = 0; s_life[uidx]++; }
        else if (!s_done[uidx] && now - s_since[uidx] > 4000 && s_n < 60) {
            s_done[uidx] = 1; s_n++;
            uint32_t mlt = 0, mvt = 0, fnCur = 0, hObj = 0; FoRd32(obj + 4, &hObj);
            if (hObj && FoRd32((uintptr_t)gs + 0x6526BC, &mlt) && mlt && FoRd32(mlt, &mvt) && mvt && FoRd32(mvt + 0xB4, &fnCur) && fnCur) {
                uint32_t aLo = 0xFFFFFFFFu, aUp = 0xFFFFFFFFu;
                const uint32_t rLo = FoGsDbCall3(mlt, fnCur, hObj, (uint32_t)kFoTrkLower, (uint32_t)(uintptr_t)&aLo), rUp = FoGsDbCall3(mlt, fnCur, hObj, (uint32_t)kFoTrkUpper, (uint32_t)(uintptr_t)&aUp);
                Log("[AnimSrv] bot userIdx=%d life #%d: the server has tracker %d = animation %d (result %u), tracker %d = animation %d (result %u); the bot sends %ld / %ld",
                    uidx, s_life[uidx], kFoTrkLower, (int)aLo, rLo, kFoTrkUpper, (int)aUp, rUp, (long)(sh.animLo & 0xFFFF), (long)(sh.animUp & 0xFFFF));
            }
        }
    }
}
#endif
