// fo_bot.inc -- Phase 0 bot probe (2026-11-15). Included from znetwork_proxy.cpp after fo_world.inc.
//
// PURPOSE: find out, empirically, what happens when a SECOND local client is added to the host's
// own Engine.exe while a match runs (see docs/bots_phase0a.md). Nothing here runs unless the marker
// file  C:\fearonline\bot_probe.txt  exists (first line = optional bot name). The marker is deleted
// when the probe fires, so every test needs a fresh marker.
//
//   * ~20 s after Send_ROOM_GAME_START (match world loaded) the probe calls the engine's own
//     client-side AddClient:  Engine.exe 0x0040E6FB  __thiscall(CClientMgr*, u8 type, const void* data,
//     u32 size)  [callee pops 0xC]; this = *(void**)0x0076C6AC.  It sends the engine's Hello-style
//     message (id 5) for client type 1 with a 0x58-byte connect blob (GameServer parses it with
//     FUN_101c05c0: wide nickname in the first 0x20 bytes, adjacent u16 pairs swapped).
//   * for the next 30 s it logs once per second: engine server client list (ServerMgr 0x007736B4:
//     list head +0x488, count +0x490; Client: +0x20 id, +0x21 state, +0x22 type, +0x24 flags,
//     +0x38 connection, +0x10 data size) and GameServer's ServerConnectionMgr (GS singleton 0x1061A74C,
//     +0x20/+0x24/+0x28 = host-client bookkeeping).
//
// EXPECTED OUTCOMES: (a) a second Client appears (type 1) and GameServer logs "Client connected" /
// "Player 'X' connected." -> route 1 is alive; (b) nothing happens (packet dropped by the local
// driver) -> need a different entry; (c) assert/crash -> the log shows how far it got.
// Pure observation + one engine call; no game state is modified by us.

static const uintptr_t kFoEngClientMgrPtr   = 0x0076C6AC;   // CClientMgr*
static const uintptr_t kFoEngAddClient      = 0x0040E6FB;   // __thiscall(CClientMgr*, u8, const void*, u32) ret 0xC
static const uintptr_t kFoEngServerMgrPtr   = 0x007736B4;   // ServerMgr*
static const uintptr_t kFoGhidraGameServerBase = 0x10000000;
static const uintptr_t kFoGhidraGsConnMgrPtr   = 0x1061A74C; // ServerConnectionMgr* (see OnAddClient 0x101CB660)
static const char kFoBotMarker[] = "C:\\fearonline\\bot_probe.txt";

static bool FoRd32(uintptr_t addr, uint32_t* out) {
    __try { *out = *reinterpret_cast<volatile uint32_t*>(addr); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool FoRd8(uintptr_t addr, uint8_t* out) {
    __try { *out = *reinterpret_cast<volatile uint8_t*>(addr); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static void FoBotDumpState(const char* tag) {
    // ---- engine server client list
    uint32_t srv = 0, cnt = 0;
    if (!FoRd32(kFoEngServerMgrPtr, &srv) || !srv) { Log("[Bot] %s: ServerMgr not available", tag); }
    else {
        FoRd32(srv + 0x490, &cnt);
        Log("[Bot] %s: engine ServerMgr=0x%08X clientCount=%u", tag, srv, cnt);
        uint32_t node = 0; FoRd32(srv + 0x48C, &node);
        const uint32_t end = srv + 0x488;
        for (int guard = 0; node && node != end && guard < 8; guard++) {
            uint32_t cl = 0, next = 0; FoRd32(node + 8, &cl); FoRd32(node + 4, &next);
            uint8_t id = 0xFF, st = 0xFF, ty = 0xFF; uint32_t flags = 0, conn = 0, dsz = 0;
            if (cl) {
                FoRd8(cl + 0x20, &id); FoRd8(cl + 0x21, &st); FoRd8(cl + 0x22, &ty);
                FoRd32(cl + 0x24, &flags); FoRd32(cl + 0x38, &conn); FoRd32(cl + 0x10, &dsz);
            }
            Log("[Bot]   client=0x%08X id=%u state=%u type=%u flags=0x%08X conn=0x%08X dataSize=%u", cl, id, st, ty, flags, conn, dsz);
            node = next;
        }
    }
    // ---- GameServer connection manager
    HMODULE hgs = GetModuleHandleA("GameServer.dll");
    if (!hgs) { Log("[Bot] %s: GameServer.dll not loaded yet", tag); return; }
    uint32_t mgr = 0;
    if (!FoRd32((uintptr_t)hgs + (kFoGhidraGsConnMgrPtr - kFoGhidraGameServerBase), &mgr) || !mgr) {
        Log("[Bot] %s: GS ServerConnectionMgr pointer is NULL", tag); return;
    }
    uint32_t m20 = 0, m24 = 0, m28 = 0;
    FoRd32(mgr + 0x20, &m20); FoRd32(mgr + 0x24, &m24); FoRd32(mgr + 0x28, &m28);
    Log("[Bot] %s: GS connMgr=0x%08X +0x20=0x%08X +0x24=0x%08X hostClientHandle(+0x28)=0x%08X", tag, mgr, m20, m24, m28);
    // GameServer ServerConnectionMgr client vector (MSVC debug vector: first @ mgr+4, last @ mgr+8): GameClientData*.
    // The F5/4 reply must equal (GameClientData* ^ G(blob field)) -- log the pointers so the bot's reply can be derived.
    {
        uint32_t first = 0, last = 0; FoRd32(mgr + 4, &first); FoRd32(mgr + 8, &last);
        Log("[Bot] GS client vector: first=0x%08X last=0x%08X (%u entries)", first, last, (last - first) / 4);
        for (uint32_t p = first; p && p < last && p - first < 0x80; p += 4) {
            uint32_t gcd = 0, h = 0; uint8_t uidx = 0xFF;
            FoRd32(p, &gcd); if (!gcd) continue;
            FoRd32(gcd + 0x1E4, &h); FoRd8(gcd + 0x8C4, &uidx);
            uint8_t team = 0xFF, mvc = 0xFF, b34c = 0xFF, b354 = 0xFF, b8c8 = 0xFF, b8d3 = 0xFF;
            FoRd8(gcd + 0x8C5, &team); FoRd8(gcd + 0x2FD, &mvc); FoRd8(gcd + 0x34C, &b34c);
            FoRd8(gcd + 0x354, &b354); FoRd8(gcd + 0x8C8, &b8c8); FoRd8(gcd + 0x8D3, &b8d3);
            Log("[Bot]   GameClientData=0x%08X handle(+0x1E4)=0x%08X userIdx(+0x8C4)=%u team(+0x8C5)=%u moveCode(+0x2FD)=%u +34C=%u +354=%u +8C8=%u +8D3=%u",
                gcd, h, (unsigned)uidx, (unsigned)team, (unsigned)mvc, (unsigned)b34c, (unsigned)b354, (unsigned)b8c8, (unsigned)b8d3);
        }
    }
    // GameServer's F5/4 check goes through interface pointers DAT_10650394 / DAT_10650398 (unknown implementer):
    // log object, vtable and the slots it uses (+0x10 +0x14 +0x1c +0x2c, and +0x1ec/+0x1f8 on ...394) + owning module
    static const uintptr_t kIf[2] = { 0x10650394, 0x10650398 };
    for (int k = 0; k < 2; k++) {
        uint32_t obj = 0, vt = 0;
        if (!FoRd32((uintptr_t)hgs + (kIf[k] - kFoGhidraGameServerBase), &obj) || !obj) { Log("[Bot] GS iface %08X = NULL", (unsigned)kIf[k]); continue; }
        FoRd32(obj, &vt);
        HMODULE hm = 0; char mn[MAX_PATH] = "?";
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)(uintptr_t)vt, &hm);
        if (hm) GetModuleFileNameA(hm, mn, sizeof(mn));
        Log("[Bot] GS iface %08X: obj=0x%08X vtbl=0x%08X module=%s base=0x%08X", (unsigned)kIf[k], obj, vt, mn, (unsigned)(uintptr_t)hm);
        static const uint32_t slots[] = { 0x0C, 0x10, 0x14, 0x1C, 0x2C, 0x1EC, 0x1F8 };
        for (size_t i = 0; i < sizeof(slots)/sizeof(slots[0]); i++) {
            uint32_t fn = 0; FoRd32(vt + slots[i], &fn);
            Log("[Bot]   vtbl+0x%X = 0x%08X (rva 0x%X)", slots[i], fn, hm ? (unsigned)(fn - (uintptr_t)hm) : 0u);
        }
    }
}

static bool FoBotCallAddClient(uint8_t type, const void* blob, uint32_t size) {
    uint32_t mgr = 0;
    if (!FoRd32(kFoEngClientMgrPtr, &mgr) || !mgr) { Log("[Bot] AddClient: CClientMgr* is NULL"); return false; }
    uint32_t conn = 0; FoRd32(mgr + 0x143C, &conn);
    Log("[Bot] AddClient: CClientMgr=0x%08X connection(+0x143C)=0x%08X", mgr, conn);
    if (!conn) { Log("[Bot] AddClient: client has no server connection yet -- not calling"); return false; }
    const uintptr_t fn = kFoEngAddClient;
    uint32_t result = 0xDEADBEEF, savedEsp = 0, t = type, sz = size;
    const void* data = blob;
    __try {
        __asm {
            mov savedEsp, esp
            push sz
            push data
            push t
            mov ecx, mgr
            call fn
            mov result, eax
            mov esp, savedEsp
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[Bot] AddClient: EXCEPTION 0x%08X inside the engine call", (unsigned)GetExceptionCode());
        return false;
    }
    Log("[Bot] AddClient(type=%u, size=%u) returned %u (0 = LT_OK)", type, size, result);
    return result == 0;
}


// ---------------------------------------------------------------------------------------------
// Scoreboard diagnostics (2026-11-15). Always on (cheap, two log bursts per match). Answers:
//  * did GameClient send its client-info message 0x67 (roster state +0x1C: 0 none, 2 sent, 3 server replied 0x7F)?
//  * does GameClient's player-object list (DAT_1049EBB0, next @ +0x84C) contain anything? (filled by the
//    server->client MID_PLAYER_INFO message 0x6D: "MID_PI_JOIN/EXIST - Adding client")
// kFoGhidraGameClientBase (0x10000000) is already defined in fo_world.inc
static const uintptr_t kFoGcPlayerListHead = 0x1049EBB0;   // CPlayerInfo* first
static const uintptr_t kFoGcRosterPtr      = 0x104A7904;   // ClientConnectionMgr*  (state u32 @ +0x1C + i*0x3C)
static const uintptr_t kFoGcUiSingleton    = 0x104BBD58;   // FUN_10381cd0() result; byte @ +0x220 gates info sends

static int FoScoreListCount() {
    HMODULE hgc = GetModuleHandleA("GameClient.dll");
    if (!hgc) return -1;
    const uintptr_t d = (uintptr_t)hgc - kFoGhidraGameClientBase;
    uint32_t node = 0; if (!FoRd32(kFoGcPlayerListHead + d, &node)) return -2;
    int n = 0;
    while (node && n < 32) { uint32_t nx = 0; if (!FoRd32(node + 0x84C, &nx)) break; node = nx; n++; }
    return n;
}

static void FoScoreDiagDump(const char* tag) {
    HMODULE hgc = GetModuleHandleA("GameClient.dll");
    if (!hgc) { Log("[ScoreDiag] %s: GameClient.dll not loaded", tag); return; }
    const uintptr_t gc = (uintptr_t)hgc, d = gc - kFoGhidraGameClientBase;
    uint8_t flag = 0xFF; FoRd8(kFoGcUiSingleton + d + 0x220, &flag);
    uint32_t roster = 0; FoRd32(kFoGcRosterPtr + d, &roster);
    Log("[ScoreDiag] %s: ui+0x220=%u rosterMgr=0x%08X", tag, flag, roster);
    {   // RequestPlayerInfo (GameClient 0x10092660) gates: sd!=0, DAT_104A6F81==0, *(DAT_104B3890+0x284)!=8
        uint8_t g81 = 0xFF; FoRd8(0x104A6F81 + d, &g81);
        uint32_t p3890 = 0, v284 = 0xFFFFFFFF; FoRd32(0x104B3890 + d, &p3890); if (p3890) FoRd32(p3890 + 0x284, &v284);
        uint8_t me = 0xFF; me = g_ServerDataBuffer[0xEE8]; const uint32_t lead = *reinterpret_cast<const uint32_t*>(&g_ServerDataBuffer[0x44C]);
        Log("[ScoreDiag] %s: gates DAT_104A6F81=%u (need 0)  *(DAT_104B3890+0x284)=%u (need !=8)  sd+0xEE8(me)=%u sd+0x44C(leader)=%u", tag, g81, v284, me, lead);
    }
    for (int i = 0; roster && i < 4; i++) {
        uint32_t st = 0xFFFFFFFF, b0 = 0; FoRd32(roster + 0x1C + i * 0x3C, &st); FoRd32(roster + 0x18 + i * 0x3C, &b0);
        Log("[ScoreDiag]   roster[%d]: state(+0x1C)=%u  dword(+0x18)=0x%08X", i, st, b0);
    }
    uint32_t node = 0; FoRd32(kFoGcPlayerListHead + d, &node);
    int n = 0;
    for (; node && n < 16; n++) {
        uint8_t idx = 0xFF, t24 = 0, t25 = 0, t26 = 0, ui = 0xFF; uint32_t nx = 0;
        FoRd8(node + 2, &idx); FoRd8(node + 0x24, &t24); FoRd8(node + 0x25, &t25); FoRd8(node + 0x26, &t26);
        FoRd8(node + 0x632, &ui); FoRd32(node + 0x84C, &nx);
        char hx[3 * 0x60 + 1]; hx[0] = 0;
        for (int k = 0; k < 0x60; k++) { uint8_t v = 0; FoRd8(node + k, &v); char tmp[4]; _snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "%02X ", v); strcat_s(hx, sizeof(hx), tmp); }
        uint8_t b27 = 0, b28 = 0, b29 = 0, b631 = 0; uint16_t sc = 0; uint8_t lo = 0, hi = 0;
        FoRd8(node + 0x27, &b27); FoRd8(node + 0x28, &b28); FoRd8(node + 0x29, &b29); FoRd8(node + 0x631, &b631);
        if (FoRd8(node + 0x52, &lo) && FoRd8(node + 0x53, &hi)) sc = (uint16_t)(lo | (hi << 8));
        Log("[ScoreDiag]   playerObj[%d]=0x%08X id(+2)=%u team/grade(+24..26)=%u/%u/%u score(+27..29,+52)=%u/%u/%u/%u userIdx(+0x632)=%u b631=%u", n, node, idx, t24, t25, t26, b27, b28, b29, sc, ui, b631);
        Log("[ScoreDiag]   playerObj[%d] bytes 0x00..0x5F: %s", n, hx);
        node = nx;
    }
    Log("[ScoreDiag] %s: player-object list has %d entr%s", tag, n, n == 1 ? "y" : "ies");
}


// ---------------------------------------------------------------------------------------------
// Scoreboard fix-up (2026-11-15). The in-match Tab board (mp.gfx HUD.CMPGameStatusBoard.DisplayOriginalMode) lists only
// players with m_bAlive && team in {1 ARMACHAM, 2 TASKFORCE} && grade != 2 (observer). GameClient's player-info object
// (created by MID_PLAYER_INFO 0x6D) is passed to Flash by FUN_10090270 / FUN_1008f750 as:
//   team = obj+0x25, level = obj+0x26, grade = obj+0x24, marks = +0x48/+0x4A/+0x4C, userIndex = obj+0x632,
//   kills = +0x27, assist = +0x28, deaths = +0x29, mission = u16 +0x52, bRespawn/alive = +0x54.
// Our dump showed team (+0x25) == 0, so the row was filtered out. The team is normally assigned later by a server team
// message that our offline host never produces -> set it here for the local player.
static bool FoWr8(uintptr_t addr, uint8_t v) {
    __try { *reinterpret_cast<volatile uint8_t*>(addr) = v; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// Team (GameServer GameClientData+0x8C5, 0 = default) of the remote player with the given userIdx -> scoreboard team 1 ARMACHAM / 2 TASKFORCE.
static bool FoGsTeamByUserIdx(uint8_t userIdx, uint8_t* teamOut) {
    HMODULE gs = GetModuleHandleA("GameServer.dll"); if (!gs) return false;
    uint32_t mgr = 0, first = 0, last = 0;
    if (!FoRd32((uintptr_t)gs + (kFoGhidraGsConnMgrPtr - kFoGhidraGameServerBase), &mgr) || !mgr) return false;
    FoRd32(mgr + 4, &first); FoRd32(mgr + 8, &last);
    for (uint32_t p = first; p && p < last && p - first < 0x80; p += 4) {
        uint32_t gcd = 0; uint8_t ui = 0xFF, tm = 0;
        FoRd32(p, &gcd); if (!gcd) continue;
        FoRd8(gcd + 0x8C4, &ui); if (ui != userIdx) continue;
        FoRd8(gcd + 0x8C5, &tm);
        *teamOut = (tm == 1) ? 1 : 2;   // server team index = (raw in {1,2}) ? raw-1 : 1 (0x67 handler); scoreboard team = index+1
        return true;
    }
    return false;
}
static void FoScoreFixupTick() {
    static DWORD s_next = 0; static bool s_logged = false;
    if (!g_FoMatchActive) { s_logged = false; return; }
    const DWORD now = GetTickCount();
    if ((int)(now - s_next) < 0) return;
    s_next = now + 500;
    HMODULE hgc = GetModuleHandleA("GameClient.dll");
    if (!hgc) return;
    const uintptr_t d = (uintptr_t)hgc - kFoGhidraGameClientBase;
    const uint8_t me = SD8(0xEE8);
    uint8_t team = (g_FoMyTeam == 1 || g_FoMyTeam == 2) ? (uint8_t)g_FoMyTeam : 1;
    { uint8_t st = 0; if (FoGsTeamByUserIdx(me, &st)) team = st; }   // the host plays on the server's team index for its raw team 0
    uint32_t node = 0; FoRd32(kFoGcPlayerListHead + d, &node);
    for (int n = 0; node && n < 16; n++) {
        uint8_t ui = 0xFF, t = 0xFF, alive = 0xFF, grade = 0xFF; uint32_t nx = 0;
        FoRd8(node + 0x632, &ui); FoRd8(node + 0x25, &t); FoRd8(node + 0x54, &alive); FoRd8(node + 0x24, &grade); FoRd32(node + 0x84C, &nx);
        if (ui != me && ui != 0xFF) {   // bots (network clients): team from the server side, alive, never an observer
            uint8_t tm = 0;
            if (FoGsTeamByUserIdx(ui, &tm)) {
                bool ch = false;
                if (t != tm)    { FoWr8(node + 0x25, tm); ch = true; }
                if (alive != 1) { FoWr8(node + 0x54, 1);  ch = true; }
                if (grade == 2) { FoWr8(node + 0x24, 1);  ch = true; }
                {   // server-team-index byte of the info node (+0x26, copied by CClientInfoMgr::AddClient from the info struct together with grade/team): dump + set idx = scoreboard team - 1
                    static uint32_t s_nd = 0; uint8_t b26 = 0xFF; FoRd8(node + 0x26, &b26);
                    if (!(s_nd & (1u << (ui & 31)))) { s_nd |= 1u << (ui & 31); uint8_t nb[16]; for (int k = 0; k < 16; k++) { nb[k] = 0xFF; FoRd8(node + 0x20 + k, &nb[k]); }
                        Log("[Node] bot ui=%u node+0x20: %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X (want +0x26=%u)", (unsigned)ui, nb[0], nb[1], nb[2], nb[3], nb[4], nb[5], nb[6], nb[7], nb[8], nb[9], nb[10], nb[11], nb[12], nb[13], nb[14], nb[15], (unsigned)(tm - 1)); }
                }
                static uint32_t s_seen = 0;
                if (ch && !(s_seen & (1u << (ui & 31)))) { s_seen |= 1u << (ui & 31); Log("[ScoreFix] bot userIdx=%u obj 0x%08X: team %u->%u, alive %u->1", (unsigned)ui, node, t, tm, alive); }
            }
        }
        if (ui == me) {
            {   static bool s_nl = false; uint8_t b26 = 0xFF; FoRd8(node + 0x26, &b26);
                if (!s_nl) { s_nl = true; uint8_t nb[16]; for (int k = 0; k < 16; k++) { nb[k] = 0xFF; FoRd8(node + 0x20 + k, &nb[k]); }
                    Log("[Node] LOCAL ui=%u node+0x20: %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X (want +0x26=%u)", (unsigned)ui, nb[0], nb[1], nb[2], nb[3], nb[4], nb[5], nb[6], nb[7], nb[8], nb[9], nb[10], nb[11], nb[12], nb[13], nb[14], nb[15], (unsigned)(team - 1)); }
            }
            bool ch = false;
            if (t != team)  { FoWr8(node + 0x25, team); ch = true; }
            if (alive != 1) { FoWr8(node + 0x54, 1);    ch = true; }
            if (grade == 2) { FoWr8(node + 0x24, 1);    ch = true; }   // never an observer
            if (ch && !s_logged) { s_logged = true; Log("[ScoreFix] local player-info obj 0x%08X: team %u->%u, alive %u->1, grade %u", node, t, team, alive, grade); }
        }
        node = nx;
    }
}


// ---------------------------------------------------------------------------------------------
// Network diag (2026-11-15): locate the engine's CUDPDriver instance (vtable 0x006E4578 in Engine.exe, fixed base) so
// the headless bot client knows what to talk to: the 16-byte session GUID the driver compares in query/conn-request
// packets (driver+0x158), the listening socket (+0x1A4, port via getsockname), max connections (+0x1C8).
// See docs/bot_network_client.md for the protocol notes.
typedef int (WINAPI *FoGetSockNameFn)(uintptr_t s, void* addr, int* len);
static uintptr_t g_FoUdpDrv = 0;
static void FoNetDiagDump(const char* tag) {
    SYSTEM_INFO si; GetSystemInfo(&si);
    uintptr_t p = (uintptr_t)si.lpMinimumApplicationAddress;
    const uintptr_t maxp = (uintptr_t)si.lpMaximumApplicationAddress;
    int hits = 0; DWORD t0 = GetTickCount();
    while (p < maxp && hits < 4 && GetTickCount() - t0 < 4000) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery((void*)p, &mbi, sizeof(mbi))) break;
        const uintptr_t base = (uintptr_t)mbi.BaseAddress, size = mbi.RegionSize;
        const bool rw = (mbi.State == MEM_COMMIT) && (mbi.Protect == PAGE_READWRITE || mbi.Protect == PAGE_EXECUTE_READWRITE || mbi.Protect == PAGE_WRITECOPY);
        if (rw && !(mbi.Protect & PAGE_GUARD)) {
            __try {
                for (uintptr_t a = base; a + 4 <= base + size && hits < 4; a += 4) {
                    if (*reinterpret_cast<const uint32_t*>(a) != 0x006E4578u) continue;
                    hits++; if (hits == 1) g_FoUdpDrv = a;
                    uint32_t sock = 0, maxc = 0, namep = 0; uint8_t guid[16] = {0};
                    FoRd32(a + 0x1A4, &sock); FoRd32(a + 0x1C8, &maxc); FoRd32(a + 0x1CC, &namep);
                    for (int i = 0; i < 16; i++) FoRd8(a + 0x158 + i, &guid[i]);
                    char hx[64] = {0};
                    for (int i = 0; i < 16; i++) { char tmp[4]; _snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "%02X", guid[i]); strcat_s(hx, sizeof(hx), tmp); }
                    unsigned port = 0; char ip[32] = "?";
                    HMODULE ws = GetModuleHandleA("wsock32.dll"); if (!ws) ws = GetModuleHandleA("ws2_32.dll");
                    FoGetSockNameFn gsn = ws ? (FoGetSockNameFn)GetProcAddress(ws, "getsockname") : nullptr;
                    if (gsn && sock) { uint8_t sa[16] = {0}; int len = 16; if (gsn(sock, sa, &len) == 0) { port = (sa[2] << 8) | sa[3]; _snprintf_s(ip, sizeof(ip), _TRUNCATE, "%u.%u.%u.%u", sa[4], sa[5], sa[6], sa[7]); } }
                    Log("[NetDiag] %s: CUDPDriver @0x%08X socket=0x%X bound=%s:%u maxConn(+0x1C8)=%u GUID(+0x158)=%s", tag, (unsigned)a, sock, ip, port, maxc, hx);
                    uint8_t raw[0x40]; for (int i = 0; i < 0x40; i++) FoRd8(a + 0x150 + i, &raw[i]);
                    char hx2[3 * 0x40 + 1]; hx2[0] = 0; for (int i = 0; i < 0x40; i++) { char tmp[4]; _snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "%02X ", raw[i]); strcat_s(hx2, sizeof(hx2), tmp); }
                    Log("[NetDiag]   +0x150..0x18F: %s", hx2);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        p = base + size;
    }
    if (!hits) Log("[NetDiag] %s: no CUDPDriver instance found (scan %lu ms)", tag, (unsigned long)(GetTickCount() - t0));
}

// Watches the UDP driver's connection list (driver+0x1F0 sentinel / +0x1F4 first, node->next at +4) and the engine
// client list every 2 s from match+10 s to +50 s: shows whether the headless bot (tools/fobot) got a connection/client.
static void FoNetWatchTick(DWORD age) {
    static DWORD s_last = 0;
    if (!g_FoUdpDrv || age < 10000 || age > 50000) return;
    if (age - s_last < 2000) return;
    s_last = age;
    int conns = 0; uint32_t node = 0; FoRd32(g_FoUdpDrv + 500, &node);
    const uint32_t end = (uint32_t)g_FoUdpDrv + 0x1F0;
    while (node && node != end && conns < 32) { uint32_t nx = 0; if (!FoRd32(node + 4, &nx)) break; node = nx; conns++; }
    uint32_t srv = 0, cnt = 0; FoRd32(kFoEngServerMgrPtr, &srv); if (srv) FoRd32(srv + 0x490, &cnt);
    static int s_prevConns = -1; static uint32_t s_prevCnt = 0xFFFFFFFF;
    if (conns != s_prevConns || cnt != s_prevCnt) {
        s_prevConns = conns; s_prevCnt = cnt;
        Log("[NetWatch] t=%lus: UDP connections=%d engine clients=%u", (unsigned long)(age / 1000), conns, cnt);
        if (cnt > 1) FoBotDumpState("netwatch");
    }
}

// ---------------------------------------------------------------------------------------------
// Winsock tap (2026-11-15): IAT hooks on Engine.exe's WSOCK32 sendto/recvfrom, logging the first datagrams of the
// engine's UDP driver (the headless bot client talks to it). Installed once, from FoScoreDiagTick when a match runs.
typedef int (WINAPI *FoSendToFn)(uintptr_t, const char*, int, int, const void*, int);
typedef int (WINAPI *FoRecvFromFn)(uintptr_t, char*, int, int, void*, int*);
static FoSendToFn   g_FoOrigSendTo = nullptr;
static FoRecvFromFn g_FoOrigRecvFrom = nullptr;
static volatile LONG g_FoUdpLogCount = 0;

static void FoUdpLogPacket(const char* dir, const char* buf, int len, const void* sa) {
    if (len <= 0 || InterlockedIncrement(&g_FoUdpLogCount) > 400) return;
    const uint8_t* a = reinterpret_cast<const uint8_t*>(sa);
    char ep[40] = "?";
    if (a) _snprintf_s(ep, sizeof(ep), _TRUNCATE, "%u.%u.%u.%u:%u", a[4], a[5], a[6], a[7], (a[2] << 8) | a[3]);
    char hx[3 * 64 + 1]; hx[0] = 0;
    for (int i = 0; i < len && i < 64; i++) { char tmp[4]; _snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "%02X ", (uint8_t)buf[i]); strcat_s(hx, sizeof(hx), tmp); }
    Log("[Udp] %s %d bytes %s %s%s", dir, len, dir[0] == 'S' ? "to" : "from", ep, len > 64 ? " (first 64 shown)" : "");
    Log("[Udp]   %s", hx);
}
static int WINAPI FoHkSendTo(uintptr_t s, const char* buf, int len, int flags, const void* to, int tolen) {
    const int r = g_FoOrigSendTo(s, buf, len, flags, to, tolen);
    FoUdpLogPacket("SEND", buf, len, to);
    return r;
}
static int WINAPI FoHkRecvFrom(uintptr_t s, char* buf, int len, int flags, void* from, int* fromlen) {
    const int r = g_FoOrigRecvFrom(s, buf, len, flags, from, fromlen);
    if (r > 0) FoUdpLogPacket("RECV", buf, r, from);
    return r;
}
static void FoNetHookInstall() {
    static bool s_done = false; if (s_done) return; s_done = true;
    uint8_t* base = reinterpret_cast<uint8_t*>(GetModuleHandleA(nullptr));
    __try {
        const IMAGE_DOS_HEADER* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const IMAGE_NT_HEADERS* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
        const IMAGE_DATA_DIRECTORY dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        const IMAGE_IMPORT_DESCRIPTOR* imp = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dd.VirtualAddress);
        // Resolve the real wsock32 export addresses (ordinals 17 = recvfrom, 20 = sendto) and look for those values in
        // the IAT slots of Engine.exe's WSOCK32 import descriptor (works whether or not a name table exists).
        HMODULE hws = GetModuleHandleA("wsock32.dll");
        const uintptr_t aSend = hws ? (uintptr_t)GetProcAddress(hws, MAKEINTRESOURCEA(20)) : 0;
        const uintptr_t aRecv = hws ? (uintptr_t)GetProcAddress(hws, MAKEINTRESOURCEA(17)) : 0;
        IMAGE_THUNK_DATA* slotSend = nullptr; IMAGE_THUNK_DATA* slotRecv = nullptr;
        char mod[MAX_PATH] = {0}; GetModuleFileNameA(nullptr, mod, MAX_PATH);
        int ndesc = 0; bool sawWs = false;
        for (; imp->Name; imp++) {
            ndesc++;
            if (_stricmp(reinterpret_cast<const char*>(base + imp->Name), "WSOCK32.dll") != 0) continue;
            sawWs = true;
            IMAGE_THUNK_DATA* addrT = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
            for (; addrT->u1.Function; addrT++) {
                if (aSend && addrT->u1.Function == aSend) slotSend = addrT;
                else if (aRecv && addrT->u1.Function == aRecv) slotRecv = addrT;
            }
        }
        Log("[Udp] tap: module=%s base=%p descriptors=%d WSOCK32 import=%d wsock32.dll=%p sendto=%08X recvfrom=%08X", mod, (void*)base, ndesc, sawWs ? 1 : 0, (void*)hws, (unsigned)aSend, (unsigned)aRecv);
        if (!slotSend || !slotRecv) { Log("[Udp] Winsock tap: sendto/recvfrom import slots not found (send=%p recv=%p)", (void*)slotSend, (void*)slotRecv); return; }
        g_FoOrigSendTo = (FoSendToFn)slotSend->u1.Function;
        g_FoOrigRecvFrom = (FoRecvFromFn)slotRecv->u1.Function;
        DWORD old = 0;
        if (!VirtualProtect(&slotSend->u1.Function, sizeof(void*), PAGE_READWRITE, &old)) { Log("[Udp] Winsock tap: VirtualProtect failed"); return; }
        slotSend->u1.Function = (ULONG_PTR)&FoHkSendTo; VirtualProtect(&slotSend->u1.Function, sizeof(void*), old, &old);
        if (!VirtualProtect(&slotRecv->u1.Function, sizeof(void*), PAGE_READWRITE, &old)) { slotSend->u1.Function = (ULONG_PTR)g_FoOrigSendTo; Log("[Udp] Winsock tap: VirtualProtect failed (recv)"); return; }
        slotRecv->u1.Function = (ULONG_PTR)&FoHkRecvFrom; VirtualProtect(&slotRecv->u1.Function, sizeof(void*), old, &old);
        Log("[Udp] Winsock tap installed -- Engine.exe sendto/recvfrom are logged (first 400 datagrams)");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[Udp] Winsock tap: exception while patching the import table");
    }
}


// ---------------------------------------------------------------------------------------------
// CNetMgr::SendPacket tap (2026-11-15): inline detour of Engine.exe 0x441892 (__thiscall, ecx=CNetMgr, stack: packet*, conn*,
// flags; ret 0xC; prologue push ebp / mov ebp,esp / sub esp,1Ch = 6 bytes). EVERY engine-level message of the process goes
// through it -- the host's own client<->server handshake included -- so this captures the exact bit layout of what a real client
// sends/receives (the bot has to reproduce it). Packet object: [+8] = size in bits. The bits are read back with the engine's own
// reader (0x40E0FE copy-ctor, 0x409F84 seek, 0x444A18 ReadBits, 0x444BDA release).
typedef void*    (__thiscall *FoPktCopyFn)(void* self, const void* src);
typedef void     (__thiscall *FoPktSeekFn)(void* self, uint32_t pos);
#include "fo_anim.inc"           // animation tables from the game's model files, weapon -> animation set, what the players hold
// The host's own animation trackers are only LOOKED AT (log, to check the tables read from the game files against a real client):
// nothing of it is stored for the bots -- they choose their animations themselves (fo_ai.inc).
static void FoHostAnimSet(int id, int ws, int anim, int loop, int hasRate, uint32_t rate) {
    (void)ws; (void)loop; (void)hasRate; (void)rate;
    if (id == 0xFF || anim < 0) return;
    static int s_last[2] = {-1, -1}; static int s_log = 0;
    const int k = (id == kFoTrkUpper) ? 1 : 0;
    if (s_last[k] == anim || s_log >= 60) return;
    s_last[k] = anim; s_log++;
    const FoAnimTab& m = g_FoAnimTab[0]; const FoAnimTab& f = g_FoAnimTab[1];
    Log("[HostAnim] tracker %d -> animation %d = \"%s\" in the male list / \"%s\" in the female list", id, anim,
        (m.state == 1 && (size_t)anim < m.names.size()) ? m.names[(size_t)anim].c_str() : "?", (f.state == 1 && (size_t)anim < f.names.size()) ? f.names[(size_t)anim].c_str() : "?");
}
static int g_FoHostAnimTail = 24;
static void FoHostAnimObserve(bool, float) {}
typedef uint32_t (__thiscall *FoPktReadFn)(void* self, uint32_t n);
typedef void     (__thiscall *FoPktFreeFn)(void* self);
static void* g_FoSendPktTramp = nullptr;
static volatile LONG g_FoPktCount = 0;

static void __cdecl FoSendPacketLog(void* mgr, const void* pkt, void* conn, uint32_t flags) {
    if (!pkt) return;
    if (g_FoPktCount > 1500) return;
    __try {
        const uint32_t bits = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(pkt) + 8);
        char hx[3 * 700 + 8];
        hx[0] = 0;
        uint32_t rd[8] = {0};
        if (bits && bits < 200000) {
            reinterpret_cast<FoPktCopyFn>(0x0040E0FE)(rd, pkt);
            reinterpret_cast<FoPktSeekFn>(0x00409F84)(rd, 0);
            // filter the per-frame world-object flood: engine ids 8/10/15 (server->client object data) and client msg 0x64
            const uint32_t head = reinterpret_cast<FoPktReadFn>(0x00444A18)(rd, bits >= 16 ? 16 : bits);
            const uint32_t id5 = head & 0x1F, id4 = head & 0xF;
            const uint32_t gidC = (head >> 6) & 0xFF;      // client->server: 4b id, 2b type, 8b game id
            // only the host's own client->server game messages (engine id 11), without the per-frame 0x64 update: fire/hit/damage
            // messages show up here (the old unfiltered log was used up by the join flood to the bots)
            bool skip = !(id4 == 11);
            if (id4 == 11 && gidC == 0x64) {
                skip = true;
                // host clock for the bot: ts = GetTickCount() - origin (origin = tick - ts of the host's own 0x64 messages)
                static DWORD s_lastClk = 0;
                const DWORD nowT = GetTickCount();
                static uint8_t s_flSeen[32];
                if (bits >= 46) {   // every update of the host is read: its animation state only arrives as changes
                    #define FO_RD(n) (reinterpret_cast<FoPktReadFn>(0x00444A18)(rd, (n)))
                    uint32_t ts = (head >> 14) | (FO_RD(30) << 2);
                    if (nowT - s_lastClk > 500) { s_lastClk = nowT; g_FoClkOrigin = nowT - ts; InterlockedExchange(&g_FoClkValid, 1); }   // in-process bots stay on the match clock
                    // update flags (GameServer 0x1016EC50): 0x01 (+0x02 = value), 0x04 + 1 bit, 0x08 camera block (0x1015C9D0),
                    // 0x10 animation trackers (0x1016CB90), 0x20 movement (0x1015AC90)
                    if (bits >= 54) {
                        const uint32_t fl = FO_RD(8) & 0xFF; uint32_t used = 54;
                        if (!(s_flSeen[fl >> 3] & (1u << (fl & 7)))) { s_flSeen[fl >> 3] |= (uint8_t)(1u << (fl & 7)); Log("[HostUpd] first update with flags=0x%02X (%u bits)", fl, bits); }
                        if (fl & 0x04) { FO_RD(1); used += 1; }
                        char blk[130]; blk[0] = 0; bool ok = true;
                        if (fl & 0x08) {
                            if (bits >= used + 121) { for (int k = 0; k < 121; k++) blk[k] = (char)('0' + (FO_RD(1) & 1)); blk[121] = 0; used += 121; if (blk[7] == '1') ok = false; /* short rotation form: not expected from the host */ }
                            else ok = false;
                        }
                        if (ok && (fl & 0x10)) {   // animation part: u8 count, per tracker {u8 id, [u16 weight set], 1 bit [u16 anim, 1 bit [u16], 1 bit [u32 time], 1 bit loop, 1 bit [u32 rate]]}, u8, 1 bit, 1 bit
                            const uint32_t cnt = FO_RD(8) & 0xFF; used += 8;
                            for (uint32_t t = 0; t < cnt && ok; t++) {
                                if (bits < used + 9) { ok = false; break; }
                                const uint32_t id = FO_RD(8) & 0xFF; used += 8; int ws = -1, anim = -1, loop = -1, hasRate = 0; uint32_t rate = 0;
                                if (id != 0xFF) { ws = (int)(FO_RD(16) & 0xFFFF); used += 16; }
                                const uint32_t ch = FO_RD(1) & 1; used += 1;
                                if (ch) {
                                    anim = (int)(FO_RD(16) & 0xFFFF); used += 16;
                                    if (FO_RD(1) & 1) { FO_RD(16); used += 16; } used += 1;
                                    if (FO_RD(1) & 1) { FO_RD(16); FO_RD(16); used += 32; } used += 1;
                                    loop = (int)(FO_RD(1) & 1); used += 1;
                                    if (FO_RD(1) & 1) { const uint32_t lo = FO_RD(16) & 0xFFFF, hi = FO_RD(16) & 0xFFFF; rate = lo | (hi << 16); hasRate = 1; used += 32; } used += 1;
                                }
                                if (used > bits) { ok = false; break; }
                                FoHostAnimSet((int)id, ws, anim, loop, hasRate, rate);
                            }
                            if (ok) { g_FoHostAnimTail = (int)(FO_RD(8) & 0xFF); FO_RD(1); FO_RD(1); used += 10; }
                        }
                        float speed = 0; bool haveMv = false;
                        if (ok && (fl & 0x20) && bits >= used + 200) {   // movement part: code, position, velocity
                            uint32_t mvw[7]; mvw[0] = FO_RD(8) & 0xFF;
                            for (int k = 1; k < 7; k++) { const uint32_t lo = FO_RD(16) & 0xFFFF, hi = FO_RD(16) & 0xFFFF; mvw[k] = lo | (hi << 16); }
                            float mf[6]; memcpy(mf, &mvw[1], sizeof(mf)); speed = sqrtf(mf[3] * mf[3] + mf[5] * mf[5]); haveMv = true;
                        }
                        if (ok) FoHostAnimObserve(haveMv, speed);
                        if (ok && blk[0]) {
                            static int s_hbLogged = 0;
                            if (!(fl & 0x20) || !g_FoHostBlkValid) {   // a standing sample (no movement part) = the idle block
                                const LONG ni = (g_FoHostBlkIdx + 1) & 1; memcpy(g_FoHostBlkBuf[ni], blk, 122); InterlockedExchange(&g_FoHostBlkIdx, ni); InterlockedExchange(&g_FoHostBlkValid, 1);
                            }
                            if (fl & 0x20) { memcpy(g_FoHostMoveBlk, blk, 122); InterlockedExchange(&g_FoHostMoveBlkValid, 1); }
                            if (s_hbLogged < 20) { s_hbLogged++; Log("[HostBlk] flags=0x%02X bits=%u block=%s%s", fl, bits, blk, (fl & 0x20) ? " (moving)" : " (standing)"); }
                        }
                    }
                    #undef FO_RD
                }
            }
            if (skip) { if (rd[0]) reinterpret_cast<FoPktFreeFn>(0x00444BDA)(reinterpret_cast<void*>(rd[0])); return; }
            // the iterator cannot be rewound with the seek call alone (pos lives in the reader copy) -> rebuild the reader
            if (rd[0]) reinterpret_cast<FoPktFreeFn>(0x00444BDA)(reinterpret_cast<void*>(rd[0]));
            memset(rd, 0, sizeof(rd));
            reinterpret_cast<FoPktCopyFn>(0x0040E0FE)(rd, pkt);
            reinterpret_cast<FoPktSeekFn>(0x00409F84)(rd, 0);
            uint32_t nb = bits / 8;
            for (uint32_t i = 0; i < nb && i < 700; i++) {
                const uint32_t v = reinterpret_cast<FoPktReadFn>(0x00444A18)(rd, 8) & 0xFF;
                char t[4]; _snprintf_s(t, sizeof(t), _TRUNCATE, "%02x ", v); strcat_s(hx, sizeof(hx), t);
            }
            if (bits % 8 && nb < 700) {
                const uint32_t v = reinterpret_cast<FoPktReadFn>(0x00444A18)(rd, bits % 8) & 0xFF;
                char t[8]; _snprintf_s(t, sizeof(t), _TRUNCATE, "|%02x", v); strcat_s(hx, sizeof(hx), t);
            }
            if (rd[0]) reinterpret_cast<FoPktFreeFn>(0x00444BDA)(reinterpret_cast<void*>(rd[0]));
        }
        const LONG n = InterlockedIncrement(&g_FoPktCount);
        Log("[Pkt] #%ld t=%lu conn=%p flags=%u bits=%u : %s%s", n, (unsigned long)GetTickCount(), conn, flags, bits, hx, bits / 8 > 700 ? " ..." : "");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[Pkt] exception while dumping packet %p", pkt);
    }
}

static __declspec(naked) void FoSendPacketHook() {
    __asm {
        pushad
        push dword ptr [esp + 0x2C]     // flags
        push dword ptr [esp + 0x2C]     // conn
        push dword ptr [esp + 0x2C]     // packet
        push ecx                        // CNetMgr*
        call FoSendPacketLog
        add esp, 16
        popad
        jmp dword ptr [g_FoSendPktTramp]
    }
}

// ---------------------------------------------------------------------------------------------
// Tap on the engine interface method used by GameServer's F5/4 (connection key) check:
//   Engine.exe 0x650328 (vtbl 0x703AE0 +0x2C): result = readU32(stream) ^ G(*arg2); GameServer expects result == arg3.
//   G(x) = ((0xDEADFACE >> (32-n)) - (0x21520532 << n)) ^ x, n = x & 15.  Logs the arguments so the bot's reply
//   (expected ^ G(*arg2)) can be derived.
static void* g_FoIfTramp = nullptr;
static uint32_t FoIfG(uint32_t x) {
    uint32_t n = x & 0xF;
    uint32_t a = (n == 0) ? 0xDEADFACEu : (0xDEADFACEu >> (32 - n));
    return (a - (0x21520532u << n)) ^ x;
}
static void __cdecl FoIfLog(uint32_t arg1, uint32_t arg2, uint32_t arg3) {
    uint32_t a = 0; bool ok = FoRd32(arg2, &a);
    uint32_t srv = 0, x = 0; FoRd32(0x007736B4, &srv); if (srv) FoRd32(srv + 0x7E0, &x);   // ILTServer vtbl+0x1b4 (Engine 0x459D4C) returns server+0x7E0
    Log("[If2c] stream=0x%08X arg2=0x%08X *arg2=0x%08X(%s) expected(arg3)=0x%08X G(*arg2)=0x%08X => needed reply=0x%08X | server+0x7E0=0x%08X => F5/10-style reply=0x%08X",
        arg1, arg2, a, ok ? "ok" : "unreadable", arg3, FoIfG(a), arg3 ^ FoIfG(a), x, (FoIfG(a) ^ a) ^ arg3 ^ x);   // callee = K(n) ^ arg3 ^ <32 bits read from the stream>; must equal server+0x7E0
}
static __declspec(naked) void FoIfHook() {
    __asm {
        pushad
        push dword ptr [esp + 0x2C]     // arg3
        push dword ptr [esp + 0x2C]     // arg2
        push dword ptr [esp + 0x2C]     // arg1
        call FoIfLog
        add esp, 12
        popad
        jmp dword ptr [g_FoIfTramp]
    }
}
static void FoIfHookInstall() {
    static bool s_done = false; if (s_done) return; s_done = true;
    uint8_t* fn = reinterpret_cast<uint8_t*>(0x00650328);
    __try {
        static const uint8_t kProlog[5] = {0x8B, 0x44, 0x24, 0x08, 0x56};
        if (memcmp(fn, kProlog, 5) != 0) { Log("[If2c] prologue mismatch -- tap NOT installed"); return; }
        uint8_t* tr = reinterpret_cast<uint8_t*>(VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!tr) { Log("[If2c] VirtualAlloc failed"); return; }
        memcpy(tr, fn, 5);
        tr[5] = 0xE9; *reinterpret_cast<int32_t*>(tr + 6) = (int32_t)((uintptr_t)(fn + 5) - (uintptr_t)(tr + 10));
        g_FoIfTramp = tr;
        DWORD old = 0;
        if (!VirtualProtect(fn, 8, PAGE_EXECUTE_READWRITE, &old)) { Log("[If2c] VirtualProtect failed"); return; }
        fn[0] = 0xE9; *reinterpret_cast<int32_t*>(fn + 1) = (int32_t)((uintptr_t)&FoIfHook - (uintptr_t)(fn + 5));
        VirtualProtect(fn, 8, old, &old);
        FlushInstructionCache(GetCurrentProcess(), fn, 8);
        Log("[If2c] key-check tap installed at Engine.exe+0x250328");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[If2c] exception while installing the tap");
    }
}

// ---------------------------------------------------------------------------------------------
// Engine.exe server-side client state taps (2026-11-15): why do the bot's engine clients stay in state 2?
//   0x45277d OnConnectStagePacket (client msg id 9 "world loaded"): sender+0x1C must be 1 -> set to 2
//   0x451ebc per-tick client update (state 1 -> request in-world, state 2 -> FUN_00451c95)
//   0x451c95 "enter world": needs conn+0x1C == 2 or client flags & 2, then ServerShell::OnClientEnterWorld -> state 3
//   0x4526d4 client msg id 7 (bandwidth + object acks)
// Each hook copies the first 5 prologue bytes to a trampoline; logs are throttled per client signature.
static uint32_t g_FoEngSig[4][64];
static void FoEngClientLog(const char* tag, int slot, uint32_t client) {
    uint32_t conn = 0, flags = 0; uint8_t id = 0xFF, st = 0xFF;
    FoRd8(client + 0x20, &id); FoRd8(client + 0x21, &st); FoRd32(client + 0x24, &flags); FoRd32(client + 0x38, &conn);
    uint32_t stage = 0xFFFFFFFF; if (conn) FoRd32(conn + 0x1C, &stage);
    uint8_t f3c = 0, f3d = 0; FoRd8(client + 0x3c, &f3c); FoRd8(client + 0x3d, &f3d);
    uint32_t sig = (uint32_t)st | ((stage & 0xFF) << 8) | ((flags & 0xFF) << 16) | ((uint32_t)(f3c & 1) << 29) | ((uint32_t)(f3d & 1) << 30) | 1u << 31;
    if (id >= 64) return;
    if (g_FoEngSig[slot][id] == sig) return;
    g_FoEngSig[slot][id] = sig;
    Log("[EngTap] %s client#%u state=%u flags=0x%02X conn=0x%08X conn.stage(+0x1C)=%u disc(+3C)=%u kick(+3D)=%u", tag, id, st, flags, conn, stage, f3c, f3d);
}
static void __cdecl FoEngLogWorldLoaded(uint32_t a1, uint32_t conn) {
    uint32_t stage = 0xFFFFFFFF; FoRd32(conn + 0x1C, &stage);
    Log("[EngTap] msg9 world-loaded handler: conn=0x%08X stage(+0x1C) before=%u (1 expected)", conn, stage);
}
static int g_FoLastEnterId = -1;
static volatile LONG g_FoKickLo = 0, g_FoKickHi = 0;   // engine client ids that must be kicked (bits), consumed on the server thread
typedef void (__stdcall *FoEngKickFn)(uint32_t client);   // Engine.exe 0x45D4E3: sets +0x3D, requests state 0, clears +0x3D
static void __cdecl FoEngLogUpdate(uint32_t client, uint32_t) {
    FoEngClientLog("update", 0, client);
    if (g_FoKickLo | g_FoKickHi) {
        uint8_t id = 0xFF; FoRd8(client + 0x20, &id);
        if (id < 64) {
            volatile LONG* m = (id < 32) ? &g_FoKickLo : &g_FoKickHi; const LONG bit = 1L << (id & 31);
            if (*m & bit) {
                InterlockedAnd(m, ~bit);
                Log("[Roster] kicking engine client #%u", (unsigned)id);
                __try { reinterpret_cast<FoEngKickFn>(0x0045D4E3)(client); } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[Roster] exception in kick"); }
            }
        }
    }
}
static void __cdecl FoEngLogEnter(uint32_t client, uint32_t) { FoEngClientLog("enterWorld", 1, client); { uint8_t id = 0xFF; FoRd8(client + 0x20, &id); g_FoLastEnterId = (id < 64) ? (int)id : -1; } }
static void __cdecl FoEngLogMsg7(uint32_t a1, uint32_t conn) {
    static int n = 0; if (n++ < 40) Log("[EngTap] msg7 handler: conn=0x%08X", conn);
}
static void* g_FoEngTr0 = nullptr; static void* g_FoEngTr1 = nullptr; static void* g_FoEngTr2 = nullptr; static void* g_FoEngTr3 = nullptr;
static void* g_FoEngTr4 = nullptr; static void* g_FoEngTr5 = nullptr; static void* g_FoEngTr6 = nullptr; static void* g_FoEngTr7 = nullptr;
static void** const g_FoEngTrSlot[8] = { &g_FoEngTr0, &g_FoEngTr1, &g_FoEngTr2, &g_FoEngTr3, &g_FoEngTr4, &g_FoEngTr5, &g_FoEngTr6, &g_FoEngTr7 };
// Engine 0x45F613 = server world teardown (disconnects every client). Who calls it?  Dump code-looking stack words.
static void __cdecl FoEngLogWorldEnd(uint32_t espAtPushad) {
    static int n = 0; if (n++ >= 20) return;
    uint32_t ret = 0; FoRd32(espAtPushad + 0x20, &ret);
    char buf[900]; int o = snprintf(buf, sizeof(buf), "[EngTap] WORLD TEARDOWN (0x45F613) ret=0x%08X stack-code-words:", ret);
    HMODULE gs = GetModuleHandleA("GameServer.dll");
    for (int k = 0; k < 160 && o < 820; ++k) {
        uint32_t w = 0; if (!FoRd32(espAtPushad + 0x20 + k * 4, &w)) break;
        bool eng = (w >= 0x00401000 && w < 0x006D0000);
        bool gsm = gs && w >= (uint32_t)(uintptr_t)gs && w < (uint32_t)(uintptr_t)gs + 0x700000;
        if (eng) o += snprintf(buf + o, sizeof(buf) - o, " E%X", (unsigned)w);
        else if (gsm) o += snprintf(buf + o, sizeof(buf) - o, " G+%X", (unsigned)(w - (uint32_t)(uintptr_t)gs));
    }
    Log("%s", buf);
}
static __declspec(naked) void FoEngStubWorldEnd() {
    __asm {
        pushad
        push esp
        call FoEngLogWorldEnd
        add esp, 4
        popad
        jmp dword ptr [g_FoEngTr7]
    }
}
// Who disconnects the bot clients? 0x451e66 = client state change request (arg2==0 -> disconnect), 0x45d4e3 = kick (sets +0x3d).
static void __cdecl FoEngLogState(uint32_t client, uint32_t newState, uint32_t ret) {
    if (newState != 0) return;
    static int n = 0; if (n++ >= 300) return;
    uint8_t id = 0xFF, st = 0xFF; FoRd8(client + 0x20, &id); FoRd8(client + 0x21, &st);
    Log("[EngTap] STATE->0 requested: client#%u curState=%u caller=0x%08X", id, st, ret);
}
static void __cdecl FoEngLogKick(uint32_t client, uint32_t ret) {
    static int n = 0; if (n++ >= 300) return;
    uint8_t id = 0xFF, st = 0xFF; FoRd8(client + 0x20, &id); FoRd8(client + 0x21, &st);
    Log("[EngTap] KICK client#%u curState=%u caller=0x%08X", id, st, ret);
}
static __declspec(naked) void FoEngStubState() {
    __asm {
        pushad
        push dword ptr [esp + 0x20]
        push dword ptr [esp + 0x2C]
        push dword ptr [esp + 0x2C]
        call FoEngLogState
        add esp, 12
        popad
        jmp dword ptr [g_FoEngTr4]
    }
}
static __declspec(naked) void FoEngStubKick() {
    __asm {
        pushad
        push dword ptr [esp + 0x20]
        push dword ptr [esp + 0x28]
        call FoEngLogKick
        add esp, 8
        popad
        jmp dword ptr [g_FoEngTr5]
    }
}
// GameServer.dll CGameServerShell::OnClientEnterWorld thunk target (RVA 0xE5CB0, thiscall, ret 4): log the argument and the result.
static uint32_t g_FoGsRet = 0, g_FoGsArg = 0;
static uint8_t g_FoPlHide[64]; static DWORD g_FoPlShowAt[64], g_FoPlHideSince[64];   // first-spawn invisibility: 0 not started, 1 hidden (not alive yet), 2 hidden until g_FoPlShowAt, 3 done
static uint32_t g_FoPlGcd[64];   // GameClientData of each tracked client (cached by the 1 Hz tick for the fast position/code sync)
static uint32_t g_FoPlClient[64], g_FoPlObj[64]; static int g_FoPlEng[64]; static uint8_t g_FoPlGone[64]; static int g_FoGcdObjOff = -1; static uint8_t g_FoPlRespTries[64]; static DWORD g_FoPlRespAt[64];
static bool g_FoPlSeenDeath[64], g_FoPlHaveSt[64]; static uint8_t g_FoPlLastSt[64];
static int g_FoPlCount = 0;   // (hClient, CPlayerObj*) returned by OnClientEnterWorld
static void FoGsDumpLtServer() {
    static bool s_done = false; if (s_done) return;
    HMODULE gs = GetModuleHandleA("GameServer.dll"); if (!gs) return;
    uint32_t pLt = 0, vt = 0;
    if (!FoRd32((uintptr_t)gs + 0x6371C0, &pLt) || !pLt || !FoRd32(pLt, &vt) || !vt) return;
    s_done = true;
    HMODULE hm = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)(uintptr_t)vt, &hm);
    char mn[MAX_PATH] = {0}; if (hm) GetModuleFileNameA(hm, mn, MAX_PATH);
    Log("[EngTap] g_pLTServer=0x%08X vtbl=0x%08X module=%s base=0x%08X", pLt, vt, mn, (unsigned)(uintptr_t)hm);
    static const uint32_t slots[] = {0x88, 0x1b4, 0x1e8, 0x1d8, 0x1c4};
    for (uint32_t sl : slots) { uint32_t fn = 0; FoRd32(vt + sl, &fn); Log("[EngTap]   LTServer vtbl+0x%X = 0x%08X (rva 0x%X)", sl, fn, (unsigned)(fn - (uint32_t)(uintptr_t)hm)); }
}
static void __cdecl FoGsLogRet(uint32_t result) {
    FoGsDumpLtServer();
    int ex = -1; for (int i = 0; i < g_FoPlCount; i++) if (g_FoPlClient[i] == g_FoGsArg) ex = i;
    if (result && ex >= 0) { Log("[EngTap] OnClientEnterWorld again for known client 0x%08X: object 0x%08X -> 0x%08X (slot %d)", g_FoGsArg, g_FoPlObj[ex], result, ex); g_FoPlObj[ex] = result; g_FoPlGone[ex] = 0; g_FoPlSeenDeath[ex] = false; g_FoPlHaveSt[ex] = false; g_FoPlEng[ex] = g_FoLastEnterId; }
    else if (result) {
        int ni = -1; for (int i = 0; i < g_FoPlCount && ni < 0; i++) if (g_FoPlGone[i]) ni = i;   // reuse the slot of a bot that left
        if (ni < 0 && g_FoPlCount < 64) ni = g_FoPlCount++;
        if (ni >= 0) { g_FoPlClient[ni] = g_FoGsArg; g_FoPlObj[ni] = result; g_FoPlEng[ni] = g_FoLastEnterId; g_FoPlGone[ni] = 0; g_FoPlSeenDeath[ni] = false; g_FoPlHaveSt[ni] = false; g_FoPlHide[ni] = 0; g_FoPlGcd[ni] = 0; }
    }
    static int n = 0; if (n++ >= 400) return;
    Log("[EngTap] CGameServerShell::OnClientEnterWorld(hClient=0x%08X) returned 0x%08X", g_FoGsArg, result);
}
static __declspec(naked) void FoGsStubEnter() {
    __asm {
        pop dword ptr [g_FoGsRet]
        mov eax, dword ptr [esp]
        mov dword ptr [g_FoGsArg], eax
        call dword ptr [g_FoEngTr6]
        pushad
        push eax
        call FoGsLogRet
        add esp, 4
        popad
        jmp dword ptr [g_FoGsRet]
    }
}
static __declspec(naked) void FoEngStubWorldLoaded() {
    __asm {
        pushad
        push dword ptr [esp + 0x28]
        push dword ptr [esp + 0x28]
        call FoEngLogWorldLoaded
        add esp, 8
        popad
        jmp dword ptr [g_FoEngTr0]
    }
}
static __declspec(naked) void FoEngStubUpdate() {
    __asm {
        pushad
        push dword ptr [esp + 0x28]
        push dword ptr [esp + 0x28]
        call FoEngLogUpdate
        add esp, 8
        popad
        jmp dword ptr [g_FoEngTr1]
    }
}
static __declspec(naked) void FoEngStubEnter() {
    __asm {
        pushad
        push dword ptr [esp + 0x28]
        push dword ptr [esp + 0x28]
        call FoEngLogEnter
        add esp, 8
        popad
        jmp dword ptr [g_FoEngTr2]
    }
}
static __declspec(naked) void FoEngStubMsg7() {
    __asm {
        pushad
        push dword ptr [esp + 0x28]
        push dword ptr [esp + 0x28]
        call FoEngLogMsg7
        add esp, 8
        popad
        jmp dword ptr [g_FoEngTr3]
    }
}
static void FoEngHook(uintptr_t addr, const uint8_t* expect5, void* stub, int idx, const char* name) {
    uint8_t* fn = reinterpret_cast<uint8_t*>(addr);
    __try {
        if (memcmp(fn, expect5, 5) != 0) { Log("[EngTap] %s prologue mismatch -- not installed", name); return; }
        uint8_t* tr = reinterpret_cast<uint8_t*>(VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!tr) return;
        memcpy(tr, fn, 5);
        tr[5] = 0xE9; *reinterpret_cast<int32_t*>(tr + 6) = (int32_t)((uintptr_t)(fn + 5) - (uintptr_t)(tr + 10));
        *g_FoEngTrSlot[idx] = tr;
        DWORD old = 0;
        if (!VirtualProtect(fn, 8, PAGE_EXECUTE_READWRITE, &old)) return;
        fn[0] = 0xE9; *reinterpret_cast<int32_t*>(fn + 1) = (int32_t)((uintptr_t)stub - (uintptr_t)(fn + 5));
        VirtualProtect(fn, 8, old, &old);
        FlushInstructionCache(GetCurrentProcess(), fn, 8);
        Log("[EngTap] %s tap installed at 0x%08X", name, (unsigned)addr);
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[EngTap] exception installing %s", name); }
}
static void FoEngTapsInstall() {
    static bool s_done = false; if (s_done) return; s_done = true;
    static const uint8_t pWL[5]  = {0x56, 0x8B, 0x74, 0x24, 0x0C};
    static const uint8_t pUpd[5] = {0x56, 0x8B, 0x74, 0x24, 0x08};
    static const uint8_t pEnt[5] = {0x57, 0x8B, 0x7C, 0x24, 0x08};
    FoEngHook(0x0045277D, pWL,  (void*)&FoEngStubWorldLoaded, 0, "msg9 world-loaded");
    FoEngHook(0x00451EBC, pUpd, (void*)&FoEngStubUpdate,      1, "client update");
    FoEngHook(0x00451C95, pEnt, (void*)&FoEngStubEnter,       2, "enter world");
    FoEngHook(0x004526D4, pWL,  (void*)&FoEngStubMsg7,        3, "msg7");
    static const uint8_t pSt[5] = {0x53, 0x8B, 0x5C, 0x24, 0x0C};
    FoEngHook(0x00451E66, pSt,  (void*)&FoEngStubState,       4, "client state change");
    FoEngHook(0x0045D4E3, pUpd, (void*)&FoEngStubKick,        5, "kick client");
    static const uint8_t pWe[5] = {0x53, 0x56, 0x57, 0x8B, 0xF9};
    FoEngHook(0x0045F613, pWe,  (void*)&FoEngStubWorldEnd,    7, "world teardown");
}
// ClientRespawn(mode) tap (GameServer 0x10178C40, __thiscall ret 4): who asks for a respawn and in which player state? (bots do not come back after a kill)
static void* g_FoRespTr = nullptr;
static void __cdecl FoGsLogRespawn(uint32_t player, uint32_t mode) {
    static int n = 0; if (n++ >= 400) return;
    uint8_t st = 0xFF, f19 = 0xFF, b10cc = 0xFF; FoRd8(player + 0x129C, &st); FoRd8(player + 0xF19, &f19); FoRd8(player + 0x10CC, &b10cc);
    int pi = -1; for (int i = 0; i < g_FoPlCount; i++) if (g_FoPlObj[i] == player) pi = i;
    Log("[RespawnTap] ClientRespawn(player=0x%08X i=%d mode=%u) state@129C=%u f19=%u b10CC=%u", player, pi, mode, (unsigned)st, (unsigned)f19, (unsigned)b10cc);
}
static __declspec(naked) void FoGsStubRespawn() {
    __asm {
        pushad
        push dword ptr [esp + 0x24]
        push ecx
        call FoGsLogRespawn
        add esp, 8
        popad
        jmp dword ptr [g_FoRespTr]
    }
}
static void FoGsHookRespawn(uintptr_t addr) {
    static const uint8_t expect[9] = {0x56, 0x8B, 0xF1, 0x8A, 0x86, 0x9C, 0x12, 0x00, 0x00};   // push esi; mov esi,ecx; mov al,[esi+129Ch]
    uint8_t* fn = reinterpret_cast<uint8_t*>(addr);
    __try {
        if (memcmp(fn, expect, 9) != 0) { Log("[RespawnTap] prologue mismatch -- not installed"); return; }
        uint8_t* tr = reinterpret_cast<uint8_t*>(VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!tr) return;
        memcpy(tr, fn, 9);
        tr[9] = 0xE9; *reinterpret_cast<int32_t*>(tr + 10) = (int32_t)((uintptr_t)(fn + 9) - (uintptr_t)(tr + 14));
        g_FoRespTr = tr;
        DWORD old = 0;
        if (!VirtualProtect(fn, 9, PAGE_EXECUTE_READWRITE, &old)) return;
        fn[0] = 0xE9; *reinterpret_cast<int32_t*>(fn + 1) = (int32_t)((uintptr_t)FoGsStubRespawn - (uintptr_t)(fn + 5));
        memset(fn + 5, 0x90, 4);
        VirtualProtect(fn, 9, old, &old);
        FlushInstructionCache(GetCurrentProcess(), fn, 9);
        Log("[RespawnTap] installed at 0x%08X", (unsigned)addr);
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[RespawnTap] exception installing"); }
}
// CAttachments::HandleDeath tap (GameServer 0x100486A0, __fastcall: ECX = CAttachments*): which attachments does a dying character have
// before the call and which are still there after it? (worn gear that stays in the air after a death -- gear-on-death patch in FoGsTapInstall)
// Layout (decompiled): CAttachments+0x0C = parent hObj, +0x24/+0x28 = begin/end of a vector of CAttachmentPosition*; per position:
// +0x04 socket name (std::string, SSO buffer), +0x1C record name, +0x38 = live attachment instance (0 = nothing attached), instance+0x04 = record, +0x24 = hObj.
static void* g_FoHdTr = nullptr;
static void FoReadStrAt(uint32_t buf, char* out, int cap) {   // MSVC std::string: 16-byte SSO buffer or a pointer in the first dword
    out[0] = 0; uint8_t raw[16] = {0}; bool ok = true;
    for (int i = 0; i < 16; i++) { uint8_t c = 0; if (!FoRd8(buf + i, &c)) { ok = false; break; } raw[i] = c; }
    if (!ok) { _snprintf_s(out, cap, _TRUNCATE, "?"); return; }
    bool text = true; int n = 0;
    for (; n < 16 && raw[n]; n++) if (raw[n] < 32 || raw[n] > 126) { text = false; break; }
    if (text && n > 0) { memcpy(out, raw, n); out[n] = 0; return; }
    uint32_t ptr = 0; memcpy(&ptr, raw, 4);
    if (ptr > 0x10000) { int k = 0; for (; k < cap - 1; k++) { uint8_t c = 0; if (!FoRd8(ptr + k, &c) || c < 32 || c > 126) break; out[k] = (char)c; } out[k] = 0; if (k) return; }
    _snprintf_s(out, cap, _TRUNCATE, "-");
}
static void __cdecl FoGsLogHandleDeath(uint32_t self, int after) {
    static int n = 0; if (n++ >= 700) return;
    uint32_t first = 0, last = 0, parent = 0; FoRd32(self + 0x24, &first); FoRd32(self + 0x28, &last); FoRd32(self + 0xC, &parent);
    const uint32_t cnt = (last >= first && last - first < 0x200) ? (last - first) / 4 : 0;
    if (!after) Log("[Gear] HandleDeath BEFORE: CAttachments=0x%08X parent hObj=0x%08X positions=%u", self, parent, (unsigned)cnt);
    else        Log("[Gear] HandleDeath AFTER:  CAttachments=0x%08X parent hObj=0x%08X", self, parent);
    for (uint32_t i = 0; i < cnt && i < 12; i++) {
        uint32_t a = 0, inst = 0, hobj = 0, rec = 0; FoRd32(first + 4 * i, &a); if (!a) continue;
        FoRd32(a + 0x38, &inst); if (inst) { FoRd32(inst + 0x24, &hobj); FoRd32(inst + 4, &rec); }
        char sock[40], rname[40]; FoReadStrAt(a + 4, sock, sizeof(sock)); FoReadStrAt(a + 0x20, rname, sizeof(rname));
        if (after && !inst) continue;   // after the call only the survivors are interesting
        Log("[Gear]   #%u socket=\"%s\" record=\"%s\" instance=0x%08X hObj=0x%08X recInfo=0x%08X", (unsigned)i, sock, rname, inst, hobj, rec);
    }
}
static __declspec(naked) void FoGsStubHandleDeath() {
    __asm {
        pushad
        push 0
        push ecx
        call FoGsLogHandleDeath
        add esp, 8
        popad
        push ecx
        call dword ptr [g_FoHdTr]
        pop ecx
        pushad
        push 1
        push ecx
        call FoGsLogHandleDeath
        add esp, 8
        popad
        ret
    }
}
static void FoGsHookHandleDeath(uintptr_t addr) {
    static const uint8_t expect[5] = {0x83, 0xEC, 0x30, 0x53, 0x55};   // sub esp,30h; push ebx; push ebp
    uint8_t* fn = reinterpret_cast<uint8_t*>(addr);
    __try {
        if (memcmp(fn, expect, 5) != 0) { Log("[Gear] HandleDeath prologue mismatch -- tap not installed"); return; }
        uint8_t* tr = reinterpret_cast<uint8_t*>(VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!tr) return;
        memcpy(tr, fn, 5);
        tr[5] = 0xE9; *reinterpret_cast<int32_t*>(tr + 6) = (int32_t)((uintptr_t)(fn + 5) - (uintptr_t)(tr + 10));
        g_FoHdTr = tr;
        DWORD old = 0;
        if (!VirtualProtect(fn, 5, PAGE_EXECUTE_READWRITE, &old)) return;
        fn[0] = 0xE9; *reinterpret_cast<int32_t*>(fn + 1) = (int32_t)((uintptr_t)FoGsStubHandleDeath - (uintptr_t)(fn + 5));
        VirtualProtect(fn, 5, old, &old);
        FlushInstructionCache(GetCurrentProcess(), fn, 5);
        Log("[Gear] HandleDeath tap installed at 0x%08X", (unsigned)addr);
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[Gear] exception installing the HandleDeath tap"); }
}
// GameServer.dll is loaded only once a world starts -> retry on every tick until it is there.
static void FoGsTapInstall() {
    // GameServer.dll is unloaded with every world and loaded again for the next one (a fresh copy of the code: all patches are gone).
    // So the taps/patches are re-applied whenever the module is present and its code is pristine again.
    HMODULE m = GetModuleHandleA("GameServer.dll"); if (!m) return;
    static const uint8_t pGs[5] = {0x53, 0x8B, 0x5C, 0x24, 0x08};
    bool pristine = false;
    __try { pristine = memcmp(reinterpret_cast<const uint8_t*>((uintptr_t)m + 0xE5CB0), pGs, 5) == 0; } __except (EXCEPTION_EXECUTE_HANDLER) { pristine = false; }
    if (!pristine) return;
    Log("[EngTap] GameServer.dll code is pristine (base 0x%08X) -> (re)installing the GameServer taps and patches", (unsigned)(uintptr_t)m);
    g_FoPlCount = 0; memset(g_FoPlHide, 0, sizeof(g_FoPlHide)); memset(g_FoPlGcd, 0, sizeof(g_FoPlGcd)); memset(g_FoPlGone, 0, sizeof(g_FoPlGone)); memset(g_FoPlSeenDeath, 0, sizeof(g_FoPlSeenDeath)); memset(g_FoPlHaveSt, 0, sizeof(g_FoPlHaveSt));   // new world = new player objects
    FoEngHook((uintptr_t)m + 0xE5CB0, pGs, (void*)&FoGsStubEnter, 6, "GameServer OnClientEnterWorld");
    FoGsHookRespawn((uintptr_t)m + 0x178C40);
    // FoGsHookHandleDeath((uintptr_t)m + 0x486A0);   // diagnostic tap, done: every attachment is gone after HandleDeath (97 of 97 deaths)
    // Offline emulation: the F5/10 "InvalidAssets" key check (GameServer 0x101C9542: cmp esi,[esp+8]; je ok) needs
    //   K(n) ^ <server heap pointer of the GameClientData> ^ server+0x7E0
    // which an external bot cannot know (the pointer is only hidden in the state-4 challenge by a per-run constant).
    // Make the 'je' unconditional so every client passes this particular check (all other checks stay intact).
    __try {
        uint8_t* pj = reinterpret_cast<uint8_t*>((uintptr_t)m + 0x1C9546);
        static const uint8_t kOld[6] = {0x3B, 0x74, 0x24, 0x08, 0x74, 0x20};
        if (memcmp(pj - 4, kOld, 6) != 0) { Log("[EngTap] F5/10 asset-check patch: bytes mismatch -- not applied"); }
        else {
            DWORD old = 0;
            if (VirtualProtect(pj, 2, PAGE_EXECUTE_READWRITE, &old)) {
                pj[0] = 0xEB;
                VirtualProtect(pj, 2, old, &old);
                FlushInstructionCache(GetCurrentProcess(), pj, 2);
                Log("[EngTap] F5/10 asset-check (InvalidAssets) neutralised at GameServer+0x1C9546");
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[EngTap] exception while patching the F5/10 asset check"); }
    // Worn gear (goggles, headsets...) of a character that dies: CAttachments::HandleDeath (GameServer 0x100486A0) deletes attachments flagged
    // "DeleteOnDeath" and turns "DetachOnDeath" ones into free props (CAttachment::Detach 0x10004485 -> a loose object) -- those props hung in the
    // air here. Patch: at 0x10048771 the `jz 0x10048824` (not DeleteOnDeath -> detach path) becomes 6 NOPs, so every attachment is deleted.
    __try {
        uint8_t* pj = reinterpret_cast<uint8_t*>((uintptr_t)m + 0x48771);
        static const uint8_t kOld[8] = {0xE8, 0xA1, 0xA5, 0x21, 0x00, 0x84, 0xC0, 0x0F};
        static const uint8_t kJz[6] = {0x0F, 0x84, 0xAD, 0x00, 0x00, 0x00};
        if (memcmp(pj - 7, kOld, 8) != 0 || memcmp(pj, kJz, 6) != 0) { Log("[EngTap] gear-on-death patch: bytes mismatch -- not applied"); }
        else {
            DWORD old = 0;
            if (VirtualProtect(pj, 6, PAGE_EXECUTE_READWRITE, &old)) {
                memset(pj, 0x90, 6);
                VirtualProtect(pj, 6, old, &old);
                FlushInstructionCache(GetCurrentProcess(), pj, 6);
                Log("[EngTap] gear-on-death: CAttachments::HandleDeath now deletes every attachment (GameServer+0x48771)");
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[EngTap] exception while patching the gear-on-death branch"); }
    // Gear can also come off while its owner is alive or dying (a hit knocks the headset / goggles off): the attachment instance turns its
    // object into a free "RigidBody" prop -- CAttachment loose-prop 0x10045240 (called by 0x10046210, 0x100463F0 and HandleDeath) and
    // 0x10046710. Nothing simulates these props here, so they stay in the air where the head was. Both places now remove the object:
    //   0x10045291: push ebx; mov ebx,[esp+68h]; push ebx; push eax; mov eax,[edx+4Ch]; call eax   (ecx = g_pLTServer, edx = its vtable, eax = hObj)
    //            -> push eax; call [edx+178h] (RemoveObject); jmp 0x100455AD (the function's own tail: release the object reference)
    //   0x10046809: mov edx,[edx+218h]; push 6; push eax; call edx  ->  mov edx,[edx+178h]; nop; nop; push eax; call edx   (RemoveObject(hObj))
    __try {
        uint8_t* p1 = reinterpret_cast<uint8_t*>((uintptr_t)m + 0x45291);
        static const uint8_t kOld1[12] = {0x53, 0x8B, 0x5C, 0x24, 0x68, 0x53, 0x50, 0x8B, 0x42, 0x4C, 0xFF, 0xD0};
        static const uint8_t kNew1[12] = {0x50, 0xFF, 0x92, 0x78, 0x01, 0x00, 0x00, 0xE9, 0x10, 0x03, 0x00, 0x00};   // jmp rel32: 0x100455AD - 0x1004529D = 0x310
        uint8_t* p2 = reinterpret_cast<uint8_t*>((uintptr_t)m + 0x46809);
        static const uint8_t kOld2[11] = {0x8B, 0x92, 0x18, 0x02, 0x00, 0x00, 0x6A, 0x06, 0x50, 0xFF, 0xD2};
        static const uint8_t kNew2[11] = {0x8B, 0x92, 0x78, 0x01, 0x00, 0x00, 0x90, 0x90, 0x50, 0xFF, 0xD2};
        DWORD old = 0;
        if (memcmp(p1, kOld1, sizeof(kOld1)) != 0) Log("[EngTap] loose-gear patch 1: bytes mismatch -- not applied");
        else if (VirtualProtect(p1, sizeof(kNew1), PAGE_EXECUTE_READWRITE, &old)) {
            memcpy(p1, kNew1, sizeof(kNew1)); VirtualProtect(p1, sizeof(kNew1), old, &old); FlushInstructionCache(GetCurrentProcess(), p1, sizeof(kNew1));
            Log("[EngTap] loose-gear patch 1: knocked-off attachments are removed instead of becoming free props (GameServer+0x45291)");
        }
        if (memcmp(p2, kOld2, sizeof(kOld2)) != 0) Log("[EngTap] loose-gear patch 2: bytes mismatch -- not applied");
        else if (VirtualProtect(p2, sizeof(kNew2), PAGE_EXECUTE_READWRITE, &old)) {
            memcpy(p2, kNew2, sizeof(kNew2)); VirtualProtect(p2, sizeof(kNew2), old, &old); FlushInstructionCache(GetCurrentProcess(), p2, sizeof(kNew2));
            Log("[EngTap] loose-gear patch 2: detached attachment objects are removed (GameServer+0x46809)");
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[EngTap] exception while applying the loose-gear patches"); }
}

static void FoPktHookInstall() {
    static bool s_done = false; if (s_done) return; s_done = true;
    uint8_t* fn = reinterpret_cast<uint8_t*>(0x00441892);
    __try {
        static const uint8_t kProlog[6] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x1C};
        if (memcmp(fn, kProlog, 6) != 0) { Log("[Pkt] SendPacket prologue mismatch -- tap NOT installed"); return; }
        uint8_t* tr = reinterpret_cast<uint8_t*>(VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!tr) { Log("[Pkt] VirtualAlloc failed"); return; }
        memcpy(tr, fn, 6);
        tr[6] = 0xE9; *reinterpret_cast<int32_t*>(tr + 7) = (int32_t)((uintptr_t)(fn + 6) - (uintptr_t)(tr + 11));
        g_FoSendPktTramp = tr;
        DWORD old = 0;
        if (!VirtualProtect(fn, 8, PAGE_EXECUTE_READWRITE, &old)) { Log("[Pkt] VirtualProtect failed"); return; }
        fn[0] = 0xE9; *reinterpret_cast<int32_t*>(fn + 1) = (int32_t)((uintptr_t)&FoSendPacketHook - (uintptr_t)(fn + 5)); fn[5] = 0x90;
        VirtualProtect(fn, 8, old, &old);
        FlushInstructionCache(GetCurrentProcess(), fn, 8);
        Log("[Pkt] CNetMgr::SendPacket tap installed (first 1500 packets, first 700 bytes each, object flood filtered)");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[Pkt] exception while installing the SendPacket tap");
    }
}

static void FoScoreDiagTick() {
    FoScoreFixupTick();
    static DWORD s_seen = 0; static int s_stage = 0;
    const DWORD now = GetTickCount();
    if (!g_FoMatchActive) { s_seen = 0; s_stage = 0; return; }
    if (!s_seen) s_seen = now;
    const DWORD age = now - s_seen;
    if (s_stage == 0 && age >= 6000)  { s_stage = 1; FoScoreDiagDump("match+6s"); }
    if (s_stage == 1 && age >= 20000) { s_stage = 2; FoScoreDiagDump("match+20s"); }
    FoNetHookInstall();
    FoNetWatchTick(age);
    static bool s_netDone = false; if (!s_netDone && age >= 9000) { s_netDone = true; FoNetDiagDump("match+9s"); }
}

// Every 2 s (60 times): position of every player object (ILTServer slot +0x10 = GetObjectPos(hObj, LTVector*), called via the
// GameServer's g_pLTServer table) + the matching GameClientData fields (userIdx, team, movement code).
// Every second (120 times): position of every player object + the matching GameClientData fields (userIdx, team, movement code).
// The engine LTObject keeps its position (LTVector) at hObj+0x24 (found from Engine 0x45AFFC = SetObjectPos: it compares the
// argument with [obj+0x24] first) -- read directly, no engine calls (an earlier attempt called slot +0x10 = SetObjectPos by
// mistake with a zero vector and crashed the game).
#include <cmath>
// ---- Ray tap: ILTCommon (GameServer global 0x106371C0) vtable slot +0x9C = IntersectSegment(IntersectQuery*, IntersectInfo*) (thiscall, ret 8).
// We patch the vtable slot (data) with a logging stub that calls the original; logs long rays that pass close to a bot and whether the
// result object is one of the bot's objects / hit boxes.
static uint32_t g_FoIsOrig = 0, g_FoIsOrig2 = 0;
static volatile LONG g_FoIsCalls = 0, g_FoIsLogged = 0, g_FoIsBotHits = 0;
static void FoSegDist(const float* a, const float* b, const float* p, float* dist, float* len) {
    float d[3] = {b[0]-a[0], b[1]-a[1], b[2]-a[2]}, w[3] = {p[0]-a[0], p[1]-a[1], p[2]-a[2]};
    float l2 = d[0]*d[0] + d[1]*d[1] + d[2]*d[2]; *len = sqrtf(l2);
    float t = l2 > 0 ? (w[0]*d[0] + w[1]*d[1] + w[2]*d[2]) / l2 : 0; if (t < 0) t = 0; if (t > 1) t = 1;
    float c[3] = {a[0]+d[0]*t-p[0], a[1]+d[1]*t-p[1], a[2]+d[2]*t-p[2]};
    *dist = sqrtf(c[0]*c[0] + c[1]*c[1] + c[2]*c[2]);
}
static void __cdecl FoIsLog(uint32_t q, uint32_t info, uint32_t res) {
    InterlockedIncrement(&g_FoIsCalls);
    if (g_FoPlCount < 2 || g_FoIsLogged > 600) return;
    uint32_t qr[8]; for (int k = 0; k < 8; k++) { qr[k] = 0; if (!FoRd32(q + 4 * k, &qr[k])) return; }
    float qf[8]; memcpy(qf, qr, sizeof(qf));
    float from[3] = {qf[0], qf[1], qf[2]}, to[3] = {qf[3], qf[4], qf[5]};
    float seglen = 0, bestd = 1e9f; int bi = -1;
    for (int i = 1; i < g_FoPlCount; i++) {
        uint32_t hObj = 0; FoRd32(g_FoPlObj[i] + 4, &hObj); if (!hObj) continue;
        uint32_t pr[3]; float p[3]; for (int k = 0; k < 3; k++) FoRd32(hObj + 0x18 + 4 * k, &pr[k]); memcpy(p, pr, sizeof(p));
        float dd, ll; FoSegDist(from, to, p, &dd, &ll); seglen = ll;
        if (dd < bestd) { bestd = dd; bi = i; }
    }
    // hit-result scan: info dwords [0..15] against known objects
    uint32_t ir[16]; for (int k = 0; k < 16; k++) { ir[k] = 0; if (!FoRd32(info + 4 * k, &ir[k])) ir[k] = 0; }
    int hitIdx = -1; const char* hitKind = "";
    for (int i = 0; i < g_FoPlCount && hitIdx < 0; i++) {
        uint32_t hObj = 0, hb = 0; FoRd32(g_FoPlObj[i] + 4, &hObj); FoRd32(g_FoPlObj[i] + 0x3CC, &hb);
        for (int k = 0; k < 16; k++) { if (ir[k] && ir[k] == hObj) { hitIdx = i; hitKind = "player"; break; } if (ir[k] && ir[k] == hb) { hitIdx = i; hitKind = "hitbox"; break; } }
    }
    if (hitIdx >= 1) InterlockedIncrement(&g_FoIsBotHits);
    static int s_any = 0;
    const bool isNear = (bi >= 1 && bestd < 150.0f && seglen > 100.0f);
    const bool anyLog = (s_any < 60 && seglen > 100.0f && !(from[0] == 0 && from[1] == 0 && from[2] == 0));
    if (anyLog) s_any++;
    if (!(isNear || hitIdx >= 1 || anyLog)) return;
    InterlockedIncrement(&g_FoIsLogged);
    Log("[Ray] res=%u flags=0x%08X len=%.0f from=(%.0f %.0f %.0f) to=(%.0f %.0f %.0f) nearBot=%d d=%.0f hit=%s%d info: %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X",
        res & 0xFF, qr[6], seglen, from[0], from[1], from[2], to[0], to[1], to[2], bi, bestd, hitKind, hitIdx,
        ir[0], ir[1], ir[2], ir[3], ir[4], ir[5], ir[6], ir[7], ir[8], ir[9]);
}
static __declspec(naked) void FoIsStub() {
    __asm {
        mov eax, dword ptr [esp + 8]
        push eax
        mov eax, dword ptr [esp + 8]
        push eax
        call dword ptr [g_FoIsOrig]
        pushad
        push eax
        push dword ptr [esp + 0x2C]
        push dword ptr [esp + 0x2C]
        call FoIsLog
        add esp, 12
        popad
        ret 8
    }
}
static __declspec(naked) void FoIsStub2() {
    __asm {
        mov eax, dword ptr [esp + 8]
        push eax
        mov eax, dword ptr [esp + 8]
        push eax
        call dword ptr [g_FoIsOrig2]
        pushad
        push eax
        push dword ptr [esp + 0x2C]
        push dword ptr [esp + 0x2C]
        call FoIsLog
        add esp, 12
        popad
        ret 8
    }
}
static void FoIsInstall() {
    static bool done = false; if (done) return; done = true;
    HMODULE gs = GetModuleHandleA("GameServer.dll"); if (!gs) return;
    uint32_t common = 0, vt = 0; FoRd32((uintptr_t)gs + (0x106371C0 - kFoGhidraGameServerBase), &common);
    if (!common || !FoRd32(common, &vt) || !vt) { Log("[Ray] ILTCommon not found"); return; }
    uint32_t cur = 0; FoRd32(vt + 0x9C, &cur);
    DWORD old = 0;
    if (!cur || !VirtualProtect((LPVOID)(uintptr_t)(vt + 0x9C), 4, PAGE_READWRITE, &old)) { Log("[Ray] vtable slot protect failed"); return; }
    g_FoIsOrig = cur; *reinterpret_cast<volatile uint32_t*>(vt + 0x9C) = (uint32_t)(uintptr_t)&FoIsStub;
    VirtualProtect((LPVOID)(uintptr_t)(vt + 0x9C), 4, old, &old);
    Log("[Ray] IntersectSegment tap installed: ILTCommon=0x%08X vtbl=0x%08X orig=0x%08X", common, vt, cur);
    // weapon DoVector (GameServer 0x102AC570) calls slot +0x9C of the OTHER global DAT_106526C4 (g_pLTServer)
    uint32_t srv = 0, vt2 = 0, cur2 = 0; FoRd32((uintptr_t)gs + (0x106526C4 - kFoGhidraGameServerBase), &srv);
    if (srv && FoRd32(srv, &vt2) && vt2) FoRd32(vt2 + 0x9C, &cur2);
    Log("[Ray] g_pLTServer=0x%08X vtbl=0x%08X slot9C=0x%08X (same vtbl as ILTCommon: %d)", srv, vt2, cur2, (int)(vt2 == vt));
    if (srv && vt2 && cur2 && vt2 != vt) {
        DWORD old2 = 0;
        if (VirtualProtect((LPVOID)(uintptr_t)(vt2 + 0x9C), 4, PAGE_READWRITE, &old2)) {
            g_FoIsOrig2 = cur2; *reinterpret_cast<volatile uint32_t*>(vt2 + 0x9C) = (uint32_t)(uintptr_t)&FoIsStub2;
            VirtualProtect((LPVOID)(uintptr_t)(vt2 + 0x9C), 4, old2, &old2);
            Log("[Ray] second tap installed on g_pLTServer vtbl");
        }
    }
}
// ILTServer slot +0x18 = SetObjectDims(hObj, const LTVector*, flags) (GameServer 0x10074360/0x100743f0: ecx = iface, push 0, push vec, push hObj; callee cleans).
// Used to give the emulated bots the same dims as the host: bot objects stay 1x1x1 / hit box 24x15x24, so bullets miss them.
static bool FoSetObjectDims(uint32_t hObj, const float* v) {
    HMODULE gs = GetModuleHandleA("GameServer.dll"); if (!gs || !hObj) return false;
    uint32_t iface = 0, vt = 0, fn = 0;
    FoRd32((uintptr_t)gs + (0x106526C0 - kFoGhidraGameServerBase), &iface); if (!iface) return false;
    FoRd32(iface, &vt); if (!vt) return false; FoRd32(vt + 0x18, &fn); if (!fn) return false;
    bool ok = true;
    __try {
        __asm {
            mov ecx, iface
            push 0
            push v
            push hObj
            call fn
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    return ok;
}
// Memory snapshot for offline diffing: server CPlayerObj (host / enemy bot i=1 / ally bot i=5) and the matching client info nodes,
// to find which fields differ between "same team as host" and "other team" (damage, name tags).
static void FoDumpBlob(FILE* f, uint32_t tag, uint32_t addr, uint32_t len) {
    if (!f || !addr) return;
    fwrite(&tag, 4, 1, f); fwrite(&addr, 4, 1, f); fwrite(&len, 4, 1, f);
    for (uint32_t k = 0; k < len; k += 4) { uint32_t q = 0; if (!FoRd32(addr + k, &q)) q = 0xDEADBEEF; fwrite(&q, 4, 1, f); }
}
static uint32_t FoFindInfoNode(uint8_t wantUi) {
    HMODULE hgc = GetModuleHandleA("GameClient.dll"); if (!hgc) return 0;
    const uintptr_t d = (uintptr_t)hgc - kFoGhidraGameClientBase;
    uint32_t node = 0; FoRd32(kFoGcPlayerListHead + d, &node);
    for (int n = 0; node && n < 16; n++) { uint8_t ui = 0xFF; uint32_t nx = 0; FoRd8(node + 0x632, &ui); FoRd32(node + 0x84C, &nx); if (ui == wantUi) return node; node = nx; }
    return 0;
}
static void FoDumpPlayers() {
    FILE* f = nullptr; if (fopen_s(&f, "C:\\fearonline\\tools\\fobot\\dump_players.bin", "wb") != 0 || !f) return;
    static const int idx[3] = {0, 1, 5};   // host, enemy bot (raw team 1), ally bot (raw team 2)
    static const uint8_t ui[3] = {1, 2, 6};
    for (int k = 0; k < 3; k++) {
        if (idx[k] >= g_FoPlCount) continue;
        uint32_t hObj = 0, hb = 0; FoRd32(g_FoPlObj[idx[k]] + 4, &hObj); FoRd32(g_FoPlObj[idx[k]] + 0x3CC, &hb);
        FoDumpBlob(f, 1 + k, g_FoPlObj[idx[k]], 0x1800);
        FoDumpBlob(f, 21 + k, hObj, 0x200);
        FoDumpBlob(f, 31 + k, hb, 0x200);
        FoDumpBlob(f, 11 + k, FoFindInfoNode(ui[k]), 0x850);
    }
    fclose(f);
    Log("[DumpPlayers] wrote dump_players.bin (count=%d)", g_FoPlCount);
}
// Room-table entries for the emulated clients. CPlayerObj::ClientRespawn (GameServer 0x10178C40) looks the player's userIdx up in the
// 20-entry user table of the host data (hostdata+0x388, 0x60 bytes each: +0 userIdx, +4 present, +8 state (3 = in round), +0xD loaded,
// +0x14 model item, +0x18.. weapon items; 0 = defaults) and returns WITHOUT respawning when it is missing -- then the server player
// object has no character model / weapons (dims 1x1x1, no hit box nodes): invulnerable. Real players are added by the match service.
static bool FoUserIdxOfClient(uint32_t hClient, uint8_t* ui) {
    HMODULE gs = GetModuleHandleA("GameServer.dll"); if (!gs) return false;
    uint32_t mgr = 0, first = 0, last = 0;
    FoRd32((uintptr_t)gs + (kFoGhidraGsConnMgrPtr - kFoGhidraGameServerBase), &mgr);
    if (!mgr) return false; FoRd32(mgr + 4, &first); FoRd32(mgr + 8, &last);
    for (uint32_t p = first; p && p < last && p - first < 0x80; p += 4) {
        uint32_t gcd = 0, h = 0; FoRd32(p, &gcd); if (!gcd) continue; FoRd32(gcd + 0x1E4, &h);
        if (h == hClient) { uint8_t u = 0; if (!FoRd8(gcd + 0x8C4, &u)) return false; *ui = u; return true; }
    }
    return false;
}
static bool FoRoomSetEntry(int ui) {
    uint8_t* hd = g_ServerHostDataBuffer; int slot = -1;
    for (int k = 0; k < 20; k++) {
        uint32_t cur = *reinterpret_cast<uint32_t*>(hd + 0x388 + k * 0x60);
        if (cur == (uint32_t)ui) { slot = k; break; }
        if (slot < 0 && cur == 0 && k > 0) slot = k;
    }
    if (slot < 0) return false;
    uint8_t* e = hd + 0x388 + slot * 0x60;
    if (*reinterpret_cast<uint32_t*>(e) == (uint32_t)ui && e[4] == 1) return true;
    *reinterpret_cast<uint32_t*>(e + 0x0) = (uint32_t)ui;
    e[0x4] = 1;                                         // present
    *reinterpret_cast<uint32_t*>(e + 0x8) = 3;          // state: in round
    e[0xD] = 1;                                         // loaded
    Log("[RoomTbl] entry userIdx=%d in room-table slot %d (hostdata+0x%X)", ui, slot, 0x388 + slot * 0x60);
    return true;
}
// CPlayerObj::ClientRespawn(mode) = GameServer 0x10178C40 (__thiscall, ret 4); the message handler 0x100DE3F0 reads the mode byte
// from the client's gid-0x52 message (no payload -> 0 = table path).
static void FoCallClientRespawn(uint32_t player, uint32_t mode) {
    HMODULE gs = GetModuleHandleA("GameServer.dll"); if (!gs || !player) return;
    const uint32_t fn = (uint32_t)(uintptr_t)gs + (0x10178C40 - (uint32_t)kFoGhidraGameServerBase);
    __try {
        __asm {
            mov ecx, player
            push mode
            call fn
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[Respawn] exception calling ClientRespawn"); }
}
// Call a GameServer function by its Ghidra address: __thiscall/__fastcall with ECX = `ecx`, no stack args. Returns EAX (0 + *ok=false on exception).
static uint32_t FoGsCall0(uint32_t ghidraAddr, uint32_t thisPtr, bool* ok = nullptr) {
    HMODULE gs = GetModuleHandleA("GameServer.dll"); if (ok) *ok = false; if (!gs) return 0;
    const uint32_t fn = (uint32_t)(uintptr_t)gs + (ghidraAddr - (uint32_t)kFoGhidraGameServerBase); uint32_t r = 0;
    __try { __asm { mov ecx, thisPtr
                    call fn
                    mov r, eax } if (ok) *ok = true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("[Respawn] exception in GameServer function 0x%08X", (unsigned)ghidraAddr); }
    return r;
}
// Virtual call obj->vtbl[off/4]() with no arguments.
static uint32_t FoGsVCall0(uint32_t obj, uint32_t off, bool* ok = nullptr) {
    uint32_t vt = 0, fn = 0, r = 0; if (ok) *ok = false;
    if (!FoRd32(obj, &vt) || !vt || !FoRd32(vt + off, &fn) || !fn) return 0;
    __try { __asm { mov ecx, obj
                    call fn
                    mov r, eax } if (ok) *ok = true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("[Respawn] exception in virtual call +0x%X", (unsigned)off); }
    return r;
}
// The engine's own client -> player object lookup (what the message handler 0x100DE3F0 does before ClientRespawn):
// hObj = g_pLTServer->vtbl[+0x1E8](client) (thiscall, 1 stack arg); CPlayerObj* = g_pLTServer[+0x5C](hObj) (function pointer member).
// A dead player's CPlayerObj may be destroyed and re-created at another address -- this always finds the live one.
static uint32_t FoGsClientPlayerObj(uint32_t client) {
    HMODULE gs = GetModuleHandleA("GameServer.dll"); if (!gs || !client) return 0;
    uint32_t pLt = 0, vt = 0, fnGet = 0, fnCast = 0, hObjC = 0, r = 0, savedEsp = 0;
    if (!FoRd32((uintptr_t)gs + 0x6371C0, &pLt) || !pLt || !FoRd32(pLt, &vt) || !vt || !FoRd32(vt + 0x1E8, &fnGet) || !fnGet || !FoRd32(pLt + 0x5C, &fnCast) || !fnCast) return 0;
    __try {
        __asm { mov ecx, pLt
                push client
                call fnGet
                mov hObjC, eax }
        if (!hObjC) return 0;
        __asm { mov savedEsp, esp
                push hObjC
                call fnCast
                mov esp, savedEsp
                mov r, eax }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    return r;
}
// ---------------------------------------------------------------------------------------------
// Roster engine side: launch / stop the in-process bots (see fo_botnet.inc for the seat logic)
// ---------------------------------------------------------------------------------------------
static bool FoRosterMapPoint(int ui, float* x, float* y, float* z) {
    const FoCatMap* cm = g_FoRoom.active ? FoMapFind(g_FoRoom.mapIndex) : nullptr;
    const FoBotMap* bm = FoBotMapFor(cm ? cm->mapName : nullptr);
    if (!bm) return false;
    const bool ally = FoRosterBotIsAlly(ui);
    int ord = 0;
    for (int u = 2; u < ui; u++) if ((g_FoRoster[u].state == 1 || g_FoRoster[u].state == 2) && FoRosterBotIsAlly(u) == ally) ord++;
    const FoBotPoint& pt = ally ? bm->allies[ord % bm->nAllies] : bm->enemies[ord % bm->nEnemies];
    *x = pt.x; *z = pt.z; *y = pt.floorY + kFoStandAboveFloor;
    return true;
}
static void FoRosterLaunch(int ui) {
    FoRosterSlot& sl = g_FoRoster[ui];
    FoBot* b = new FoBot();
    b->cfg.userIdx = ui;
    b->cfg.team = FoRosterBotIsAlly(ui) ? 2 : 1;           // raw team of the F5/3 profile: the host plays on server team index 1 (raw 0), allies = raw 2, enemies = raw 1
    b->cfg.block = ui - 2; b->cfg.move = (ui == 4 || ui == 8) ? 2 : 1;
    b->cfg.place = FoRosterMapPoint(ui, &b->cfg.x, &b->cfg.y, &b->cfg.z);
    strcpy_s(b->nick, sizeof(b->nick), FoBotNick(ui));
    FoWriteBotUserEquip(ui, sl.side);
    b->thread = CreateThread(nullptr, 0, FoBotThreadProc, b, 0, nullptr);
    sl.bot = b; sl.state = 2;
    Log("[Roster] bot userIdx=%d launched: side=%d raw team=%d (%s) target=(%.1f, %.1f, %.1f) place=%d", ui, sl.side, (int)b->cfg.team, FoRosterBotIsAlly(ui) ? "ally" : "enemy", b->cfg.x, b->cfg.y, b->cfg.z, (int)b->cfg.place);
}
// called when the match is created (Start Host): the planned bots become engine clients as soon as the server socket answers
static void FoRosterStartMatch() {
    FoRosterLoadCfg();
    if (!g_FoNetT0) g_FoNetT0 = GetTickCount();
    { static bool wsa = false; if (!wsa) { wsa = true; WSADATA d; WSAStartup(MAKEWORD(2, 2), &d); } }
    FoRosterReconcile(g_FoMyTeam);
    for (int ui = 2; ui <= kFoRosterMax; ui++) if (g_FoRoster[ui].state == 1) FoRosterLaunch(ui);
}
static void FoRosterRetire(int ui) {   // after the bot thread ended: free the slot, the user-table entry and the player-array entries
    FoRosterSlot& sl = g_FoRoster[ui];
    if (sl.bot) { const int eid = (int)sl.bot->engId; for (int i = 0; i < g_FoPlCount; i++) if (g_FoPlEng[i] == eid && eid >= 0) g_FoPlGone[i] = 1; }
    FoClearBotUserEquip(ui);
    InterlockedExchange(&g_FoBotSh[ui & 31].valid, 0); InterlockedExchange(&g_FoBotSh[ui & 31].dead, 0); InterlockedExchange(&g_FoBotSh[ui & 31].alive, 0);
    if (sl.bot) { if (sl.bot->thread) CloseHandle(sl.bot->thread); delete sl.bot; sl.bot = nullptr; }
}
static void FoRosterTick() {
    static DWORD s_next = 0; const DWORD now = GetTickCount();
    if ((int)(now - s_next) < 0) return;
    s_next = now + 250;
    for (int ui = 2; ui <= kFoRosterMax; ui++) {
        FoRosterSlot& sl = g_FoRoster[ui];
        if (sl.state == 1 && g_FoMatchActive) { FoRosterLaunch(ui); }
        else if (sl.state == 2 && !g_FoMatchActive) {   // match over: the engine server is gone, the bots just stop
            if (sl.bot) InterlockedExchange(&sl.bot->stop, 1);
            sl.state = 3; sl.leaveAt = now;
        } else if (sl.state == 3) {
            FoBot* b = sl.bot;
            if (b && b->engId >= 0 && g_FoMatchActive && now - sl.leaveAt < 6000) {   // ask the engine to drop the client (server thread does it)
                const LONG bit = 1L << (b->engId & 31);
                if (b->engId < 32) InterlockedOr(&g_FoKickLo, bit); else InterlockedOr(&g_FoKickHi, bit);
            }
            const bool ended = !b || b->done;
            if (ended && (!b || b->engId < 0 || now - sl.leaveAt > 1500)) {
                FoRosterRetire(ui);
                sl.state = (g_FoRoom.active && !g_FoMatchActive && sl.side) ? 1 : 0;   // back in the room the seat is planned again
                if (sl.recycle && g_FoMatchActive && sl.side) { sl.state = 1; Log("[Roster] bot userIdx=%d re-joins the running match", ui); }   // dead bot: leave + join again = respawn
                sl.recycle = 0;
                if (sl.state == 0) sl.side = 0;
            }
        }
    }
}
static void FoRosterShutdownAll() { for (int ui = 2; ui <= kFoRosterMax; ui++) if (g_FoRoster[ui].bot) InterlockedExchange(&g_FoRoster[ui].bot->stop, 1); }
static void FoBotRoomEntries() { FoRosterTick(); }
// ---------------------------------------------------------------------------------------------
// Players table: shared state for the bot threads + log
// ---------------------------------------------------------------------------------------------
static void FoPlayersPosTick() {
    static DWORD s_next = 0; static int s_n = 0;
    if (g_FoPlCount == 0) return;
    const DWORD now = GetTickCount();
    if ((int)(now - s_next) < 0) return;
    s_next = now + 1000; s_n++;
    HMODULE gs = GetModuleHandleA("GameServer.dll"); if (!gs) return;
    uint32_t mgr = 0, first = 0, last = 0;
    FoRd32((uintptr_t)gs + (kFoGhidraGsConnMgrPtr - kFoGhidraGameServerBase), &mgr);
    if (mgr) { FoRd32(mgr + 4, &first); FoRd32(mgr + 8, &last); }
    for (int i = 0; i < g_FoPlCount; i++) {
        if (g_FoPlGone[i]) continue;
        {   // follow the live CPlayerObj of this client (it can be destroyed + re-created after a death)
            const uint32_t cur = FoGsClientPlayerObj(g_FoPlClient[i]);
            static bool s_lkLogged[64];
            uint32_t ch = 0; uint8_t cs = 0xFF; if (cur) { FoRd32(cur + 4, &ch); FoRd8(cur + 0x129C, &cs); }
            if (!s_lkLogged[i]) { s_lkLogged[i] = true; Log("[Obj] lookup check slot %d client 0x%08X: engine says CPlayerObj 0x%08X (hObj 0x%08X state %u), tracked 0x%08X", i, g_FoPlClient[i], cur, ch, (unsigned)cs, g_FoPlObj[i]); }
            if (cur && ch && cs <= 9 && cur != g_FoPlObj[i]) {
                Log("[Obj] slot %d client 0x%08X: CPlayerObj 0x%08X -> 0x%08X (hObj 0x%08X, state %u)", i, g_FoPlClient[i], g_FoPlObj[i], cur, ch, (unsigned)cs);
                g_FoPlObj[i] = cur; g_FoPlRespTries[i] = 0;
            }
        }
        uint32_t hObj = 0; FoRd32(g_FoPlObj[i] + 4, &hObj);
        uint32_t raw[3] = {0, 0, 0};
        if (hObj) for (int k = 0; k < 3; k++) FoRd32(hObj + 0x18 + 4 * k, &raw[k]);
        float v[3]; memcpy(v, raw, sizeof(v));
        uint8_t uidx = 0xFF, team = 0xFF, code = 0xFF; uint32_t gcdPtr = 0;
        for (uint32_t p = first; p && p < last && p - first < 0x80; p += 4) {
            uint32_t gcd = 0, h = 0; FoRd32(p, &gcd); if (!gcd) continue; FoRd32(gcd + 0x1E4, &h);
            if (h == g_FoPlClient[i]) { gcdPtr = gcd; g_FoPlGcd[i] = gcd; FoRd8(gcd + 0x8C4, &uidx); FoRd8(gcd + 0x8C5, &team); FoRd8(gcd + 0x2FD, &code); break; }
        }
        // Where does GameClientData keep its CPlayerObj*? (a dead player's object is destroyed and a new one (state 0) is created -- this pointer follows it)
        if (gcdPtr) {
            if (g_FoGcdObjOff < 0) {
                uint8_t st = 0xFF; FoRd8(g_FoPlObj[i] + 0x129C, &st);
                if (st <= 5 && g_FoPlObj[i]) {
                    for (uint32_t o = 0; o < 0x2000; o += 4) { uint32_t v = 0; if (FoRd32(gcdPtr + o, &v) && v == g_FoPlObj[i]) { Log("[Obj] GameClientData(0x%08X) holds CPlayerObj 0x%08X at +0x%X", gcdPtr, v, o); if (g_FoGcdObjOff < 0) g_FoGcdObjOff = (int)o; } }
                }
            } else {
                uint32_t cur = 0; FoRd32(gcdPtr + (uint32_t)g_FoGcdObjOff, &cur);
                if (cur && cur != g_FoPlObj[i]) { Log("[Obj] player slot %d (userIdx %u): CPlayerObj 0x%08X -> 0x%08X", i, (unsigned)uidx, g_FoPlObj[i], cur); g_FoPlObj[i] = cur; g_FoPlRespTries[i] = 0; hObj = 0; FoRd32(cur + 4, &hObj); for (int k = 0; k < 3; k++) FoRd32(hObj + 0x18 + 4 * k, &raw[k]); memcpy(v, raw, sizeof(v)); }
            }
        }
        if (uidx < 40) {
            FoBotSh& sh = g_FoBotSh[uidx & 31];
            sh.pos[0] = v[0]; sh.pos[1] = v[1]; sh.pos[2] = v[2];
            if (!sh.valid) { sh.weapWant = -1; sh.weapCur = -1; sh.animLo = -1; sh.animUp = -1; sh.hp = 0; sh.objId = -1; sh.objSer = 0; sh.ammoIdx = -1; sh.fireAt = 0; sh.reloading = 0; }
            sh.team = team; sh.code = code; InterlockedExchange(&sh.valid, 1);
        }
        {   // every player-state change (alive / dying / dead / waiting for respawn) as soon as it happens
            uint8_t* const s_lastSt = g_FoPlLastSt; bool* const s_haveSt = g_FoPlHaveSt;
            uint8_t st0 = 0xFF; FoRd8(g_FoPlObj[i] + 0x129C, &st0);
            const bool wasAlive = s_haveSt[i] && s_lastSt[i] == 1;   // alive last second and not any more = died (the engine now swaps in a fresh state-0 object at once)
            if (!s_haveSt[i] || s_lastSt[i] != st0) { Log("[State] t=%d userIdx=%u player state %u -> %u at (%.1f, %.1f, %.1f) hObj=0x%08X obj=0x%08X", s_n, (unsigned)uidx, s_haveSt[i] ? (unsigned)s_lastSt[i] : 255u, (unsigned)st0, v[0], v[1], v[2], hObj, g_FoPlObj[i]); s_lastSt[i] = st0; s_haveSt[i] = true; }
            // dead = the player object is dying / waiting / gone (state 2,3,4 or >5 = freed memory, hObj 0); alive = state 1 with a live hObject.
            // State 0 / 5 only count once a death was seen (the very first spawn is requested separately).
            bool* const s_seenDeath = g_FoPlSeenDeath;
            const bool bad = (st0 == 2 || st0 == 3 || st0 == 4 || st0 > 5 || (st0 == 1 && !hObj) || (wasAlive && st0 != 1));
            static DWORD s_deadAt[64];
            if (bad) { if (!s_seenDeath[i]) s_deadAt[i] = GetTickCount() | 1; s_seenDeath[i] = true; }
            const bool dead = bad || (s_seenDeath[i] && (st0 == 0 || st0 == 5));
            if (st0 == 1 && hObj) s_seenDeath[i] = false;
            if (uidx < 40) InterlockedExchange(&g_FoBotSh[uidx & 31].dead, dead ? 1 : 0);
            // Respawn from the server side: the object of a dead bot is re-created in state 0 ("initial") and nobody spawns it -- call
            // CPlayerObj::ClientRespawn on it (mode 4 forced / mode 1 requested; the engine ignores it in states 2/3/4 = still dying).
            if (uidx >= 2 && uidx < 40 && g_FoBotDirectRespawn && dead && s_seenDeath[i] && (st0 == 0 || st0 == 5) && hObj &&
                g_FoPlRespTries[i] < 8 && (int)(GetTickCount() - s_deadAt[i]) >= g_FoBotRespawnDelayMs && (int)(GetTickCount() - g_FoPlRespAt[i]) > 0) {
                const uint32_t mode = 1;   // mode 4 = forced spawn: skips the step that clears the invulnerability set in state 0 (such bots could not be hurt)
                g_FoPlRespTries[i]++; g_FoPlRespAt[i] = GetTickCount() + 1500;
                Log("[Respawn] userIdx=%u: calling ClientRespawn(obj 0x%08X, mode %u) try %d (state %u)", (unsigned)uidx, g_FoPlObj[i], mode, (int)g_FoPlRespTries[i], (unsigned)st0);
                FoCallClientRespawn(g_FoPlObj[i], mode);
            }
            // GENUINE in-match respawn. In the real game a dead player sits in state 2 (after 3 dying -> 4 dead, MultiplayerDeathDelay) and the game
            // mode (GameServer 0x101E05D0, called every frame) respawns every dead player for whom GameClientData::CanRespawn (0x101C1290) is true by
            // calling CPlayerObj::Respawn (0x10178B80) = SpawnPlayer(0,0) on the SAME object. Nothing re-joins. Here the emulated client has no
            // human to press a button, so after the death delay we run the same code the mode runs. Variants (by userIdx): even = Respawn on the
            // object; odd = the mode routine itself (respawns everybody who is eligible). Diagnostics of CanRespawn are logged for every try.
            static DWORD s_st2Since[64]; static uint8_t s_st2Tries[64];
            if (st0 != 2) { s_st2Since[i] = 0; if (st0 == 1) s_st2Tries[i] = 0; }
            else if (!s_st2Since[i]) s_st2Since[i] = GetTickCount() | 1;
            if (uidx >= 2 && uidx < 40 && g_FoBotDirectRespawn && st0 == 2 && s_st2Since[i] && (int)(GetTickCount() - s_st2Since[i]) > g_FoBotRespawnDelayMs &&
                s_st2Tries[i] < 60 && (int)(GetTickCount() - g_FoPlRespAt[i]) > 0) {
                s_st2Tries[i]++; g_FoPlRespAt[i] = GetTickCount() + 1000;
                bool ok1 = false, ok2 = false, ok3 = false;
                const uint32_t optp = FoGsCall0(0x1025b190, 0, &ok1);
                uint32_t gA4 = 0, g220 = 0, c1f4 = 0, c294 = 0; uint8_t c23e = 0, c230 = 0, c240 = 0, o_a4 = 0, o_220 = 0;
                FoRd8(optp + 0xA4, &o_a4); FoRd8(optp + 0x220, &o_220);
                if (gcdPtr) { FoRd32(gcdPtr + 0x1F4, &c1f4); FoRd8(gcdPtr + 0x23E, &c23e); FoRd32(gcdPtr + 0x294, &c294); FoRd8(gcdPtr + 0x230, &c230); FoRd8(gcdPtr + 0x240, &c240); }
                const uint32_t can = gcdPtr ? (FoGsCall0(0x101C1290, gcdPtr, &ok2) & 0xFF) : 0xFFFFFFFFu;
                const uint32_t isDead = FoGsVCall0(g_FoPlObj[i], 0xDC, &ok3) & 0xFF;
                (void)gA4; (void)g220;
                Log("[Respawn] userIdx=%u in state 2 for %d ms: try %d | CanRespawn=%d (gcd 0x%08X +1F4=0x%X +23E=%u +294=0x%X +230=%u +240=%u; opt+A4=%u opt+220=%u) IsDead=%u",
                    (unsigned)uidx, (int)(GetTickCount() - s_st2Since[i]), (int)s_st2Tries[i], (int)can, gcdPtr, c1f4, (unsigned)c23e, c294, (unsigned)c230, (unsigned)c240, (unsigned)o_a4, (unsigned)o_220, (unsigned)isDead);
                // (the whole mode routine 0x101E05D0 crashed the client update when run from here -- it also touches the host's player; Respawn on the bot's own object is enough)
                // CPlayerObj::Respawn only spawns in multiplayer when GetServerHostData()+0x34 == 5 (match state "playing", normally kept by the master
                // server); in the first run the state after the call stayed 2, so the value is forced to 5 around the call and restored.
                const uint32_t hd34 = HD32(0x34); HD32(0x34) = 5;
                FoGsCall0(0x10178B80, g_FoPlObj[i], &ok3);
                HD32(0x34) = hd34;
                Log("[Respawn] userIdx=%u: CPlayerObj::Respawn(0x%08X) called (host-data state +0x34 was %u, forced 5 for the call)", (unsigned)uidx, g_FoPlObj[i], (unsigned)hd34);
                uint8_t stAfter = 0xFF; FoRd8(g_FoPlObj[i] + 0x129C, &stAfter);
                Log("[Respawn] userIdx=%u: player state after the call = %u", (unsigned)uidx, (unsigned)stAfter);
            }
            // A dead bot that no respawn request brought back is recycled: it leaves and joins again (a fresh player object = alive).
            static DWORD s_deadSince[40];
            if (uidx >= 2 && uidx < 40 && g_FoBotRecycle) {
                if (!dead) s_deadSince[uidx] = 0;
                else if (!s_deadSince[uidx]) s_deadSince[uidx] = GetTickCount() ? GetTickCount() : 1;
                else if ((int)(GetTickCount() - s_deadSince[uidx]) > g_FoBotRecycleMs && uidx <= kFoRosterMax && g_FoRoster[uidx].state == 2) {
                    Log("[Roster] bot userIdx=%d is dead (object gone) for %d ms -> leave + re-join", uidx, g_FoBotRecycleMs);
                    g_FoRoster[uidx].recycle = 1; g_FoRoster[uidx].state = 3; g_FoRoster[uidx].leaveAt = GetTickCount();
                    if (g_FoRoster[uidx].bot) InterlockedExchange(&g_FoRoster[uidx].bot->stop, 1);
                    s_deadSince[uidx] = 0;
                }
            }
        }
        if (s_n <= 12 || s_n % 5 == 0) {
            uint8_t st = 0xFF, f19 = 0xFF; FoRd8(g_FoPlObj[i] + 0x129C, &st); FoRd8(g_FoPlObj[i] + 0xF19, &f19);
            Log("[Pos] t=%d userIdx=%u team=%u code=%u state=%u f19=%u pos=(%.1f, %.1f, %.1f)", s_n, (unsigned)uidx, (unsigned)team, (unsigned)code, (unsigned)st, (unsigned)f19, v[0], v[1], v[2]);
        }
    }
}
// ILTCommon::SetObjectFlags(hObj, OFT_Flags = 0, flags, mask): g_pCommonLT = *(GameServer+0x6526C8), vtable slot +0x14, thiscall, 4 stack
// arguments removed by the callee (as called at GameServer 0x100467E1). FLAG_VISIBLE = 1.
static void FoGsSetVisible(uint32_t hObj, bool visible) {
    HMODULE gs = GetModuleHandleA("GameServer.dll"); if (!gs || !hObj) return;
    uint32_t common = 0, vt = 0, fn = 0;
    if (!FoRd32((uintptr_t)gs + 0x6526C8, &common) || !common || !FoRd32(common, &vt) || !vt || !FoRd32(vt + 0x14, &fn) || !fn) return;
    const uint32_t fl = visible ? 1u : 0u;
    __try { __asm { push 1
                    push fl
                    push 0
                    push hObj
                    mov ecx, common
                    call fn } }
    __except (EXCEPTION_EXECUTE_HANDLER) { static int n = 0; if (n++ < 5) Log("[Hide] exception in SetObjectFlags(0x%08X)", hObj); }
}
// The player's model and everything attached to it (CAttachments* at CPlayerObj+0x15C; layout: see the HandleDeath tap).
static void FoGsSetAttachmentsVisible(uint32_t obj, uint32_t hObj, bool visible);
static void FoGsSetPlayerVisible(uint32_t obj, uint32_t hObj, bool visible) {
    FoGsSetVisible(hObj, visible);
    FoGsSetAttachmentsVisible(obj, hObj, visible);
}
static void FoGsSetAttachmentsVisible(uint32_t obj, uint32_t hObj, bool visible) {
    uint32_t att = 0, par = 0, first = 0, last = 0;
    if (!FoRd32(obj + 0x15C, &att) || !att || !FoRd32(att + 0xC, &par) || par != hObj) return;
    FoRd32(att + 0x24, &first); FoRd32(att + 0x28, &last);
    if (!first || last < first || last - first > 0x80) return;
    for (uint32_t p = first; p < last; p += 4) {
        uint32_t a = 0, inst = 0, ho = 0;
        if (FoRd32(p, &a) && a && FoRd32(a + 0x38, &inst) && inst && FoRd32(inst + 0x24, &ho) && ho) FoGsSetVisible(ho, visible);
    }
}
// 25 Hz light version of the position/code part of the tick above: a bot must send its spawn position the moment its (new) object is alive,
// with the movement code the server expects now. With the 1 Hz sample a respawned bot stayed at (0,0,0) for ~4 s and every bot hovered at
// the server spawn point (50 units above its own) at the start of the match.
static void FoPlayersFastSync() {
    static DWORD s_next = 0; const DWORD now = GetTickCount();
    if ((int)(now - s_next) < 0) return;
    s_next = now + 40;
    for (int i = 0; i < g_FoPlCount; i++) {
        if (g_FoPlGone[i] || !g_FoPlGcd[i]) continue;
        uint8_t uidx = 0xFF, code = 0xFF; FoRd8(g_FoPlGcd[i] + 0x8C4, &uidx); FoRd8(g_FoPlGcd[i] + 0x2FD, &code);
        if (uidx >= 40) continue;
        FoBotSh& sh = g_FoBotSh[uidx & 31]; if (!sh.valid) continue;
        uint32_t obj = FoGsClientPlayerObj(g_FoPlClient[i]); if (!obj) obj = g_FoPlObj[i];
        uint32_t h = 0; uint8_t cs = 0xFF; FoRd32(obj + 4, &h); FoRd8(obj + 0x129C, &cs);
        if (!h || cs > 9) { InterlockedExchange(&sh.alive, 0); continue; }
        // first spawn in this match: keep the bot (and its gear) invisible until spawnHide ms after it came alive, then show it once
        if (g_FoBotSpawnHideMs > 0 && g_FoPlHide[i] != 3 && uidx >= 2 && uidx <= kFoRosterMax && g_FoRoster[uidx].bot) {
            if (g_FoPlHide[i] == 0) { g_FoPlHide[i] = 1; g_FoPlHideSince[i] = now; }
            if (g_FoPlHide[i] == 1 && cs == 1) { g_FoPlHide[i] = 2; g_FoPlShowAt[i] = now + (DWORD)g_FoBotSpawnHideMs; }
            const bool show = (g_FoPlHide[i] == 2 && (int)(now - g_FoPlShowAt[i]) >= 0) || (int)(now - g_FoPlHideSince[i]) > 30000;
            FoGsSetPlayerVisible(obj, h, show);
            if (show) { g_FoPlHide[i] = 3; Log("[Hide] bot userIdx=%u is visible now (%d ms after its first spawn)", (unsigned)uidx, g_FoBotSpawnHideMs); }
        }
        // Gear in the air after a death: the engine swaps in a fresh CPlayerObj (state 0) at the place of death at once. Its model is hidden
        // until the respawn, but its new headset / goggles are separate objects and stay visible -- they hang where the head was until the
        // bot respawns. So: attachments of a bot object that is not alive are hidden, and shown again when it is alive.
        if (uidx >= 2 && uidx <= kFoRosterMax && g_FoRoster[uidx].bot) {
            static uint8_t s_gv[64]; static DWORD s_gAt[64], s_gChg[64]; static uint32_t s_gObj[64];   // 1 = hidden, 2 = shown
            const bool hideWin = (g_FoBotSpawnHideMs > 0 && g_FoPlHide[i] != 3);
            const uint8_t want = (cs == 1 && !hideWin) ? 2 : 1;
            if (s_gObj[i] != obj || s_gv[i] != want) { s_gObj[i] = obj; s_gv[i] = want; s_gChg[i] = now; s_gAt[i] = now - 1000; }
            // hidden: refresh 4 times a second (attachments can be created late); shown: only during the first 1.5 s after the change
            const bool due = (want == 1) ? ((int)(now - s_gAt[i]) >= 250) : ((int)(now - s_gChg[i]) < 1500 && (int)(now - s_gAt[i]) >= 100);
            if (due && !hideWin) { s_gAt[i] = now; FoGsSetAttachmentsVisible(obj, h, want == 2); }
        }
        uint32_t raw[3] = {0, 0, 0}; for (int k = 0; k < 3; k++) FoRd32(h + 0x18 + 4 * k, &raw[k]);
        memcpy(sh.pos, raw, sizeof(raw)); sh.code = code;
        InterlockedExchange(&sh.alive, cs == 1 ? 1 : 0);
        FoGsPlayerInfoTick((int)uidx, obj, cs == 1, uidx >= 2 && uidx <= kFoRosterMax && g_FoRoster[uidx].bot != nullptr);   // hit points, weapon in the hands
    }
}
#include "fo_nav.inc"            // navigation graph from the collision geometry + bots walking on it
// "+nohud 1" on the command line: no HUD and no first-person weapon / hands (for fly-throughs of empty maps).
//   HUD: console variable DrawInterface = 0 -- the interface draw (GameClient 0x10293BE0) needs DrawInterface > 0.
//        ILTClient::SetConsoleVariableFloat = vtable slot +0x140 of g_pLTClient (*(GameClient+0x4AC068)), thiscall (name, float).
//   weapon / hands: PlayerWeaponMgr::HideWeapons (GameClient 0x102C8900, thiscall, 1 argument) on the local player's weapon manager:
//        player = FUN_1013ADA0(client shell = *(GameClient+0x4A8714)), manager = *(player + 0x77C). Repeated twice a second because
//        the game shows the weapon again on a weapon change / respawn.
static void FoNoHudTick() {
    static int s_init = 0; static DWORD s_next = 0; static int s_log = 0;
    if (!s_init) { s_init = 1; const int v = FoCmdLineInt("nohud"); g_FoNoHud = (v > 0); if (v >= 0) Log("[NoHud] command line: +nohud %d", v); }
    if (!g_FoNoHud) return;
    const DWORD now = GetTickCount(); if ((int)(now - s_next) < 0) return; s_next = now + 500;
    HMODULE gc = GetModuleHandleA("GameClient.dll"); if (!gc) return;
    const uintptr_t base = (uintptr_t)gc;
    uint32_t ltClient = 0, vt = 0, fnSet = 0;   // not "lt": LT is an operator of the inline assembler
    if (FoRd32(base + 0x4AC068, &ltClient) && ltClient && FoRd32(ltClient, &vt) && vt && FoRd32(vt + 0x140, &fnSet) && fnSet) {
        static const char kName[] = "DrawInterface"; const char* pn = kName;
        const uint32_t fv = g_FoMatchActive ? 0u : 0x3F800000u;   // 0.0 in a match, 1.0 (menus stay usable) outside
        __try { __asm { push fv
                        push pn
                        mov ecx, ltClient
                        call fnSet } static int s_last = -1; if (s_last != (int)fv) { s_last = (int)fv; Log("[NoHud] DrawInterface = %d", fv ? 1 : 0); } }
        __except (EXCEPTION_EXECUTE_HANDLER) { if (s_log < 3) Log("[NoHud] exception while setting DrawInterface"); }
    }
    uint32_t shell = 0, player = 0, mgr = 0;
    if (g_FoMatchActive && FoRd32(base + 0x4A8714, &shell) && shell) {
        const uint32_t fnGet = (uint32_t)base + 0x13ADA0, fnHide = (uint32_t)base + 0x2C8900;
        __try {
            __asm { mov ecx, shell
                    call fnGet
                    mov player, eax }
            if (player && FoRd32(player + 0x77C, &mgr) && mgr) {
                uint32_t arr = 0; FoRd32(mgr + 0x198, &arr);
                if (arr) { __asm { push 1
                                   mov ecx, mgr
                                   call fnHide }
                           static bool s_w = false; if (!s_w) { s_w = true; Log("[NoHud] first-person weapons hidden (player 0x%08X, weapon manager 0x%08X)", player, mgr); } }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { if (s_log < 3) Log("[NoHud] exception while hiding the first-person weapon"); }
    }
    s_log++;
}
static void FoMatchEndTick();   // fo_exports.inc: delivers the game-end answer after Send_HOST_GAME_TIMEOUT
static void FoBotProbeTick() {
    FoMatchEndTick();
    FoNoHudTick();
    FoBotRoomEntries();
    FoPlayersPosTick();
    FoPlayersFastSync();
    FoNavTick();
    FoPktHookInstall();
    FoIfHookInstall();
    FoEngTapsInstall();
    FoGsTapInstall();
    FoScoreDiagTick();
    static DWORD s_matchSeen = 0;          // GetTickCount when the match became active
    static DWORD s_nextMarkerCheck = 0;
    static int   s_phase = 0;              // 0 idle, 1 fired / watching, 2 done
    static DWORD s_firedAt = 0, s_nextDump = 0;
    static int   s_dumps = 0;

    const DWORD now = GetTickCount();
    if (s_phase == 2) return;
    if (!g_FoMatchActive) { s_matchSeen = 0; if (s_phase == 1) { s_phase = 2; Log("[Bot] match ended -- probe stopped"); } return; }
    if (!s_matchSeen) s_matchSeen = now;

    if (s_phase == 0) {
        if (now - s_matchSeen < 20000) return;                 // let the world finish loading
        if ((int)(now - s_nextMarkerCheck) < 0) return;
        s_nextMarkerCheck = now + 1000;
        FILE* f = nullptr;
        if (fopen_s(&f, kFoBotMarker, "rb") != 0 || !f) return;
        char name[32] = {0}; size_t n = fread(name, 1, sizeof(name) - 1, f); fclose(f);
        DeleteFileA(kFoBotMarker);
        // nickname: first line, ASCII, <= 15 chars; default "Bot01"
        wchar_t wname[32] = {0}; int len = 0;
        for (size_t i = 0; i < n && len < 15 && name[i] >= 32 && name[i] < 127; i++) wname[len++] = (wchar_t)name[i];
        if (!len) { wcscpy_s(wname, L"Bot01"); len = 5; }
        // 0x58-byte connect blob: GameServer swaps adjacent u16 pairs over bytes 0..0x1F, so store the swapped form
        uint8_t blob[0x58]; memset(blob, 0, sizeof(blob));
        uint16_t* w = reinterpret_cast<uint16_t*>(blob);
        for (int i = 0; i < 16; i++) { const uint16_t c = (i <= len) ? (uint16_t)wname[i] : 0; w[i ^ 1] = c; }
        Log("[Bot] marker found -- probing AddClient(1, blob[0x58]) with nickname \"%ls\"", wname);
        FoBotDumpState("before");
        const bool ok = FoBotCallAddClient(1, blob, sizeof(blob));
        s_phase = 1; s_firedAt = now; s_nextDump = now + 500; s_dumps = 0;
        if (!ok) Log("[Bot] call did not succeed -- still watching state for 30 s");
        return;
    }

    // phase 1: watch
    if ((int)(now - s_nextDump) >= 0) {
        s_nextDump = now + 1000;
        char tag[24]; _snprintf_s(tag, sizeof(tag), _TRUNCATE, "t+%ds", (int)((now - s_firedAt) / 1000));
        FoBotDumpState(tag);
        if (++s_dumps >= 30) { s_phase = 2; Log("[Bot] probe finished (30 dumps)"); }
    }
}
