// fo_ai.inc -- the bots' brains (2026-12): a director that hands out targets, and per bot a hierarchical state machine on top of the
// navigation graph (fo_nav.inc). Runs on the game thread ~30 times a second; decisions are taken ~4 times a second per bot.
//
//   director   every 1.5 s: each living bot gets an enemy to hunt (the nearest one, spread so that not everybody runs at the same player,
//              a bot keeps its target while it lives). The bot knows where that enemy is and walks there over a path planned in advance.
//   knowledge  the whole navigation graph; position / hit points / weapon class of every player (shared state filled in fo_bot.inc).
//              Routes: A* adds a small "traffic" cost to cells other bots already planned over, so bots spread over alternative ways.
//   senses     an enemy is SEEN when it is within range, inside the field of view (or very close) and a ray from the bot's eyes to its
//              chest hits nothing of the map (engine ray cast).
//   states     TRAVEL  -> walk to the director's target (no target reachable: patrol to random far cells)
//              COMBAT  -> an enemy is seen: always face it; what to do is chosen from own / enemy hit points, numbers on both sides,
//                         the distance and the weapon classes:
//                           strafe      inside the own weapon's range: side steps with a view on the enemy
//                           advance     enemy too far for the own weapon
//                           retreat     enemy too close: backs away, still facing it
//                           take cover  weak or outnumbered: nearest cell the enemy cannot see, crouch and hold there for a few seconds
//              SEARCH  -> the enemy got out of sight: go to where it was seen last, look around, then TRAVEL again
//   dead ends  walls in front, left and right (3 rays) while standing, or a way that is blocked in reality (ray along the next leg):
//              the bot notes it, turns round and walks to the nearest open place; the blocked cell gets a high cost for a while.
//   body       facing is separate from the walking direction, so backing away / side steps use the matching animations
//              (MP_RunB, MP_RunL ...), chosen by the bot itself from the tables of fo_anim.inc.
//   squads     the bots of a side work in small groups: pairs and loners (pair, loner, pair, loner ... as they spawn; a bot that dies
//              leaves its group and gets a new one when it is back). Every group has its own LANE: on the way to a far target it first
//              goes through a point off to the side of the straight line (lane 0 = straight, +-1, +-2 = further out to the right /
//              left), so the groups come from different directions instead of running in one crowd, and the director gives the
//              groups different enemies where there are enough of them.
//              pair: the first living member leads (target + lane as above), the second follows a few steps behind; what one of
//              them sees the other one knows (it comes to help), they prefer the same enemy and step to opposite sides of it.
//              loner: walks its own way. Nobody picks a spot (side step, retreat, cover) where a team mate already stands or goes to.
//   attack     while a bot fights, sees its enemy, has turned to it and its reaction time is over, it orders fire (shared state: whom,
//              hit chance, pace, clip). The hit chance per shot comes from the weapon class, the distance against the weapon's range,
//              own movement, the enemy's speed and bots.ini "skill". The bot thread makes the shots (fo_botnet.inc: hit reports the way
//              a real client sends them, bursts, reload). Same-team hits do nothing on the server.
enum { kAiTravel = 0, kAiCombat = 1, kAiSearch = 2 };
enum { kCbNone = 0, kCbStrafe = 1, kCbAdvance = 2, kCbRetreat = 3, kCbCover = 4, kCbHold = 5 };
static const char* const kAiTopName[3] = { "travel", "combat", "search" };
static const char* const kAiSubName[6] = { "-", "strafe", "advance", "retreat", "take cover", "hold cover" };
static const float kAiEye = 70.f;            // eyes above the body centre
static const float kAiSight = 4500.f;        // how far a bot sees
// g_FoAiEnabled: fo_botnet.inc (bots.ini "ai=0": no brains, the bots only patrol as before)
static int g_FoAiLogN = 0;                   // [AI] lines written (limited)

struct FoNavBot {
    bool has; std::vector<int> path; size_t seg; float pos[3], a[3], b[3]; float t, dur; int kind; float yaw; DWORD last, waitUntil, nextPlan, nextSeed; int fails;
    int top, sub; DWORD stateAt, subAt, nextThink, holdUntil, planAt, landUntil, escapeUntil, lookUntil;
    int enemy; float enemyPos[3]; DWORD enemySeen; bool enemyVis; int nVis;
    int order; float goalPos[3]; bool goalSet;
    float face, speedMul; int crouch, blocked, animKey, gender;
    int duck;                       // 1 = the leg under way (or the place the bot stands at) is low: crouched
    int sawWho; DWORD sawSince, react; float ePrev[3]; DWORD ePrevAt; float eSpeed; int firing;   // aiming: who is in view since when, reaction time, the enemy's speed
    int squad, mate, wing;          // group (0 = none yet), userIdx of the other living member of a pair (0 = alone), 1 = follows the mate
    int via, viaFor;                // lane way point: 0 not chosen yet, node + 1 = go through it first, -1 = done / none; chosen for which target
};
struct FoAiSquad { int used, side, pair, lane, m[2], order; };   // m: userIdx of the members (0 = free place)
static FoAiSquad g_FoAiSquad[40];
static FoNavBot g_FoNavBot[40];
static unsigned g_FoNavRnd = 12345;
static unsigned FoNavRand() { g_FoNavRnd = g_FoNavRnd * 1103515245u + 12345u; return (g_FoNavRnd >> 8) & 0xFFFFFF; }
static void FoNavNodePos(int n, float* p) { const FoNavNode& nd = g_FoNavNodes[(size_t)n]; p[0] = FoNavX(nd.ix); p[1] = nd.y + kFoStandAboveFloor; p[2] = FoNavX(nd.iz); }
static void FoAiBrainReset(FoNavBot& nb) {
    nb.top = kAiTravel; nb.sub = kCbNone; nb.stateAt = nb.subAt = nb.nextThink = nb.holdUntil = nb.planAt = nb.landUntil = nb.escapeUntil = nb.lookUntil = 0;
    nb.enemy = 0; nb.enemySeen = 0; nb.enemyVis = false; nb.nVis = 0; nb.order = 0; nb.goalSet = false; nb.speedMul = 1.f; nb.crouch = 0; nb.blocked = 0; nb.animKey = -1;
    nb.squad = 0; nb.mate = 0; nb.wing = 0; nb.via = 0; nb.viaFor = 0; nb.duck = 0;
    nb.sawWho = 0; nb.sawSince = 0; nb.react = 500; nb.ePrevAt = 0; nb.eSpeed = 0; nb.firing = 0;
}
static void FoNavBotsOff() {
    memset(g_FoAiSquad, 0, sizeof(g_FoAiSquad));
    for (int u = 0; u < 40; u++) { g_FoNavBot[u].has = false; g_FoNavBot[u].path.clear(); g_FoNavBot[u].squad = 0; g_FoNavBot[u].mate = 0; if (u < 32) { InterlockedExchange(&g_FoBotSh[u].navOn, 0); InterlockedExchange(&g_FoBotSh[u].blkValid, 0); } }
}
static float FoAiWrap(float a) { while (a > 3.14159265f) a -= 6.2831853f; while (a < -3.14159265f) a += 6.2831853f; return a; }
static float FoAiDist2D(const float* a, const float* b) { const float dx = a[0] - b[0], dz = a[2] - b[2]; return sqrtf(dx * dx + dz * dz); }
// Which side a player fights on. The team byte of the server's client data (+0x8C5) is the RAW team of the profile: the host has 0,
// bots on its side 2, bots on the other side 1 -- and the server turns that into its team index as (raw 1 or 2) ? raw - 1 : 1
// (0x67 handler). So raw 0 and raw 2 are the SAME team (index 1), raw 1 is the other one (index 0).
static int FoAiSide(const FoBotSh& p) { return (p.team == 1) ? 0 : 1; }
static float FoAiHp(float hp) { return (hp > 0.f && hp <= 2000.f) ? hp : 100.f; }
// can somebody standing at `from` (body centre) see somebody standing at `to`?
// The ray leaves out the first and the last 45 units: what a player holds and wears (weapon, gear) are objects of their own that the
// ray would hit, and they are always that close to the two ends.
static bool FoAiSees(const float* from, const float* to) {
    float a[3] = { from[0], from[1] + kAiEye, from[2] }, b[3] = { to[0], to[1] + 30.f, to[2] };
    const float d[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }; const float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (l < 100.f) return true;
    for (int k = 0; k < 3; k++) { a[k] += d[k] * (45.f / l); b[k] -= d[k] * (45.f / l); }
    return !FoNavRay(a, b);
}
// link kind between two consecutive path cells (0 when they are not direct neighbours = a straightened walking stretch)
static int FoNavLinkKind(int a, int b) {
    const FoNavNode& A = g_FoNavNodes[(size_t)a];
    for (int d = 0; d < 4; d++) if (A.nb[d] == b) return A.lk[d];
    return 0;
}
static void FoNavStartSeg(FoNavBot& nb) {
    FoNavNodePos(nb.path[nb.seg + 1], nb.b);
    nb.a[0] = nb.pos[0]; nb.a[1] = nb.pos[1]; nb.a[2] = nb.pos[2];
    { const int lk = FoNavLinkKind(nb.path[nb.seg], nb.path[nb.seg + 1]); nb.kind = lk & 15; if (nb.path[nb.seg] != nb.path[nb.seg + 1]) nb.duck = (lk & kNavLkCrouch) ? 1 : 0; }
    const float dx = nb.b[0] - nb.a[0], dz = nb.b[2] - nb.a[2], dy = nb.b[1] - nb.a[1];
    const float dist = sqrtf(dx * dx + dz * dz);
    const float speed = g_FoNavSpeed * ((nb.speedMul > 0.2f) ? nb.speedMul : 1.f) * (nb.duck ? 0.5f : 1.f);
    nb.dur = dist / speed; nb.t = 0;
    if (nb.kind == 1) { const float fall = sqrtf(2.f * fabsf(dy) / 980.f) + 0.12f; if (nb.dur < fall) nb.dur = fall; }
    if (nb.kind == 2) { if (nb.dur < 0.5f) nb.dur = 0.5f; }
    if (nb.dur < 0.02f) nb.dur = 0.02f;
    if (dist > 1.f) nb.yaw = atan2f(dx, dz);
}
static bool FoAiIdle(const FoNavBot& nb) { return nb.seg + 1 >= nb.path.size(); }
static void FoAiStop(FoNavBot& nb) { if (nb.seg + 1 < nb.path.size()) nb.path.resize(nb.seg + 2); }   // finish the leg that is under way, then stand
static void FoAiHalt(FoNavBot& nb) {   // stand still right here (a walking leg is a checked straight line, so any point of it is fine)
    if (nb.seg + 1 >= nb.path.size()) return;
    if (nb.kind == 0) nb.path.resize(nb.seg + 1); else nb.path.resize(nb.seg + 2);
}
// does a team mate stand at this spot, or is it on its way to it?
static bool FoAiTaken(const FoNavBot& nb, const float* p, float radius) {
    const int self = (int)(&nb - g_FoNavBot);
    for (int e = 2; e <= kFoRosterMax && e < 32; e++) {
        const FoNavBot& o = g_FoNavBot[e];
        if (e == self || !o.has || !g_FoBotSh[e].alive || FoAiSide(g_FoBotSh[e]) != FoAiSide(g_FoBotSh[self & 31])) continue;
        if (FoAiDist2D(o.pos, p) < radius) return true;
        if (o.seg + 1 < o.path.size()) { float q[3]; FoNavNodePos(o.path.back(), q); if (FoAiDist2D(q, p) < radius) return true; }
    }
    return false;
}

// ------------------------------------------------------------------ routes
// traffic: cells of the routes the bots planned lately cost a little more, so the next bot prefers another way where there is one
static void FoAiHeatAdd(const std::vector<int>& raw, int amount) {
    const size_t N = g_FoNavNodes.size(); if (g_FoNavHeat.size() != N) g_FoNavHeat.assign(N, 0);
    for (size_t i = 0; i < raw.size(); i++) { uint16_t& h = g_FoNavHeat[(size_t)raw[i]]; h = (uint16_t)((h + amount > 60000) ? 60000 : h + amount); }
}
static void FoAiHeatDecay(DWORD now) {
    static DWORD s_next = 0; if (s_next && (int)(now - s_next) < 0) return; s_next = (now + 2500) | 1;
    for (size_t i = 0; i < g_FoNavHeat.size(); i++) if (g_FoNavHeat[i]) g_FoNavHeat[i] = (uint16_t)(g_FoNavHeat[i] / 2);
}
// plan a way from where the bot is to `goal` and start walking; false = no way (or the bot is in the air right now)
static bool FoAiGo(FoNavBot& nb, int goal, DWORD now, float speedMul) {
    if (!FoAiIdle(nb) && nb.kind != 0) return false;
    const int from = FoNavNearest(nb.pos); if (from < 0 || goal < 0) return false;
    const size_t N = g_FoNavNodes.size();
    if (g_FoNavComp.size() == N && g_FoNavComp[(size_t)from] != g_FoNavComp[(size_t)goal]) return false;      // not the same area: no way
    std::vector<int> raw, sm;
    if (from != goal) { if (!FoNavAStar(from, goal, raw) || raw.size() < 2) return false; FoNavSmooth(raw, sm); FoAiHeatAdd(raw, 6); }
    else sm.push_back(from);
    nb.path.clear(); nb.path.push_back(from);                 // first leg: from where the bot stands to the cell the route starts at
    for (size_t i = 0; i < sm.size(); i++) nb.path.push_back(sm[i]);
    nb.seg = 0; nb.speedMul = speedMul; nb.planAt = now | 1;
    FoNavStartSeg(nb);
    return true;
}
// cells around a start cell over walking links, nearest first (g_FoAiBfsQ / g_FoAiBfsD)
static std::vector<uint32_t> g_FoAiSeen; static uint32_t g_FoAiSeenNow = 0; static std::vector<int> g_FoAiBfsQ; static std::vector<uint16_t> g_FoAiBfsD;
static void FoAiBfs(int start, int maxDepth, size_t maxNodes) {
    const size_t N = g_FoNavNodes.size(); if (g_FoAiSeen.size() != N) { g_FoAiSeen.assign(N, 0); g_FoAiSeenNow = 0; }
    const uint32_t st = ++g_FoAiSeenNow; g_FoAiBfsQ.clear(); g_FoAiBfsD.clear(); if (start < 0) return;
    g_FoAiBfsQ.push_back(start); g_FoAiBfsD.push_back(0); g_FoAiSeen[(size_t)start] = st;
    for (size_t h = 0; h < g_FoAiBfsQ.size() && g_FoAiBfsQ.size() < maxNodes; h++) {
        const int n = g_FoAiBfsQ[h]; const int d = g_FoAiBfsD[h]; if (d >= maxDepth) continue;
        const FoNavNode& nd = g_FoNavNodes[(size_t)n];
        for (int k = 0; k < 4; k++) {
            const int m = nd.nb[k]; if (m < 0 || nd.lk[k] != 0 || g_FoAiSeen[(size_t)m] == st) continue;
            if (g_FoNavSafe.size() == N && !g_FoNavSafe[(size_t)m]) continue;
            g_FoAiSeen[(size_t)m] = st; g_FoAiBfsQ.push_back(m); g_FoAiBfsD.push_back((uint16_t)(d + 1));
        }
    }
}
// nearest cell the threat cannot see (neither the chest nor the legs of a player standing there)
static int FoAiFindCover(const FoNavBot& nb, const float* threat) {
    FoAiBfs(FoNavNearest(nb.pos), 50, 3000);
    const float eye[3] = { threat[0], threat[1] + kAiEye, threat[2] }; int tested = 0;
    for (size_t i = 0; i < g_FoAiBfsQ.size() && tested < 80; i++) {
        if (g_FoAiBfsD[i] < 3 || (i % 3) != 0) continue;
        float p[3]; FoNavNodePos(g_FoAiBfsQ[i], p);
        if (FoAiDist2D(p, threat) < 180.f || FoAiTaken(nb, p, 90.f)) continue;
        tested++;
        const float hi[3] = { p[0], p[1] + 55.f, p[2] }, lo[3] = { p[0], p[1] - 30.f, p[2] };
        if (FoNavRay(eye, hi) && FoNavRay(eye, lo)) return g_FoAiBfsQ[i];
    }
    return -1;
}
// a cell away from the threat (within ~400 units of walking)
static int FoAiFindRetreat(const FoNavBot& nb, const float* threat) {
    FoAiBfs(FoNavNearest(nb.pos), 22, 1500);
    int best = -1; float bestD = FoAiDist2D(nb.pos, threat) + 60.f;
    for (size_t i = 0; i < g_FoAiBfsQ.size(); i++) {
        if (g_FoAiBfsD[i] < 6) continue;
        float p[3]; FoNavNodePos(g_FoAiBfsQ[i], p); const float d = FoAiDist2D(p, threat);
        if (d > bestD && !FoAiTaken(nb, p, 100.f)) { bestD = d; best = g_FoAiBfsQ[i]; }
    }
    return best;
}
// a side step: a cell to the left / right of the line to the enemy, inside the weapon's range, with a view on the enemy
static int FoAiFindStrafe(const FoNavBot& nb, const float* threat, float rMin, float rMax) {
    FoAiBfs(FoNavNearest(nb.pos), 14, 700);
    float dx = threat[0] - nb.pos[0], dz = threat[2] - nb.pos[2]; const float l = sqrtf(dx * dx + dz * dz); if (l < 1.f) return -1; dx /= l; dz /= l;
    float mateSide = 0.f;   // a pair spreads out: the two step to opposite sides of the line to the enemy
    if (nb.mate && g_FoNavBot[nb.mate & 31].has) { const float* mp = g_FoNavBot[nb.mate & 31].pos; mateSide = (mp[0] - nb.pos[0]) * dz - (mp[2] - nb.pos[2]) * dx; if (fabsf(mateSide) < 40.f || FoAiDist2D(mp, nb.pos) > 700.f) mateSide = 0.f; }
    int cand[48]; int nc = 0;
    for (size_t i = 0; i < g_FoAiBfsQ.size() && nc < 48; i++) {
        if (g_FoAiBfsD[i] < 5) continue;
        float p[3]; FoNavNodePos(g_FoAiBfsQ[i], p);
        const float sgn = (p[0] - nb.pos[0]) * dz - (p[2] - nb.pos[2]) * dx; const float side = fabsf(sgn); if (side < 90.f) continue;
        if (mateSide * sgn > 0.f || FoAiTaken(nb, p, 120.f)) continue;                            // not to the mate's side, not where somebody is
        const float d = FoAiDist2D(p, threat); if (d < rMin * 0.8f || d > rMax * 1.1f) continue;
        cand[nc++] = g_FoAiBfsQ[i];
    }
    for (int t = 0; t < 5 && nc > 0; t++) {
        const int c = cand[FoNavRand() % (unsigned)nc]; float p[3]; FoNavNodePos(c, p);
        if (FoAiSees(p, threat)) return c;
    }
    return -1;
}
// the nearest open place: a cell whose surroundings (2 cells in every direction) are all walkable
static int FoAiFindOpen(const FoNavBot& nb) {
    FoAiBfs(FoNavNearest(nb.pos), 90, 6000);
    for (size_t i = 0; i < g_FoAiBfsQ.size(); i++) {
        if (g_FoAiBfsD[i] < 10) continue;
        int n = g_FoAiBfsQ[i]; bool open = true;
        for (int k = 0; k < 4 && open; k++) { int m = n; for (int s = 0; s < 2 && open; s++) { const FoNavNode& nd = g_FoNavNodes[(size_t)m]; if (nd.nb[k] < 0 || nd.lk[k] != 0) open = false; else m = nd.nb[k]; } }
        if (open) return n;
    }
    return g_FoAiBfsQ.size() > 20 ? g_FoAiBfsQ.back() : -1;
}
// walls in front, to the left and to the right of the bot (chest height, 110 units)?
static bool FoAiDeadEnd(const FoNavBot& nb) {
    for (int k = -1; k <= 1; k++) {
        const float ang = nb.face + (float)k * 1.5707963f; const float b[3] = { nb.pos[0] + sinf(ang) * 110.f, nb.pos[1], nb.pos[2] + cosf(ang) * 110.f };
        if (!FoNavRay(nb.pos, b)) return false;
    }
    return true;
}
static int FoAiRandomGoal(const FoNavBot& nb, int from) {
    const bool flags = (g_FoNavComp.size() == g_FoNavNodes.size() && g_FoNavSafe.size() == g_FoNavNodes.size());
    for (int t = 0; t < 24 && from >= 0; t++) {
        const int c = (int)(FoNavRand() % (unsigned)g_FoNavNodes.size());
        if (flags && (g_FoNavComp[(size_t)c] != g_FoNavComp[(size_t)from] || !g_FoNavSafe[(size_t)c])) continue;
        const FoNavNode& C = g_FoNavNodes[(size_t)c];
        const float dx = FoNavX(C.ix) - nb.pos[0], dz = FoNavX(C.iz) - nb.pos[2];
        if (dx * dx + dz * dz > 900.f * 900.f || t >= 16) return c;
    }
    return -1;
}

// ------------------------------------------------------------------ director: groups, lanes, targets
static const int kAiLanes[7] = { 1, -1, 0, 2, -2, 3, -3 };   // handed out in this order, so pairs and loners end up on both sides
static void FoAiSquads() {
    // who died or left is out of its group; the one that is left leads
    for (int q = 1; q < 40; q++) {
        FoAiSquad& sq = g_FoAiSquad[q]; if (!sq.used) continue;
        int n = 0;
        for (int k = 0; k < 2; k++) {
            const int u = sq.m[k]; if (!u) continue;
            if (!g_FoRoster[u].bot || !g_FoBotSh[u].valid || !g_FoBotSh[u].alive || !g_FoNavBot[u].has || g_FoNavBot[u].squad != q) { sq.m[k] = 0; if (g_FoNavBot[u].squad == q) g_FoNavBot[u].squad = 0; }
            else n++;
        }
        if (!n) sq.used = 0;
        else if (!sq.m[0]) { sq.m[0] = sq.m[1]; sq.m[1] = 0; }
    }
    // bots without a group: fill up a pair that is near, else start a new group (pair, loner, pair, loner ...) on a free lane
    for (int u = 2; u <= kFoRosterMax && u < 32; u++) {
        FoNavBot& nb = g_FoNavBot[u]; const FoBotSh& me = g_FoBotSh[u];
        if (!g_FoRoster[u].bot || !me.valid || !me.alive || !nb.has || nb.squad) continue;
        const int side = FoAiSide(me); int join = 0, freeQ = 0, nPair = 0, nLone = 0; bool laneUsed[7] = { false, false, false, false, false, false, false };
        for (int q = 1; q < 40; q++) {
            const FoAiSquad& sq = g_FoAiSquad[q]; if (!sq.used) { if (!freeQ) freeQ = q; continue; }
            if (sq.side != side) continue;
            if (sq.pair) nPair++; else nLone++;
            for (int k = 0; k < 7; k++) if (kAiLanes[k] == sq.lane) laneUsed[k] = true;
            if (!join && sq.pair && sq.m[0] && !sq.m[1] && FoAiDist2D(nb.pos, g_FoNavBot[sq.m[0]].pos) < 1200.f) join = q;
        }
        if (join) {
            g_FoAiSquad[join].m[1] = u; nb.squad = join;
            if (g_FoAiLogN < 600) { g_FoAiLogN++; Log("[AI] groups: bot userIdx=%d goes with bot userIdx=%d (pair, lane %d)", u, g_FoAiSquad[join].m[0], g_FoAiSquad[join].lane); }
        } else if (freeQ) {
            FoAiSquad& sq = g_FoAiSquad[freeQ]; sq.used = 1; sq.side = side; sq.pair = (nPair <= nLone) ? 1 : 0; sq.m[0] = u; sq.m[1] = 0; sq.order = 0; sq.lane = 0;
            for (int k = 0; k < 7; k++) if (!laneUsed[k]) { sq.lane = kAiLanes[k]; break; }
            nb.squad = freeQ;
            if (g_FoAiLogN < 600) { g_FoAiLogN++; Log("[AI] groups: bot userIdx=%d starts a new %s on lane %d", u, sq.pair ? "pair" : "loner group", sq.lane); }
        }
    }
    for (int u = 2; u <= kFoRosterMax && u < 32; u++) { g_FoNavBot[u].mate = 0; g_FoNavBot[u].wing = 0; }
    for (int q = 1; q < 40; q++) {
        const FoAiSquad& sq = g_FoAiSquad[q]; if (!sq.used || !sq.m[0] || !sq.m[1]) continue;
        g_FoNavBot[sq.m[0]].mate = sq.m[1]; g_FoNavBot[sq.m[1]].mate = sq.m[0]; g_FoNavBot[sq.m[1]].wing = 1;
    }
}
static void FoAiDirector(DWORD now) {
    static DWORD s_next = 0; if (s_next && (int)(now - s_next) < 0) return; s_next = (now + 1500) | 1;
    FoAiSquads();
    int load[40]; memset(load, 0, sizeof(load));
    for (int q = 1; q < 40; q++) {   // one enemy per group, different ones for different groups where there are enough
        FoAiSquad& sq = g_FoAiSquad[q]; if (!sq.used || !sq.m[0]) continue;
        const int lead = sq.m[0]; const FoNavBot& ld = g_FoNavBot[lead];
        int best = 0; float bestC = 1e18f;
        for (int e = 1; e <= kFoRosterMax && e < 32; e++) {
            const FoBotSh& o = g_FoBotSh[e]; if (!o.valid || !o.alive || FoAiSide(o) == sq.side) continue;
            const float c = FoAiDist2D(ld.pos, o.pos) + fabsf(ld.pos[1] - o.pos[1]) + 1500.f * (float)load[e] - ((e == sq.order) ? 500.f : 0.f);
            if (c < bestC) { bestC = c; best = e; }
        }
        if (best != sq.order && best && g_FoAiLogN < 600) { g_FoAiLogN++; Log("[AI] director: group of bot userIdx=%d%s hunts player userIdx=%d (%.0f units away, lane %d)", lead, sq.m[1] ? " (pair)" : "", best, FoAiDist2D(ld.pos, g_FoBotSh[best].pos), sq.lane); }
        sq.order = best; if (best) load[best]++;
        for (int k = 0; k < 2; k++) if (sq.m[k] && g_FoNavBot[sq.m[k]].order != best) { g_FoNavBot[sq.m[k]].order = best; g_FoNavBot[sq.m[k]].goalSet = false; }
    }
}

// ------------------------------------------------------------------ one decision of one bot
static void FoAiSetSub(int u, FoNavBot& nb, int sub, DWORD now, const char* why) {
    if (nb.sub == sub) return;
    if (g_FoAiLogN < 600) { g_FoAiLogN++; Log("[AI] bot userIdx=%d: %s -> %s (%s)", u, kAiSubName[nb.sub], kAiSubName[sub], why); }
    nb.sub = sub; nb.subAt = now | 1; nb.goalSet = false; nb.crouch = 0; nb.waitUntil = now;
}
static void FoAiEscape(int u, FoNavBot& nb, DWORD now, const char* why) {
    const int g = FoAiFindOpen(nb);
    if (g_FoAiLogN < 600) { g_FoAiLogN++; Log("[AI] bot userIdx=%d: %s -> walks out to the nearest open place%s", u, why, g < 0 ? " (none found)" : ""); }
    nb.blocked = 0; nb.escapeUntil = (now + 6000) | 1; nb.goalSet = false;
    if (g >= 0) FoAiGo(nb, g, now, 1.f);
}
static void FoAiThink(int u, FoNavBot& nb, DWORD now, int* planned) {
    const FoBotSh& me = g_FoBotSh[u];
    // ---- senses
    int best = 0; float bestD = 1e18f; int nVis = 0;
    const FoNavBot* mt = (nb.mate && g_FoNavBot[nb.mate & 31].has && g_FoBotSh[nb.mate & 31].alive) ? &g_FoNavBot[nb.mate & 31] : nullptr;
    const int mateEnemy = (mt && mt->top == kAiCombat) ? mt->enemy : 0;                           // a pair shoots at the same enemy when it can
    for (int e = 1; e <= kFoRosterMax && e < 32 && g_FoAiEnabled; e++) {
        const FoBotSh& o = g_FoBotSh[e]; if (e == u || !o.valid || !o.alive || FoAiSide(o) == FoAiSide(me)) continue;
        const float dx = o.pos[0] - nb.pos[0], dy = o.pos[1] - nb.pos[1], dz = o.pos[2] - nb.pos[2]; const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > kAiSight * kAiSight) continue;
        const float ang = FoAiWrap(atan2f(dx, dz) - nb.face);
        if (!(d2 < 450.f * 450.f || fabsf(ang) < 1.75f || (nb.top == kAiCombat && e == nb.enemy))) continue;   // behind the bot and not close
        if (!FoAiSees(nb.pos, o.pos)) continue;
        nVis++; const float d = sqrtf(d2) * ((e == nb.enemy) ? 0.75f : (e == mateEnemy) ? 0.8f : 1.f);
        if (d < bestD) { bestD = d; best = e; }
    }
    nb.nVis = nVis; nb.enemyVis = (best != 0);
    if (best) {
        nb.enemy = best; nb.enemyPos[0] = g_FoBotSh[best].pos[0]; nb.enemyPos[1] = g_FoBotSh[best].pos[1]; nb.enemyPos[2] = g_FoBotSh[best].pos[2]; nb.enemySeen = now | 1;
        if (nb.sawWho != best || !nb.sawSince) {   // a new enemy in view: it takes a moment to bring the weapon onto it (shorter with more skill)
            nb.sawWho = best; nb.sawSince = now | 1; nb.react = (DWORD)(250 + (100 - g_FoBotSkill) * 6 + (int)(FoNavRand() % 300)); nb.ePrevAt = 0; nb.eSpeed = 0;
        }
        if (nb.ePrevAt && now - nb.ePrevAt >= 150) { nb.eSpeed = FoAiDist2D(nb.enemyPos, nb.ePrev) * 1000.f / (float)(now - nb.ePrevAt); nb.ePrevAt = 0; }
        if (!nb.ePrevAt) { nb.ePrev[0] = nb.enemyPos[0]; nb.ePrev[1] = nb.enemyPos[1]; nb.ePrev[2] = nb.enemyPos[2]; nb.ePrevAt = now | 1; }
    } else { nb.sawWho = 0; nb.sawSince = 0; }
    // ---- top level
    int top = nb.top;
    if (nb.enemyVis) top = kAiCombat;
    else if (top == kAiCombat) {
        if (!g_FoBotSh[nb.enemy & 31].alive) top = kAiTravel;                                          // the enemy is dead
        else if (nb.sub == kCbHold) { if ((int)(now - nb.holdUntil) >= 0) top = kAiSearch; }
        else if (nb.sub == kCbCover) { if (now - nb.subAt > 9000) top = kAiSearch; }
        else if (now - nb.enemySeen > 1200) top = kAiSearch;
    } else if (top == kAiSearch) {
        if (now - nb.stateAt > 12000 || (nb.lookUntil && (int)(now - nb.lookUntil) >= 0)) top = kAiTravel;
    }
    bool helping = false;
    if (!nb.enemyVis && top == kAiTravel && mt && mt->top == kAiCombat && mt->enemyVis && mt->enemy && g_FoBotSh[mt->enemy & 31].alive && FoAiDist2D(nb.pos, mt->pos) < 2500.f) {
        nb.enemy = mt->enemy; nb.enemyPos[0] = mt->enemyPos[0]; nb.enemyPos[1] = mt->enemyPos[1]; nb.enemyPos[2] = mt->enemyPos[2]; nb.enemySeen = now | 1;
        top = kAiSearch; helping = true;                                                              // what the mate sees, this one knows: go there
    }
    if (top != nb.top) {
        if (g_FoAiLogN < 600) { g_FoAiLogN++;
            if (helping) Log("[AI] bot userIdx=%d: its mate userIdx=%d fights player userIdx=%d -> comes to help", u, nb.mate, nb.enemy); else
            if (top == kAiCombat) Log("[AI] bot userIdx=%d: %s -> combat: sees player userIdx=%d at %.0f units (own hit points %.0f, its %.0f, %d enemies in view)", u, kAiTopName[nb.top], nb.enemy, FoAiDist2D(nb.pos, nb.enemyPos), FoAiHp(me.hp), FoAiHp(g_FoBotSh[nb.enemy & 31].hp), nVis);
            else Log("[AI] bot userIdx=%d: %s -> %s", u, kAiTopName[nb.top], kAiTopName[top]); }
        nb.top = top; nb.stateAt = now | 1; nb.sub = kCbNone; nb.subAt = now | 1; nb.goalSet = false; nb.crouch = 0; nb.lookUntil = 0; nb.waitUntil = now;
    }
    const bool idle = FoAiIdle(nb);
    // ---- attack order for the bot thread
    {
        FoBotSh& sw = g_FoBotSh[u]; int fire = 0;
        if (g_FoBotAttack && g_FoAiEnabled && nb.top == kAiCombat && nb.enemyVis && nb.enemy && nb.sawSince && now - nb.sawSince >= nb.react && g_FoBotSh[nb.enemy & 31].objId >= 0) {
            const int wc = g_FoPlWeap[u].cls % 7; const FoWeapFire& wf = kFoWeapFire[wc];
            const float dx = nb.enemyPos[0] - nb.pos[0], dz = nb.enemyPos[2] - nb.pos[2]; const float dist = sqrtf(dx * dx + dz * dz);
            const float rMin = kFoWeapRange[wc][0], rMax = kFoWeapRange[wc][1];
            if (dist < rMax * 1.6f + 150.f && fabsf(FoAiWrap(atan2f(dx, dz) - nb.face)) < 0.3f) {
                float acc = wf.acc * (0.4f + 1.2f * (float)g_FoBotSkill / 100.f);
                acc *= (dist <= rMin) ? 1.3f : (dist <= rMax) ? 1.f - 0.2f * (dist - rMin) / (rMax - rMin + 1.f) : 0.8f * (rMax / dist) * (rMax / dist);
                if (!idle) acc *= 0.6f;                              // shooting on the move
                if (nb.eSpeed > 150.f) acc *= 0.75f;                 // a running target
                if (nb.crouch) acc *= 1.15f;
                const int pm = (int)(acc * 1000.f);
                InterlockedExchange(&sw.fireAcc, (pm < 20) ? 20 : (pm > 850) ? 850 : pm);
                InterlockedExchange(&sw.fireMs, wf.ms); InterlockedExchange(&sw.fireClip, wf.clip); InterlockedExchange(&sw.fireReloadMs, wf.reloadMs); InterlockedExchange(&sw.firePellets, wf.pellets);
                fire = nb.enemy;
            }
        }
        if (fire && !nb.firing && g_FoAiLogN < 600) { g_FoAiLogN++; Log("[AI] bot userIdx=%d: opens fire on player userIdx=%d (%.0f units, hit chance %ld/1000 per shot, reaction %u ms)", u, fire, FoAiDist2D(nb.pos, nb.enemyPos), (long)sw.fireAcc, (unsigned)nb.react); }
        nb.firing = fire; InterlockedExchange(&sw.fireAt, fire);
    }
    // ---- COMBAT
    if (nb.top == kAiCombat) {
        const float dist = FoAiDist2D(nb.pos, nb.enemyPos);
        const int wc = g_FoPlWeap[u].cls % 7, ec = g_FoPlWeap[nb.enemy & 31].cls % 7;
        const float rMin = kFoWeapRange[wc][0], rMax = kFoWeapRange[wc][1];
        const float hpMy = FoAiHp(me.hp), hpEn = FoAiHp(g_FoBotSh[nb.enemy & 31].hp);
        int allies = 0;
        for (int e = 2; e <= kFoRosterMax && e < 32; e++) { const FoBotSh& o = g_FoBotSh[e]; if (e != u && o.valid && o.alive && FoAiSide(o) == FoAiSide(me) && FoAiDist2D(nb.pos, o.pos) < 900.f) allies++; }
        const float danger = (dist >= kFoWeapRange[ec][0] && dist <= kFoWeapRange[ec][1]) ? 1.f : 0.5f;      // am I where the enemy's weapon is good?
        const float score = (hpMy - hpEn) / 100.f + 0.3f * (float)(allies + 1 - (nVis > 0 ? nVis : 1)) + ((dist >= rMin && dist <= rMax) ? 0.2f : -0.1f) - 0.25f * danger;
        int want = (hpMy < 40.f || score < -0.45f) ? kCbCover : (dist < rMin) ? kCbRetreat : (dist > rMax) ? kCbAdvance : kCbStrafe;
        const bool hiding = (nb.sub == kCbCover || nb.sub == kCbHold);
        if (hiding) {
            if (nb.sub == kCbCover && idle && nb.goalSet) { FoAiSetSub(u, nb, kCbHold, now, "reached the cover"); nb.goalSet = true; nb.crouch = 1; nb.holdUntil = (now + 2500 + FoNavRand() % 2500) | 1; }
            else if (nb.sub == kCbHold) {
                nb.crouch = 1;
                if (nb.enemyVis && now - nb.subAt > 900) FoAiSetSub(u, nb, (hpMy < 40.f) ? kCbCover : kCbStrafe, now, "the enemy sees the cover");   // found: move again
                else if ((int)(now - nb.holdUntil) >= 0 && want != kCbCover) FoAiSetSub(u, nb, want, now, "leaves the cover");
            }
        } else if (want != nb.sub && (nb.sub == kCbNone || now - nb.subAt > 1200)) {
            char why[96]; _snprintf_s(why, sizeof(why), _TRUNCATE, "hp %.0f vs %.0f, %d allies near, %d enemies, %.0f units, score %.2f", hpMy, hpEn, allies, nVis, dist, score);
            FoAiSetSub(u, nb, want, now, why);
        }
        if (nb.sub == kCbCover && !nb.goalSet && *planned < 2) {
            (*planned)++; const int g = FoAiFindCover(nb, nb.enemyPos);
            if (g >= 0 && FoAiGo(nb, g, now, 1.f)) nb.goalSet = true;
            else if (idle || nb.kind == 0) FoAiSetSub(u, nb, kCbRetreat, now, "no cover near");
        } else if (nb.sub == kCbRetreat && (!nb.goalSet || idle) && *planned < 2) {
            (*planned)++; const int g = FoAiFindRetreat(nb, nb.enemyPos);
            if (g >= 0 && FoAiGo(nb, g, now, 0.8f)) nb.goalSet = true; else if (idle) { nb.sub = kCbStrafe; nb.subAt = now | 1; nb.goalSet = false; }   // back against the wall
        } else if (nb.sub == kCbAdvance) {
            if (dist <= (rMin + rMax) * 0.5f) { FoAiHalt(nb); }
            else if ((!nb.goalSet || idle || (FoAiDist2D(nb.goalPos, nb.enemyPos) > 300.f && now - nb.planAt > 1000)) && *planned < 2) {
                (*planned)++; const int g = FoNavNearest(nb.enemyPos);
                if (g >= 0 && FoAiGo(nb, g, now, 1.f)) { nb.goalSet = true; nb.goalPos[0] = nb.enemyPos[0]; nb.goalPos[1] = nb.enemyPos[1]; nb.goalPos[2] = nb.enemyPos[2]; }
            }
        } else if (nb.sub == kCbStrafe && idle && (int)(now - nb.waitUntil) >= 0 && *planned < 2) {
            (*planned)++; const int g = FoAiFindStrafe(nb, nb.enemyPos, rMin, rMax);
            if (g >= 0 && FoAiGo(nb, g, now, 0.85f)) nb.goalSet = true; else nb.waitUntil = now + 600;
        }
        return;
    }
    // ---- SEARCH: to where the enemy was seen last, then look around
    if (nb.top == kAiSearch) {
        if (!nb.goalSet && *planned < 2) {
            (*planned)++; const int g = FoNavNearest(nb.enemyPos);
            if (g >= 0 && FoAiGo(nb, g, now, 1.f)) nb.goalSet = true; else nb.lookUntil = now | 1;            // cannot get there: give up
        } else if (nb.goalSet && idle && !nb.lookUntil) nb.lookUntil = (now + 2200) | 1;
        return;
    }
    // ---- TRAVEL
    if (idle && (int)(now - nb.waitUntil) >= 0 && FoAiDeadEnd(nb)) { FoAiEscape(u, nb, now, "walls in front, left and right (dead end)"); return; }
    if (nb.blocked >= 3) { FoAiEscape(u, nb, now, "the way is blocked again and again"); return; }
    const bool esc = nb.escapeUntil && (int)(now - nb.escapeUntil) < 0;
    // the second of a pair keeps a few steps behind the first one
    if (g_FoAiEnabled && nb.wing && mt && !esc) {
        const float d = FoAiDist2D(nb.pos, mt->pos);
        if (d < 190.f && fabsf(nb.pos[1] - mt->pos[1]) < 120.f) { FoAiHalt(nb); nb.goalSet = false; }
        else if ((!nb.goalSet || idle || (FoAiDist2D(nb.goalPos, mt->pos) > 220.f && now - nb.planAt > 800)) && *planned < 1 && (!nb.nextPlan || (int)(now - nb.nextPlan) >= 0)) {
            (*planned)++; const int g = FoNavNearest(mt->pos);
            if (g >= 0 && FoAiGo(nb, g, now, (d > 450.f) ? 1.f : 0.85f)) { nb.goalSet = true; nb.goalPos[0] = mt->pos[0]; nb.goalPos[1] = mt->pos[1]; nb.goalPos[2] = mt->pos[2]; nb.fails = 0; }
            else if (FoAiIdle(nb) || nb.kind == 0) { nb.fails++; nb.nextPlan = (now + 1200) | 1; if (nb.fails >= 3) { nb.fails = 0; nb.escapeUntil = (now + 8000) | 1; nb.goalSet = false; } }
        }
        return;
    }
    const int tgt = (g_FoAiEnabled && !esc) ? nb.order : 0;
    if (tgt && g_FoBotSh[tgt & 31].valid && g_FoBotSh[tgt & 31].alive) {
        const float* tp = g_FoBotSh[tgt & 31].pos; const float dT = FoAiDist2D(nb.pos, tp);
        if (nb.viaFor != tgt) { nb.viaFor = tgt; nb.via = 0; }
        if (nb.via == 0) {   // once per target: the way point of the group's lane, off to the side of the straight line
            nb.via = -1; nb.goalSet = false;
            const int lane = (nb.squad > 0 && nb.squad < 40) ? g_FoAiSquad[nb.squad].lane : 0; const int from = FoNavNearest(nb.pos); const size_t N = g_FoNavNodes.size();
            if (lane && dT > 1600.f && from >= 0) {
                const float ux = (tp[0] - nb.pos[0]) / dT, uz = (tp[2] - nb.pos[2]) / dT; float off = (float)lane * ((0.4f * dT < 900.f) ? 0.4f * dT : 900.f);
                for (int k = 0; k < 3 && nb.via < 0; k++, off *= 0.6f) {
                    const float vp[3] = { nb.pos[0] + (tp[0] - nb.pos[0]) * 0.5f + uz * off, nb.pos[1], nb.pos[2] + (tp[2] - nb.pos[2]) * 0.5f - ux * off };
                    const int n = FoNavNearest(vp);
                    if (n >= 0 && n != from && (g_FoNavComp.size() != N || g_FoNavComp[(size_t)n] == g_FoNavComp[(size_t)from]) && (g_FoNavSafe.size() != N || g_FoNavSafe[(size_t)n])) nb.via = n + 1;
                }
                if (g_FoAiLogN < 600) { g_FoAiLogN++; if (nb.via > 0) { float q[3]; FoNavNodePos(nb.via - 1, q); Log("[AI] bot userIdx=%d: lane %d -> goes round over (%.0f, %.0f, %.0f) to player userIdx=%d", u, lane, q[0], q[1], q[2], tgt); }
                                                     else Log("[AI] bot userIdx=%d: lane %d has no walkable way point here -> straight to player userIdx=%d", u, lane, tgt); }
            }
        }
        float vpos[3] = {0, 0, 0}; bool viaOn = false;
        if (nb.via > 0) { FoNavNodePos(nb.via - 1, vpos); if (FoAiDist2D(nb.pos, vpos) < 260.f || dT < 900.f) { nb.via = -1; nb.goalSet = false; } else viaOn = true; }
        const float* gp = viaOn ? vpos : tp;
        const bool replan = !nb.goalSet || (!viaOn && FoAiDist2D(tp, nb.goalPos) > 450.f && now - nb.planAt > 2000) || (idle && now - nb.planAt > 700);
        if (replan && *planned < 1 && (!nb.nextPlan || (int)(now - nb.nextPlan) >= 0)) {
            (*planned)++; const int g = viaOn ? nb.via - 1 : FoNavNearest(tp);
            if (g >= 0 && FoAiGo(nb, g, now, 1.f)) { nb.goalSet = true; nb.goalPos[0] = gp[0]; nb.goalPos[1] = gp[1]; nb.goalPos[2] = gp[2]; nb.fails = 0; }
            else if (FoAiIdle(nb) || nb.kind == 0) {
                if (viaOn) { nb.via = -1; nb.goalSet = false; }                                   // the way point cannot be reached: straight on
                else { nb.fails++; nb.nextPlan = (now + 1500) | 1;
                    if (nb.fails >= 2) { nb.fails = 0; nb.escapeUntil = (now + 8000) | 1; nb.goalSet = false;
                        if (g_FoAiLogN < 600) { g_FoAiLogN++; Log("[AI] bot userIdx=%d: no way to player userIdx=%d from here -> patrols for a while", u, tgt); } } }
            }
        }
        return;
    }
    // no target (or none reachable): patrol to a random far cell, wait a little there
    if (idle && (int)(now - nb.waitUntil) >= 0 && *planned < 1) {
        (*planned)++; const int from = FoNavNearest(nb.pos); const int g = FoAiRandomGoal(nb, from);
        if (g >= 0 && g != from && FoAiGo(nb, g, now, 1.f)) { nb.fails = 0; nb.goalSet = true; }
        else { nb.fails++; nb.waitUntil = now + 400 + 400 * (DWORD)(nb.fails > 6 ? 6 : nb.fails); if (nb.fails == 4) FoAiEscape(u, nb, now, "no way to anywhere from here"); }
    }
}

// ------------------------------------------------------------------ all bots, every tick
static void FoAiTick(DWORD now) {
    FoAiDirector(now); FoAiHeatDecay(now);
    int planned = 0;
    for (int u = 2; u <= kFoRosterMax && u < 32; u++) {
        FoNavBot& nb = g_FoNavBot[u]; FoBotSh& sh = g_FoBotSh[u];
        if (!g_FoRoster[u].bot || !sh.valid || !sh.alive) { if (nb.has) { nb.has = false; nb.path.clear(); } InterlockedExchange(&sh.navOn, 0); InterlockedExchange(&sh.blkValid, 0); InterlockedExchange(&sh.fireAt, 0); nb.fails = 0; nb.firing = 0; continue; }
        if (!nb.has) {   // (re)spawned: start from where the server object stands
            if (nb.nextPlan && (int)(now - nb.nextPlan) < 0) continue;
            const int start = FoNavNearest(sh.pos);
            if (start < 0) { nb.nextPlan = (now + 500) | 1; continue; }
            nb.has = true; nb.path.clear(); nb.seg = 0; nb.last = now; nb.fails = 0; nb.kind = 0; nb.t = 0; nb.dur = 1.f; nb.nextPlan = 0;
            FoAiBrainReset(nb); nb.waitUntil = now + 800 + FoNavRand() % 1500; nb.nextThink = (now + 300 + FoNavRand() % 400) | 1;
            FoNavNodePos(start, nb.pos); nb.pos[0] = sh.pos[0]; nb.pos[2] = sh.pos[2];
            nb.path.push_back(start); nb.yaw = (float)(FoNavRand() % 628) / 100.f; nb.face = nb.yaw;
            { const int g = FoBotCharGender(FoBotCharName(u, g_FoRoster[u].side)); nb.gender = (g == 1) ? 1 : 0; }
        }
        float dt = (float)(now - nb.last) / 1000.f; nb.last = now; if (dt > 0.25f) dt = 0.25f;
        if (!nb.nextThink || (int)(now - nb.nextThink) >= 0) { nb.nextThink = (now + 230 + (DWORD)((u * 37) % 60)) | 1; FoAiThink(u, nb, now, &planned); }
        // ---- legs: along the planned way
        float vel[3] = {0, 0, 0}; bool moving = false;
        if (nb.seg + 1 < nb.path.size()) {
            nb.t += dt / nb.dur;
            const float t = (nb.t > 1.f) ? 1.f : nb.t;
            nb.pos[0] = nb.a[0] + (nb.b[0] - nb.a[0]) * t; nb.pos[2] = nb.a[2] + (nb.b[2] - nb.a[2]) * t;
            const float dy = nb.b[1] - nb.a[1];
            if (nb.kind == 1) nb.pos[1] = nb.a[1] + dy * t * t;                                   // falling
            else if (nb.kind == 2) nb.pos[1] = nb.a[1] + dy * t + (((dy > 0) ? 25.f : 55.f) * 4.f * t * (1.f - t));   // jump arc
            else nb.pos[1] = nb.a[1] + dy * t;
            vel[0] = (nb.b[0] - nb.a[0]) / nb.dur; vel[2] = (nb.b[2] - nb.a[2]) / nb.dur;
            moving = (vel[0] * vel[0] + vel[2] * vel[2]) > 30.f * 30.f || nb.kind != 0;
            if (nb.t >= 1.f) {
                if (nb.kind != 0) nb.landUntil = (now + 260) | 1;
                nb.seg++;
                if (nb.seg + 1 >= nb.path.size()) {   // arrived
                    nb.waitUntil = now + ((nb.top == kAiCombat) ? 250 + FoNavRand() % 700 : (nb.top == kAiTravel && !nb.order) ? 1000 + FoNavRand() % 3000 : 200);
                    nb.kind = 0;
                } else {
                    FoNavStartSeg(nb);
                    // is the next leg free in reality? (a door that closed, an object that was moved onto the way ...)
                    bool hitWay = false;
                    if (nb.kind == 0 && !nb.duck) {   // (the first 60 units are left out: the bot's own weapon / gear are objects the ray would hit)
                        const float dx = nb.b[0] - nb.a[0], dy = nb.b[1] - nb.a[1], dz = nb.b[2] - nb.a[2]; const float l = sqrtf(dx * dx + dy * dy + dz * dz);
                        if (l > 90.f) { const float a2[3] = { nb.a[0] + dx * 60.f / l, nb.a[1] + dy * 60.f / l, nb.a[2] + dz * 60.f / l }; hitWay = FoNavRay(a2, nb.b); }
                    }
                    if (hitWay) {
                        nb.blocked++;
                        std::vector<int> cell(1, nb.path[nb.seg + 1]); FoAiHeatAdd(cell, 2000);
                        if (g_FoAiLogN < 600) { g_FoAiLogN++; Log("[AI] bot userIdx=%d: the way ahead is blocked at (%.0f, %.0f, %.0f) -> looks for another one", u, nb.b[0], nb.b[1], nb.b[2]); }
                        nb.path.resize(nb.seg + 1); nb.goalSet = false; nb.planAt = 0; nb.kind = 0;
                    } else if (nb.blocked && nb.seg > 3) nb.blocked = 0;
                }
            }
        }
        // ---- head: at the enemy while fighting, along the way otherwise; turning takes time
        {
            float want = nb.face;
            if (nb.top == kAiCombat && nb.enemy) { const float dx = nb.enemyPos[0] - nb.pos[0], dz = nb.enemyPos[2] - nb.pos[2]; if (dx * dx + dz * dz > 4.f) want = atan2f(dx, dz); }
            else if (nb.top == kAiSearch && nb.lookUntil && !moving) want = nb.face + 1.2f;      // looking around
            else if (moving) want = nb.yaw;
            const float diff = FoAiWrap(want - nb.face), step = ((nb.top == kAiSearch && !moving) ? 2.2f : 9.f) * dt;
            nb.face = FoAiWrap(nb.face + ((diff > step) ? step : (diff < -step) ? -step : diff));
        }
        sh.tgt[0] = nb.pos[0]; sh.tgt[1] = nb.pos[1]; sh.tgt[2] = nb.pos[2];
        sh.vel[0] = vel[0]; sh.vel[1] = 0; sh.vel[2] = vel[2];
        if (g_FoNavFacing) {   // the eye is ~70 above the body centre
            const float eye[3] = {nb.pos[0], nb.pos[1] + kAiEye, nb.pos[2]};
            const LONG ni = (sh.blkIdx + 1) & 1;
            if (FoNavEncodeBlock(nb.face, eye, sh.blk[ni])) { InterlockedExchange(&sh.blkIdx, ni); InterlockedExchange(&sh.blkValid, 1); }
            else { static int s_e = 0; if (s_e++ < 3) Log("[Nav] the engine's rotation encoder is not available -- bots keep the captured input block"); }
        }
        // ---- body: the animations that fit what the bot is doing
        {
            FoAnimState st; st.move = 0; st.dir = 0; st.crouch = (nb.crouch || nb.duck) ? 1 : 0; st.air = 0; st.act = sh.reloading ? 2 : nb.firing ? 1 : 0;
            if (moving) {
                st.move = (nb.speedMul < 0.6f || nb.duck) ? 1 : 2; st.crouch = nb.duck ? 1 : 0;
                st.dir = ((int)floorf(FoAiWrap(atan2f(vel[0], vel[2]) - nb.face) / 0.7853982f + 0.5f)) & 7;
                if (nb.kind == 2) st.air = (nb.t < 0.3f) ? 1 : 2; else if (nb.kind == 1) st.air = 2;
            }
            if (!st.air && nb.landUntil && (int)(now - nb.landUntil) < 0) st.air = 3;
            const int key = st.move | (st.dir << 2) | (st.crouch << 5) | (st.air << 6) | ((g_FoPlWeap[u].want + 1) << 8) | (st.act << 20);
            if (key != nb.animKey) {
                nb.animKey = key; FoAnimPick pk; FoAnimChoose(nb.gender, g_FoPlWeap[u].prefix, st, &pk);
                InterlockedExchange(&sh.animUp, (pk.upper >= 0) ? (LONG)(pk.upper | (pk.upperLoop << 16)) : -1);
                InterlockedExchange(&sh.animLo, (pk.lower >= 0) ? (LONG)(pk.lower | (pk.lowerLoop << 16)) : -1);
            }
        }
        InterlockedExchange(&sh.navMoving, moving ? 1 : 0);
        InterlockedExchange(&sh.navOn, 1);
    }
}
