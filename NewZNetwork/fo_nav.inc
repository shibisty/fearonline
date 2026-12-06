// fo_nav.inc -- bot navigation (2026-12): a walkable-cell graph built AUTOMATICALLY from the map's collision geometry, like the AAS of
// Quake III (areas + reachability computed from the map, nothing placed by hand), but sampled at run time with the engine's own ray casts
// instead of an offline compiler: the result matches exactly what the server collides with (world, prefabs, invisible walls).
//
//   build   the first match on a map: flood fill from the players' spawn positions over a 40-unit grid. For every cell and each of its
//           4 neighbours: find the floor (ray down), check the slope, the head room (ray up) and that the way is free (horizontal rays at
//           3 heights + 2 side rays for the body width). Step up <= kStep, drop <= kDrop (one-way). A few ms per frame, the game keeps running.
//   cache   C:\fearonline\Bots\nav\<Map>.nav (binary) + <Map>.bmp (top-down picture for checking). Later matches load the file.
//   use     per bot: A* over the cells to a random far cell, the path is straightened (string pulling over the grid), the bot's position
//           moves along it at walking speed and is published to the bot thread (g_FoBotSh[ui].tgt / vel / navOn), which sends it in its
//           player updates (position is client-authoritative).
//
// Engine call: ILTServer::IntersectSegment = vtable slot +0x9C of g_pLTServer (*(GameServer+0x6526C4)), thiscall (IntersectQuery*, IntersectInfo*),
// ret 8, returns bool. Layouts as used by CWeaponPath (GameServer 0x102AC570): query +0x00 from, +0x0C to, +0x18 flags (0xF), +0x1C object
// filter fn (cdecl bool(HOBJECT, void* user)), +0x28 user data; info +0x00 point, +0x0C plane normal, +0x18 plane dist, +0x1C hObject,
// +0x20 / +0x24 = 0xFFFFFFFF.
#include <queue>
#include <unordered_map>
#include <cstdlib>

struct FoRayQ { float from[3], to[3]; uint32_t flags; void* filter; void* filter2; void* polyFilter; void* user; void* user2; uint32_t pad[8]; };
struct FoRayI { float pt[3]; float n[3]; float d; uint32_t hObj; uint32_t hPoly; uint32_t surf; uint32_t pad[14]; };

static const float kNavCell = 20.f;        // grid step (40 missed the narrow bridges between the balconies of TAM_Rooftop)
static const float kNavStep = 36.f;        // highest step a player walks up
static const float kNavDrop = 420.f;       // highest ledge a bot jumps off (one-way link)
static const float kNavJump = 104.f;       // highest obstacle / ledge a bot jumps onto (the kerbs of the bridges on TAM_Rooftop are exactly 100 high)
static const float kNavHead = 185.f;       // head room a standing player needs above the floor
static const float kNavCrouch = 118.f;     // head room a crouching player needs: lower places (and ways under something low) are passed crouched
static const uint8_t kNavLkCrouch = 0x10;  // link flag: this step is made crouched (low ceiling over one of the two cells or over the way between them)
static const float kNavSide = 22.f;        // half body width for the side rays
static const int   kNavMaxNodes = 400000;
// g_FoNavEnabled / g_FoNavSpeed / g_FoNavBudgetMs: fo_botnet.inc (bots.ini "nav=0|1", "moveSpeed=N", "navBudget=ms")

struct FoNavNode { int16_t ix, iz; float y; int32_t nb[4]; int32_t nextCol; uint8_t lk[4]; };   // nb: +x, -x, +z, -z (index or -1); lk: low 4 bits 0 walk, 1 drop, 2 jump; + kNavLkCrouch
static std::vector<uint8_t> g_FoNavSafe;                     // 1 = the bot can get back to the area's first cell from here (no trap below a drop)
static std::vector<int32_t> g_FoNavComp;                     // connected area of a cell (links taken both ways)
static std::vector<uint16_t> g_FoNavHeat;                    // extra cost of a cell for the path search (traffic of other bots, blocked ways; fo_ai.inc)
static bool g_FoNavDirty = false;                            // cells were added since the last save
static std::vector<FoNavNode> g_FoNavNodes;
static std::unordered_map<uint32_t, int32_t> g_FoNavCol;     // (ix, iz) -> first node of the column
static std::vector<int32_t> g_FoNavQueue; static size_t g_FoNavQHead = 0;
static int  g_FoNavState = 0;              // 0 idle, 2 running (cells are added whenever a player stands off the graph), 3 failed (this match)
static char g_FoNavMap[64] = "";
static uint32_t g_FoNavSrv = 0, g_FoNavFn = 0;
static uint32_t g_FoNavExcl[160]; static int g_FoNavExclN = 0;
static unsigned g_FoNavRays = 0, g_FoNavFaults = 0; static DWORD g_FoNavT0 = 0, g_FoNavNextLog = 0;
static const int kNavDX[4] = {1, -1, 0, 0}, kNavDZ[4] = {0, 0, 1, -1};

static uint32_t FoNavKey(int ix, int iz) { return ((uint32_t)(uint16_t)(int16_t)ix << 16) | (uint32_t)(uint16_t)(int16_t)iz; }
static bool __cdecl FoNavRayFilter(uint32_t hObj, void*) {           // players (and their hit boxes) are not part of the map
    for (int i = 0; i < g_FoNavExclN; i++) if (g_FoNavExcl[i] == hObj) return false;
    return true;
}
// true = something is hit between a and b; hit point / plane normal optional
static bool FoNavRay(const float* a, const float* b, float* hit = nullptr, float* nrm = nullptr) {
    if (!g_FoNavSrv || !g_FoNavFn) return false;
    FoRayQ q; memset(&q, 0, sizeof(q)); FoRayI inf; memset(&inf, 0, sizeof(inf));
    for (int k = 0; k < 3; k++) { q.from[k] = a[k]; q.to[k] = b[k]; }
    q.flags = 0xF; q.filter = (void*)&FoNavRayFilter;
    inf.hPoly = 0xFFFFFFFFu; inf.surf = 0xFFFFFFFFu;
    FoRayQ* pq = &q; FoRayI* pi = &inf; const uint32_t srv = g_FoNavSrv, fn = g_FoNavFn; uint32_t r = 0;
    g_FoNavRays++;
    __try { __asm { push pi
                    push pq
                    mov ecx, srv
                    call fn
                    movzx eax, al
                    mov r, eax } }
    __except (EXCEPTION_EXECUTE_HANDLER) { g_FoNavFaults++; return false; }
    if (!r) return false;
    if (hit) { hit[0] = inf.pt[0]; hit[1] = inf.pt[1]; hit[2] = inf.pt[2]; }
    if (nrm) { nrm[0] = inf.n[0]; nrm[1] = inf.n[1]; nrm[2] = inf.n[2]; }
    return true;
}
static int FoNavFindInCol(int ix, int iz, float y, float tol) {
    std::unordered_map<uint32_t, int32_t>::iterator it = g_FoNavCol.find(FoNavKey(ix, iz));
    if (it == g_FoNavCol.end()) return -1;
    int best = -1; float bd = tol;
    for (int n = it->second; n >= 0; n = g_FoNavNodes[(size_t)n].nextCol) { const float d = fabsf(g_FoNavNodes[(size_t)n].y - y); if (d <= bd) { bd = d; best = n; } }
    return best;
}
static int FoNavAddNode(int ix, int iz, float y) {
    if ((int)g_FoNavNodes.size() >= kNavMaxNodes || ix < -32000 || ix > 32000 || iz < -32000 || iz > 32000) return -1;
    FoNavNode n; n.ix = (int16_t)ix; n.iz = (int16_t)iz; n.y = y; n.nb[0] = n.nb[1] = n.nb[2] = n.nb[3] = -1; n.lk[0] = n.lk[1] = n.lk[2] = n.lk[3] = 0;
    g_FoNavDirty = true;
    const uint32_t key = FoNavKey(ix, iz);
    std::unordered_map<uint32_t, int32_t>::iterator it = g_FoNavCol.find(key);
    n.nextCol = (it == g_FoNavCol.end()) ? -1 : it->second;
    const int idx = (int)g_FoNavNodes.size();
    g_FoNavNodes.push_back(n); g_FoNavCol[key] = idx; g_FoNavQueue.push_back(idx);
    return idx;
}
static float FoNavX(int ix) { return ((float)ix + 0.5f) * kNavCell; }
static int   FoNavI(float x) { return (int)floorf(x / kNavCell); }
// floor under (x, z) looking down from yTop to yBottom: walkable (slope) floor height or false
static bool FoNavFloor(float x, float z, float yTop, float yBottom, float* y) {
    const float a[3] = {x, yTop, z}, b[3] = {x, yBottom, z}; float h[3], n[3];
    if (!FoNavRay(a, b, h, n)) return false;
    if (n[1] < 0.65f) return false;                      // too steep / a wall / a ceiling seen from inside
    *y = h[1]; return true;
}
static float FoNavFreeHeight(float x, float y, float z) {      // free height above a floor point, up to kNavHead
    const float a[3] = {x, y + 8.f, z}, b[3] = {x, y + kNavHead, z}; float h[3];
    return FoNavRay(a, b, h) ? h[1] - y : kNavHead;
}
static bool FoNavHeadRoom(float x, float y, float z) { return FoNavFreeHeight(x, y, z) >= kNavCrouch; }   // enough to be there at all (crouched)
// can a player get from node n to the neighbour cell in direction d? Creates / finds the neighbour node and links it:
// walk (step <= kNavStep, way free), drop (down to kNavDrop, one-way), jump (up to kNavJump, or over something low in the way).
// Where the ceiling over one of the two cells, or something over the way between them, is lower than a standing player but high
// enough for a crouching one, the link gets the crouch flag (a window sill + a low opening = jump + crouch).
static void FoNavTryLink(int ni, int d) {
    const FoNavNode cur = g_FoNavNodes[(size_t)ni];
    const int nx = cur.ix + kNavDX[d], nz = cur.iz + kNavDZ[d];
    const float x0 = FoNavX(cur.ix), z0 = FoNavX(cur.iz), x1 = FoNavX(nx), z1 = FoNavX(nz);
    float y1 = 0;
    if (!FoNavFloor(x1, z1, cur.y + kNavJump + 14.f, cur.y - kNavDrop, &y1)) return;
    const float dy = y1 - cur.y;
    if (dy > kNavJump) return;
    const float free1 = FoNavFreeHeight(x1, y1, z1); if (free1 < kNavCrouch) return;
    bool low = (free1 < kNavHead - 1.f) || (FoNavFreeHeight(x0, cur.y, z0) < kNavHead - 1.f);
    // the way between the two cell centres, above the higher floor: knee, hip, chest and head height + the body width at chest height
    const float top = (y1 > cur.y) ? y1 : cur.y;
    const float hs[4] = {kNavStep + 4.f, 72.f, 105.f, 172.f};
    bool blocked[4];
    for (int k = 0; k < 4; k++) { const float a[3] = {x0, top + hs[k], z0}, b[3] = {x1, top + hs[k], z1}; blocked[k] = FoNavRay(a, b); }
    if (blocked[2]) return;                                     // a wall
    if (blocked[3]) low = true;                                 // free at chest height, not at head height: duck under it
    const float sx = (float)kNavDZ[d] * kNavSide, sz = (float)kNavDX[d] * kNavSide;   // sideways = perpendicular to the direction
    for (int s = -1; s <= 1; s += 2) {
        const float a[3] = {x0 + sx * (float)s, top + 105.f, z0 + sz * (float)s}, b[3] = {x1 + sx * (float)s, top + 105.f, z1 + sz * (float)s};
        if (FoNavRay(a, b)) return;
    }
    uint8_t kind = 0;
    if (blocked[0] || blocked[1]) kind = 2;                     // something low in the way (a rail, a pipe, a kerb): jump over it
    if (dy > kNavStep) kind = 2;                                // a ledge / a crate: jump onto it
    if (dy < -kNavStep) kind = (kind == 2) ? 2 : 1;             // a drop (after a jump over a rail it stays a jump)
    if (dy > kNavStep) {   // jumping up: head room above the bot while it rises (to crouch height above the upper floor at least)
        const float a[3] = {x0, cur.y + 8.f, z0}, b[3] = {x0, y1 + kNavCrouch, z0}; if (FoNavRay(a, b)) return;
    }
    if (low) kind |= kNavLkCrouch;
    if (dy < -kNavStep) {  // dropping: the way down must be free (from the edge down to the lower floor at chest height)
        const float a[3] = {x1, cur.y + 105.f, z1}, b[3] = {x1, y1 + 105.f, z1}; if (FoNavRay(a, b)) return;
    }
    int nn = FoNavFindInCol(nx, nz, y1, 24.f);
    if (nn < 0) nn = FoNavAddNode(nx, nz, y1);
    if (nn < 0) return;
    g_FoNavNodes[(size_t)ni].nb[d] = nn; g_FoNavNodes[(size_t)ni].lk[d] = kind;
}
// after cells were added: connected areas, and which cells are safe (from them the area's first cell can be reached again, so a bot
// that jumps down somewhere is not trapped there for the rest of its life)
static void FoNavAnalyse() {
    const size_t N = g_FoNavNodes.size();
    g_FoNavComp.assign(N, -1); g_FoNavSafe.assign(N, 0);
    std::vector<int32_t> par(N); for (size_t i = 0; i < N; i++) par[i] = (int32_t)i;
    for (size_t i = 0; i < N; i++) for (int d = 0; d < 4; d++) {
        int a = (int)i, c = g_FoNavNodes[i].nb[d]; if (c < 0) continue;
        while (par[(size_t)a] != a) { par[(size_t)a] = par[(size_t)par[(size_t)a]]; a = par[(size_t)a]; }
        while (par[(size_t)c] != c) { par[(size_t)c] = par[(size_t)par[(size_t)c]]; c = par[(size_t)c]; }
        if (a != c) { if (a < c) par[(size_t)c] = a; else par[(size_t)a] = c; }   // the root is the lowest index = the area's first cell
    }
    for (size_t i = 0; i < N; i++) { int a = (int)i; while (par[(size_t)a] != a) a = par[(size_t)a]; g_FoNavComp[i] = a; }
    // reverse links, then a backward flood from every area's first cell
    std::vector<int32_t> head(N, -1), nxt, src; nxt.reserve(N * 4); src.reserve(N * 4);
    for (size_t i = 0; i < N; i++) for (int d = 0; d < 4; d++) { const int c = g_FoNavNodes[i].nb[d]; if (c < 0) continue; src.push_back((int32_t)i); nxt.push_back(head[(size_t)c]); head[(size_t)c] = (int32_t)src.size() - 1; }
    std::vector<int32_t> q; q.reserve(N);
    for (size_t i = 0; i < N; i++) if (g_FoNavComp[i] == (int32_t)i) { g_FoNavSafe[i] = 1; q.push_back((int32_t)i); }
    for (size_t h = 0; h < q.size(); h++) for (int e = head[(size_t)q[h]]; e >= 0; e = nxt[(size_t)e]) { const int s = src[(size_t)e]; if (!g_FoNavSafe[(size_t)s]) { g_FoNavSafe[(size_t)s] = 1; q.push_back(s); } }
    size_t safe = 0, areas = 0, links[3] = {0, 0, 0}, crouch = 0;
    for (size_t i = 0; i < N; i++) { if (g_FoNavSafe[i]) safe++; if (g_FoNavComp[i] == (int32_t)i) areas++; for (int d = 0; d < 4; d++) if (g_FoNavNodes[i].nb[d] >= 0) { if ((g_FoNavNodes[i].lk[d] & 15) < 3) links[g_FoNavNodes[i].lk[d] & 15]++; if (g_FoNavNodes[i].lk[d] & kNavLkCrouch) crouch++; } }
    Log("[Nav] %u cells in %u separate area(s); %u cells are safe to walk to; links: %u walk, %u drop, %u jump; %u of them crouched", (unsigned)N, (unsigned)areas, (unsigned)safe, (unsigned)links[0], (unsigned)links[1], (unsigned)links[2], (unsigned)crouch);
}
static void FoNavReset() {
    g_FoNavNodes.clear(); g_FoNavCol.clear(); g_FoNavQueue.clear(); g_FoNavQHead = 0; g_FoNavRays = 0; g_FoNavFaults = 0;
    g_FoNavComp.clear(); g_FoNavSafe.clear(); g_FoNavHeat.clear(); g_FoNavDirty = false;
}
static void FoNavPath(char* out, size_t cap, const char* ext) { _snprintf_s(out, cap, _TRUNCATE, "C:\\fearonline\\Bots\\nav\\%s.%s", g_FoNavMap, ext); }
static bool FoNavLoad() {
    char p[260]; FoNavPath(p, sizeof(p), "nav");
    FILE* f = nullptr; if (fopen_s(&f, p, "rb") != 0 || !f) return false;
    uint32_t hdr[4] = {0, 0, 0, 0}; float cell = 0; bool ok = false;
    if (fread(hdr, 4, 3, f) == 3 && fread(&cell, 4, 1, f) == 1 && hdr[0] == 0x564E4F46u && hdr[1] == 3 && hdr[2] > 0 && hdr[2] <= (uint32_t)kNavMaxNodes && cell == kNavCell) {
        FoNavReset(); g_FoNavNodes.resize(hdr[2]);
        ok = fread(&g_FoNavNodes[0], sizeof(FoNavNode), hdr[2], f) == hdr[2];
        for (size_t i = 0; ok && i < g_FoNavNodes.size(); i++) {
            FoNavNode& n = g_FoNavNodes[i];
            for (int d = 0; d < 4; d++) if (n.nb[d] < -1 || n.nb[d] >= (int32_t)hdr[2]) ok = false;
            const uint32_t key = FoNavKey(n.ix, n.iz);
            std::unordered_map<uint32_t, int32_t>::iterator it = g_FoNavCol.find(key);
            n.nextCol = (it == g_FoNavCol.end()) ? -1 : it->second; g_FoNavCol[key] = (int32_t)i;
        }
        if (!ok) FoNavReset();
    }
    fclose(f);
    if (ok) { g_FoNavDirty = false; Log("[Nav] loaded %s: %u cells", p, (unsigned)g_FoNavNodes.size()); FoNavAnalyse(); }
    return ok;
}
static void FoNavSave() {
    CreateDirectoryA("C:\\fearonline\\Bots", nullptr); CreateDirectoryA("C:\\fearonline\\Bots\\nav", nullptr);
    char p[260]; FoNavPath(p, sizeof(p), "nav");
    FILE* f = nullptr;
    if (fopen_s(&f, p, "wb") == 0 && f) {
        const uint32_t hdr[3] = {0x564E4F46u /* "FONV" */, 3, (uint32_t)g_FoNavNodes.size()};
        fwrite(hdr, 4, 3, f); fwrite(&kNavCell, 4, 1, f);
        if (!g_FoNavNodes.empty()) fwrite(&g_FoNavNodes[0], sizeof(FoNavNode), g_FoNavNodes.size(), f);
        fclose(f); g_FoNavDirty = false; Log("[Nav] saved %s", p);
    } else Log("[Nav] cannot write %s", p);
    // top-down picture: one pixel per cell, brightness = height, red = cells with a drop link, for checking the result by eye
    if (g_FoNavNodes.empty()) return;
    int x0 = 32767, x1 = -32767, z0 = 32767, z1 = -32767; float y0 = 1e9f, y1 = -1e9f;
    for (size_t i = 0; i < g_FoNavNodes.size(); i++) {
        const FoNavNode& n = g_FoNavNodes[i];
        if (n.ix < x0) x0 = n.ix; if (n.ix > x1) x1 = n.ix; if (n.iz < z0) z0 = n.iz; if (n.iz > z1) z1 = n.iz; if (n.y < y0) y0 = n.y; if (n.y > y1) y1 = n.y;
    }
    const int w = x1 - x0 + 1, h = z1 - z0 + 1; if (w <= 0 || h <= 0 || w > 4096 || h > 4096) return;
    const int row = (w * 3 + 3) & ~3; std::vector<uint8_t> px((size_t)row * (size_t)h, 0);
    for (size_t i = 0; i < g_FoNavNodes.size(); i++) {
        const FoNavNode& n = g_FoNavNodes[i];
        uint8_t* q = &px[(size_t)(n.iz - z0) * (size_t)row + (size_t)(n.ix - x0) * 3];
        const uint8_t v = (uint8_t)(70.f + 185.f * ((y1 > y0) ? (n.y - y0) / (y1 - y0) : 0.f));
        int links = 0, drop = 0, jump = 0, duck = 0; for (int d = 0; d < 4; d++) if (n.nb[d] >= 0) { links++; if ((n.lk[d] & 15) == 1) drop = 1; if ((n.lk[d] & 15) == 2) jump = 1; if (n.lk[d] & kNavLkCrouch) duck = 1; }
        if (v >= q[1]) {   // BGR: grey = floor, yellowish = next to a wall / an edge, red = a drop starts here, green = a jump starts here
            q[0] = (links < 4) ? (uint8_t)(v / 2) : v; q[1] = v; q[2] = v;
            if (jump) { q[0] = 40; q[1] = 255; q[2] = 40; } else if (duck) { q[0] = 255; q[1] = 120; q[2] = 40; } else if (drop) { q[0] = 40; q[1] = 40; q[2] = 255; }   // green jump, blue crouch, red drop
        }
    }
    FoNavPath(p, sizeof(p), "bmp");
    if (fopen_s(&f, p, "wb") == 0 && f) {
        uint8_t bh[54]; memset(bh, 0, sizeof(bh)); const uint32_t sz = 54 + (uint32_t)px.size();
        bh[0] = 'B'; bh[1] = 'M'; memcpy(bh + 2, &sz, 4); const uint32_t off = 54, ih = 40; memcpy(bh + 10, &off, 4); memcpy(bh + 14, &ih, 4);
        memcpy(bh + 18, &w, 4); memcpy(bh + 22, &h, 4); bh[26] = 1; bh[28] = 24; const uint32_t isz = (uint32_t)px.size(); memcpy(bh + 34, &isz, 4);
        fwrite(bh, 1, 54, f); fwrite(&px[0], 1, px.size(), f); fclose(f);
        Log("[Nav] picture %s: %d x %d cells, x %d..%d z %d..%d (cell %.0f units), heights %.0f..%.0f", p, w, h, x0, x1, z0, z1, kNavCell, y0, y1);
    }
}

// ------------------------------------------------------------------ path finding
static std::vector<float> g_FoNavG; static std::vector<int32_t> g_FoNavPar; static std::vector<uint32_t> g_FoNavStamp; static uint32_t g_FoNavStampNow = 0;
static bool FoNavAStar(int from, int to, std::vector<int>& out) {
    out.clear();
    const size_t N = g_FoNavNodes.size(); if (from < 0 || to < 0 || (size_t)from >= N || (size_t)to >= N) return false;
    if (g_FoNavG.size() != N) { g_FoNavG.assign(N, 0.f); g_FoNavPar.assign(N, -1); g_FoNavStamp.assign(N, 0); g_FoNavStampNow = 0; }
    const uint32_t st = ++g_FoNavStampNow;
    typedef std::pair<float, int> QE; std::priority_queue<QE, std::vector<QE>, std::greater<QE> > open;
    const FoNavNode& T = g_FoNavNodes[(size_t)to];
    g_FoNavG[(size_t)from] = 0; g_FoNavPar[(size_t)from] = -1; g_FoNavStamp[(size_t)from] = st; open.push(QE(0.f, from));
    int expanded = 0; bool found = false;
    while (!open.empty() && expanded < 400000) {
        const QE e = open.top(); open.pop(); const int n = e.second;
        if (n == to) { found = true; break; }
        const FoNavNode& nd = g_FoNavNodes[(size_t)n];
        const float h0 = (float)(abs(nd.ix - T.ix) + abs(nd.iz - T.iz));
        if (e.first > g_FoNavG[(size_t)n] + h0 + 0.01f) continue;   // stale entry
        expanded++;
        for (int d = 0; d < 4; d++) {
            const int m = nd.nb[d]; if (m < 0) continue;
            if (g_FoNavSafe.size() == N && !g_FoNavSafe[(size_t)m]) continue;                       // never go where there is no way back
            const float g = g_FoNavG[(size_t)n] + 1.f + (((nd.lk[d] & 15) == 1) ? 3.f : ((nd.lk[d] & 15) == 2) ? 5.f : 0.f) + ((nd.lk[d] & kNavLkCrouch) ? 1.5f : 0.f)   // drops, jumps and crouching cost a little more
                          + ((g_FoNavHeat.size() == N) ? 0.15f * (float)g_FoNavHeat[(size_t)m] : 0.f);                // ... and so do cells other bots walk over / blocked ones
            if (g_FoNavStamp[(size_t)m] == st && g >= g_FoNavG[(size_t)m]) continue;
            g_FoNavStamp[(size_t)m] = st; g_FoNavG[(size_t)m] = g; g_FoNavPar[(size_t)m] = n;
            const FoNavNode& md = g_FoNavNodes[(size_t)m];
            open.push(QE(g + (float)(abs(md.ix - T.ix) + abs(md.iz - T.iz)), m));
        }
    }
    if (!found) return false;
    for (int n = to; n >= 0; n = g_FoNavPar[(size_t)n]) { out.push_back(n); if (n == from) break; }
    std::reverse(out.begin(), out.end());
    return !out.empty() && out[0] == from;
}
// is the straight line between two cells walkable over the grid? (every cell on the way exists at about the interpolated height and
// neighbouring samples are linked directly or over a free corner)
static bool FoNavStraight(int a, int b) {
    const FoNavNode& A = g_FoNavNodes[(size_t)a]; const FoNavNode& B = g_FoNavNodes[(size_t)b];
    const float ax = FoNavX(A.ix), az = FoNavX(A.iz), bx = FoNavX(B.ix), bz = FoNavX(B.iz);
    const float len = sqrtf((bx - ax) * (bx - ax) + (bz - az) * (bz - az));
    const int steps = (int)(len / (kNavCell * 0.4f)) + 1; if (steps > 600) return false;
    int prev = a;
    for (int s = 1; s <= steps; s++) {
        const float t = (float)s / (float)steps, x = ax + (bx - ax) * t, z = az + (bz - az) * t;
        const int ix = FoNavI(x), iz = FoNavI(z);
        const FoNavNode& P = g_FoNavNodes[(size_t)prev];
        if (ix == P.ix && iz == P.iz) continue;
        const int ddx = ix - P.ix, ddz = iz - P.iz; if (abs(ddx) > 1 || abs(ddz) > 1) return false;
        int next = -1;
        if (ddx != 0 && ddz != 0) {   // diagonal step: both corners must be free
            const int dx = (ddx > 0) ? 0 : 1, dz = (ddz > 0) ? 2 : 3;
            const int c1 = P.nb[dx], c2 = P.nb[dz]; if (c1 < 0 || c2 < 0 || P.lk[dx] || P.lk[dz]) return false;
            const int e1 = g_FoNavNodes[(size_t)c1].nb[dz], e2 = g_FoNavNodes[(size_t)c2].nb[dx];
            if (e1 < 0 || e1 != e2 || g_FoNavNodes[(size_t)c1].lk[dz] || g_FoNavNodes[(size_t)c2].lk[dx]) return false;
            next = e1;
        } else {
            const int d = (ddx > 0) ? 0 : (ddx < 0) ? 1 : (ddz > 0) ? 2 : 3;
            next = P.nb[d]; if (next < 0 || P.lk[d]) return false;
        }
        if (fabsf(g_FoNavNodes[(size_t)next].y - P.y) > kNavStep) return false;   // no drops on a straightened stretch
        prev = next;
    }
    return prev == b;
}
static void FoNavSmooth(const std::vector<int>& in, std::vector<int>& out) {
    out.clear(); if (in.empty()) return;
    size_t i = 0; out.push_back(in[0]);
    while (i + 1 < in.size()) {
        size_t j = i + 1, lim = (i + 80 < in.size()) ? i + 80 : in.size() - 1;
        for (size_t k = lim; k > i + 1; k--) if (FoNavStraight(in[i], in[k])) { j = k; break; }
        out.push_back(in[j]); i = j;
    }
}
static int FoNavNearest(const float* pos) {   // the cell under / next to a world position (pos = body centre)
    const float fy = pos[1] - kFoStandAboveFloor; const int ix = FoNavI(pos[0]), iz = FoNavI(pos[2]);
    for (int r = 0; r <= 10; r++)
        for (int dx = -r; dx <= r; dx++) for (int dz = -r; dz <= r; dz++) {
            if (abs(dx) != r && abs(dz) != r) continue;
            const int n = FoNavFindInCol(ix + dx, iz + dz, fy, 120.f); if (n >= 0) return n;
        }
    return -1;
}

// ------------------------------------------------------------------ facing: the 121-bit "camera" block of the player update
// GameServer 0x1015C9D0 reads it as: compressed rotation (engine ICompress, 3 or 6 bytes), 1 bit (0), compressed vector (camera position:
// u32 + u16 + u16 + u8 = 72 bits). The engine's own encoder is used: ICompress = *(Engine 0x0076F428), vtable +0x18 = encode rotation
// (LTRotation* x,y,z,w -> bytes; 3 bytes when the first byte is negative, else 6; Engine 0x4253CE), +0x08 = encode vector
// (out {u32, u16 @+4, u16 @+8, u8 @+12}, LTVector*; Engine 0x425600). Both thiscall, the callee removes the 2 arguments.
static bool FoNavEncodeBlock(float yaw, const float* eye, char* out /* >= 130 chars */) {
    uint32_t obj = 0, vt = 0, fnRot = 0, fnVec = 0;
    if (!FoRd32(0x0076F428, &obj) || !obj || !FoRd32(obj, &vt) || !vt || !FoRd32(vt + 0x18, &fnRot) || !fnRot || !FoRd32(vt + 0x08, &fnVec) || !fnVec) return false;
    float q[4] = {0.f, sinf(yaw * 0.5f), 0.f, cosf(yaw * 0.5f)}; float v[3] = {eye[0], eye[1], eye[2]};
    uint8_t rb[16]; memset(rb, 0, sizeof(rb)); uint32_t vb[8]; memset(vb, 0, sizeof(vb));
    float* pq = q; float* pv = v; uint8_t* prb = rb; uint32_t* pvb = vb;
    __try {
        __asm { push prb
                push pq
                mov ecx, obj
                call fnRot }
        __asm { push pv
                push pvb
                mov ecx, obj
                call fnVec }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    int n = 0;
    const int rotBytes = ((int8_t)rb[0] < 0) ? 3 : 6;
    for (int i = 0; i < rotBytes; i++) for (int k = 0; k < 8; k++) out[n++] = (char)('0' + ((rb[i] >> k) & 1));
    out[n++] = '0';
    for (int k = 0; k < 32; k++) out[n++] = (char)('0' + ((vb[0] >> k) & 1));
    for (int k = 0; k < 16; k++) out[n++] = (char)('0' + ((vb[1] >> k) & 1));
    for (int k = 0; k < 16; k++) out[n++] = (char)('0' + ((vb[2] >> k) & 1));
    for (int k = 0; k < 8; k++)  out[n++] = (char)('0' + ((vb[3] >> k) & 1));
    out[n] = 0;
    return true;
}

// ------------------------------------------------------------------ bots on the graph: brains, legs and bodies
#include "fo_ai.inc"
// a new seed cell under a player who stands off the graph (first match on a map, or an area the flood has not reached)
static bool FoNavSeed(const float* pos) {
    float y = 0; if (!FoNavFloor(pos[0], pos[2], pos[1], pos[1] - 400.f, &y)) return false;
    const int ix = FoNavI(pos[0]), iz = FoNavI(pos[2]);
    float yc = 0; if (!FoNavFloor(FoNavX(ix), FoNavX(iz), y + kNavStep + 14.f, y - 100.f, &yc)) return false;
    if (!FoNavHeadRoom(FoNavX(ix), yc, FoNavX(iz))) return false;
    if (FoNavFindInCol(ix, iz, yc, 24.f) >= 0) return false;
    return FoNavAddNode(ix, iz, yc) >= 0;
}
// diagnostic: the floor around a spot the graph does not reach, on a 10-unit raster, as a text file for inspection
// (heights relative to the floor under the player, in units of 10; '.' = nothing within reach; '#' marks the player's own cell)
static void FoNavScan(const float* pos, int user) {
    static int s_n = 0; if (s_n >= 10) return;
    CreateDirectoryA("C:\\fearonline\\Bots", nullptr); CreateDirectoryA("C:\\fearonline\\Bots\\nav", nullptr);
    char p[260]; _snprintf_s(p, sizeof(p), _TRUNCATE, "C:\\fearonline\\Bots\\nav\\scan_%s_%d.txt", g_FoNavMap, ++s_n);
    FILE* f = nullptr; if (fopen_s(&f, p, "w") != 0 || !f) return;
    const float base = pos[1] - kFoStandAboveFloor; const int R = 30;
    fprintf(f, "scan around player userIdx=%d at (%.0f, %.0f, %.0f); floor level taken as %.0f; raster 10 units, x grows to the right, z grows upwards; value = (floor - level) / 10\n", user, pos[0], pos[1], pos[2], base);
    for (int iz = R; iz >= -R; iz--) {
        for (int ix = -R; ix <= R; ix++) {
            const float a[3] = {pos[0] + (float)ix * 10.f, pos[1] + 80.f, pos[2] + (float)iz * 10.f}, b[3] = {a[0], pos[1] - 600.f, a[2]}; float h[3], n[3];
            if (ix == 0 && iz == 0) { fprintf(f, "  #"); continue; }
            if (!FoNavRay(a, b, h, n)) { fprintf(f, "  ."); continue; }
            const int v = (int)floorf((h[1] - base) / 10.f + 0.5f);
            if (n[1] < 0.65f) fprintf(f, "%2d/", v > 99 ? 99 : v < -9 ? -9 : v); else fprintf(f, "%3d", v > 99 ? 99 : v < -99 ? -99 : v);
        }
        fprintf(f, "\n");
    }
    fclose(f);
    Log("[Nav] scan of the surroundings written to %s", p);
}
static void FoNavBotsTick() {
    static DWORD s_next = 0; const DWORD now = GetTickCount();
    if (s_next && (int)(now - s_next) < 0) return; s_next = (now + 33) | 1;
    // every living player (the host too) that stands off the graph seeds it: this is how the graph grows on a new map / into a new area
    for (int u = 1; u <= kFoRosterMax && u < 32; u++) {
        FoNavBot& nb = g_FoNavBot[u]; const FoBotSh& sh = g_FoBotSh[u];
        if (!sh.valid || !sh.alive || (nb.nextSeed && (int)(now - nb.nextSeed) < 0)) continue;
        nb.nextSeed = (now + 700) | 1;
        if (u != 1 && sh.navOn) continue;                       // a bot that is being walked is on the graph by construction
        // strictly on the graph = a cell in the player's own column or next to it, at the height of the feet
        bool onGraph = false; { const int ix = FoNavI(sh.pos[0]), iz = FoNavI(sh.pos[2]); const float fy = sh.pos[1] - kFoStandAboveFloor;
            for (int dx = -1; dx <= 1 && !onGraph; dx++) for (int dz = -1; dz <= 1 && !onGraph; dz++) if (FoNavFindInCol(ix + dx, iz + dz, fy, 40.f) >= 0) onGraph = true; }
        if (!onGraph) {
            if (FoNavSeed(sh.pos)) Log("[Nav] new seed cell under player userIdx=%d at (%.0f, %.0f, %.0f)", u, sh.pos[0], sh.pos[1], sh.pos[2]);
            // the host stands still (2 checks in a row) on a spot the finished graph does not reach: write a scan of the surroundings
            static float s_hp[3]; static int s_still = 0;
            if (u == 1) {
                const bool same = fabsf(sh.pos[0] - s_hp[0]) < 2.f && fabsf(sh.pos[1] - s_hp[1]) < 2.f && fabsf(sh.pos[2] - s_hp[2]) < 2.f;
                s_still = same ? s_still + 1 : 0; s_hp[0] = sh.pos[0]; s_hp[1] = sh.pos[1]; s_hp[2] = sh.pos[2];
                if (s_still == 2 && g_FoNavNodes.size() > 2000 && g_FoNavQHead >= g_FoNavQueue.size()) FoNavScan(sh.pos, u);
            }
        }
    }
    if (g_FoNavNodes.empty()) return;
    FoAiTick(now);
}

// ------------------------------------------------------------------ state machine (game thread, every Tick)
static void FoNavTick() {
    if (!g_FoNavEnabled) return;
    if (!g_FoMatchActive) { if (g_FoNavState != 0) { g_FoNavState = 0; FoNavBotsOff(); } return; }
    HMODULE gs = GetModuleHandleA("GameServer.dll"); if (!gs) return;
    if (g_FoNavState == 3) return;
    // engine pointers + the objects rays must ignore (players and their hit boxes), refreshed every frame
    uint32_t srv = 0, vt = 0, fn = 0;
    if (!FoRd32((uintptr_t)gs + 0x6526C4, &srv) || !srv || !FoRd32(srv, &vt) || !vt || !FoRd32(vt + 0x9C, &fn) || !fn) return;
    g_FoNavSrv = srv; g_FoNavFn = fn; g_FoNavExclN = 0;
    for (int i = 0; i < g_FoPlCount && g_FoNavExclN + 2 <= 160; i++) {
        if (g_FoPlGone[i]) continue;
        uint32_t obj = FoGsClientPlayerObj(g_FoPlClient[i]); if (!obj) obj = g_FoPlObj[i];
        uint32_t h = 0, hb = 0; FoRd32(obj + 4, &h); FoRd32(obj + 0x3CC, &hb);
        if (h) g_FoNavExcl[g_FoNavExclN++] = h; if (hb) g_FoNavExcl[g_FoNavExclN++] = hb;
    }
    {   // check of the facing convention against the real player: the host's rotation as the server decoded it vs. where it moves
        static DWORD s_at = 0; static float s_p[3]; static int s_n = 0; const DWORD nowH = GetTickCount();
        if (s_n < 60 && g_FoPlCount > 0 && !g_FoPlGone[0] && (!s_at || nowH - s_at >= 500)) {
            uint32_t obj = FoGsClientPlayerObj(g_FoPlClient[0]); if (!obj) obj = g_FoPlObj[0];
            uint32_t h = 0; FoRd32(obj + 4, &h);
            if (h) {
                uint32_t raw[11]; for (int k = 0; k < 3; k++) FoRd32(h + 0x18 + 4 * k, &raw[k]);
                for (int k = 0; k < 4; k++) { FoRd32(obj + 0x10A8 + 4 * k, &raw[3 + k]); FoRd32(obj + 0x108C + 4 * k, &raw[7 + k]); }
                float f[11]; memcpy(f, raw, sizeof(f));
                const float dx = f[0] - s_p[0], dz = f[2] - s_p[2];
                if (s_at && dx * dx + dz * dz > 80.f * 80.f && dx * dx + dz * dz < 600.f * 600.f) {
                    s_n++;
                    Log("[HostRot] moved (%.0f, %.0f) heading atan2(dx,dz)=%.0f deg; rotation A=(%.3f %.3f %.3f %.3f) yaw 2*atan2(y,w)=%.0f deg; rotation B=(%.3f %.3f %.3f %.3f) yaw=%.0f deg",
                        dx, dz, atan2f(dx, dz) * 57.2958f, f[3], f[4], f[5], f[6], 2.f * atan2f(f[4], f[6]) * 57.2958f, f[7], f[8], f[9], f[10], 2.f * atan2f(f[8], f[10]) * 57.2958f);
                }
                s_p[0] = f[0]; s_p[1] = f[1]; s_p[2] = f[2]; s_at = nowH | 1;
            }
        }
    }
    if (g_FoNavState == 0) {
        const FoCatMap* cm = g_FoRoom.active ? FoMapFind(g_FoRoom.mapIndex) : nullptr;
        if (!cm || !cm->mapName) return;
        strcpy_s(g_FoNavMap, sizeof(g_FoNavMap), cm->mapName);
        FoNavReset();
        FoAnimLoad();                                            // animation tables of the player models (once)
        if (!FoNavLoad()) Log("[Nav] no nav file for %s -> it is built from the collision geometry while the match runs", g_FoNavMap);
        g_FoNavState = 2; g_FoNavT0 = GetTickCount(); g_FoNavNextLog = g_FoNavT0 + 3000;
    }
    // flood fill: a few ms per frame while there are cells to expand
    if (g_FoNavQHead < g_FoNavQueue.size()) {
        LARGE_INTEGER f, t0, t; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
        const LONGLONG budget = f.QuadPart * (LONGLONG)g_FoNavBudgetMs / 1000;
        while (g_FoNavQHead < g_FoNavQueue.size()) {
            const int n = g_FoNavQueue[g_FoNavQHead++];
            for (int d = 0; d < 4; d++) FoNavTryLink(n, d);
            if (g_FoNavFaults > 20) break;
            QueryPerformanceCounter(&t); if (t.QuadPart - t0.QuadPart > budget) break;
        }
        const DWORD now = GetTickCount();
        if ((int)(now - g_FoNavNextLog) >= 0) { g_FoNavNextLog = now + 3000; Log("[Nav] building %s: %u cells, %u to expand, %u rays", g_FoNavMap, (unsigned)g_FoNavNodes.size(), (unsigned)(g_FoNavQueue.size() - g_FoNavQHead), g_FoNavRays); }
        if (g_FoNavFaults > 20) { Log("[Nav] the engine ray cast keeps faulting (%u) -- navigation is off for this match", g_FoNavFaults); FoNavReset(); FoNavBotsOff(); g_FoNavState = 3; return; }
        if (g_FoNavQHead >= g_FoNavQueue.size()) {   // this round of the flood is finished
            g_FoNavQueue.clear(); g_FoNavQHead = 0;
            Log("[Nav] %s: %u cells after %u rays%s", g_FoNavMap, (unsigned)g_FoNavNodes.size(), g_FoNavRays, ((int)g_FoNavNodes.size() >= kNavMaxNodes) ? " (cell limit reached)" : "");
            FoNavAnalyse();
            if (g_FoNavDirty && g_FoNavNodes.size() >= 50) FoNavSave();
        }
    }
    FoNavBotsTick();
}
