// fo_botnet.inc -- in-process emulated network-client bots + roster (port of tools/fobot, 2026-11-16)
//
// A bot is a scripted engine client: a UDP socket to the host's own engine server (127.0.0.1:27889) that replays the captured
// handshake (templates in fo_bottmpl.inc), answers the server's state messages and then keeps sending player updates
// (gid 0x64) that place the bot on its spawn point. One thread per bot; the thread only touches its own state, the shared
// player table g_FoBotSh (filled by FoPlayersPosTick on the game thread) and Log().
//
// Roster (below): who is in the room / match. Every side of the room has `perTeam` seats (default 8, 16 per room); seats not
// taken by humans are filled with bots. A human choosing a side takes a seat -> one bot of that side leaves, the other side
// is topped up. All roster changes run on the game thread (Tick); bots become real engine clients only while a match runs.
#include <vector>
#include <cmath>
#include <string>
#include <algorithm>
#include <functional>

// ------------------------------------------------------------------ bit IO (LSB-first, like CPacket_Write/Read)
struct FoBW {
    std::vector<uint8_t> buf; uint64_t cur; unsigned nbit;
    FoBW() : cur(0), nbit(0) {}
    void W(uint32_t v, unsigned n) {
        if (!n) return;
        const uint64_t mask = (n >= 32) ? 0xFFFFFFFFull : ((1ull << n) - 1);
        cur |= ((uint64_t)v & mask) << nbit; nbit += n;
        while (nbit >= 8) { buf.push_back((uint8_t)cur); cur >>= 8; nbit -= 8; }
    }
    std::vector<uint8_t> Bytes(int pad) const {
        std::vector<uint8_t> out = buf;
        if (nbit > 0) out.push_back((uint8_t)cur);
        while (pad > 1 && (out.size() % (size_t)pad) != 0) out.push_back(0);
        return out;
    }
    int BitLen() const { return (int)buf.size() * 8 + (int)nbit; }
};
struct FoBR {
    const uint8_t* p; size_t n; unsigned pos;
    FoBR(const uint8_t* d, size_t len, unsigned at = 0) : p(d), n(len), pos(at) {}
    int Left() const { return (int)(n * 8) - (int)pos; }
    uint32_t Read(unsigned cnt) {
        uint64_t v = 0;
        for (unsigned i = 0; i < cnt; i++) {
            const unsigned q = pos + i;
            if ((q >> 3) >= n) break;
            if ((p[q >> 3] >> (q & 7)) & 1) v |= (1ull << i);
        }
        pos += cnt; return (uint32_t)v;
    }
};

static uint32_t g_FoCrcTab[256]; static bool g_FoCrcInit = false;
static uint8_t FoCrcByte(const uint8_t* d, size_t n) {
    if (!g_FoCrcInit) {
        for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1); g_FoCrcTab[i] = c; }
        g_FoCrcInit = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = g_FoCrcTab[(c ^ d[i]) & 0xFF] ^ (c >> 8);
    c ^= 0xFFFFFFFFu;
    return (uint8_t)(c ^ (c >> 8) ^ (c >> 16) ^ (c >> 24));
}
static std::vector<uint8_t> FoFrame(const FoBW& body) {
    std::vector<uint8_t> b = body.Bytes(1);
    while (((b.size() + 1) % 4) != 0) b.push_back(0);
    std::vector<uint8_t> out; out.push_back(FoCrcByte(b.data(), b.size()));
    out.insert(out.end(), b.begin(), b.end());
    return out;
}
static uint32_t FoReadLen(FoBR& r) {
    uint32_t v = r.Read(7);
    if (r.Read(1) != 0) {
        v |= r.Read(3) << 7;
        if (r.Read(1) != 0) {
            uint32_t bit = 0x400;
            for (;;) {
                if (r.Read(1) != 0) v |= bit;
                bit <<= 1;
                if (r.Read(1) == 0) break;
                if (r.Left() <= 0) break;
            }
        }
    }
    return v;
}
static void FoWriteLen(FoBW& w, uint32_t v) {
    w.W(v & 0x7F, 7);
    uint32_t rest = v >> 7;
    if (rest == 0) { w.W(0, 1); return; }
    w.W(1, 1); w.W(rest & 7, 3); rest >>= 3;
    if (rest == 0) { w.W(0, 1); return; }
    w.W(1, 1);
    for (;;) {
        w.W(rest & 1, 1); rest >>= 1;
        if (rest == 0) { w.W(0, 1); return; }
        w.W(1, 1);
    }
}

static DWORD g_FoNetT0 = 0;
static uint32_t FoNetTick() { return (uint32_t)(GetTickCount() - g_FoNetT0); }
static const uint32_t kFoNetMagic = 0x01337F10u;
static const uint8_t kFoNetGuid[16] = { 0x90, 0x05, 0x56, 0xDF, 0x18, 0xD9, 0x51, 0x4A, 0x9C, 0xB1, 0x38, 0xEB, 0xBE, 0x38, 0x79, 0xAD };   // CUDPDriver+0x158

static std::vector<uint8_t> FoNetQuery(uint8_t token) {
    FoBW w; w.W(kFoNetMagic, 32); w.W(0, 3); for (int i = 0; i < 16; i++) w.W(kFoNetGuid[i], 8); w.W(token, 8);
    return w.Bytes(4);
}
static std::vector<uint8_t> FoNetConnRequest(uint32_t bandwidth) {
    FoBW w; w.W(kFoNetMagic, 32); w.W(2, 3); for (int i = 0; i < 16; i++) w.W(kFoNetGuid[i], 8); w.W(bandwidth, 32);
    return w.Bytes(4);
}
// Frame layout after the checksum byte (CUDPConn::FlushOutgoingQueues, Engine 0x474A46): [1 heartbeat][1 ping request + u32 own time]
// [1 ping response + u32 echoed time][1 guaranteed][1 unguaranteed]. The ping RESPONSE is not optional: the server drops a connection
// that did not answer its ping requests for 120 s (CUDPConn timeout check, Engine 0x46FBA5: now - conn+0x154 > 120000; +0x154 is only
// refreshed by a ping response, 0x470C63). Bots never answered -> every bot vanished from the match exactly 2 minutes after connecting.
// echo = the server's request time + how long the bot held it (0x46FB35), or nullptr when there is nothing to answer.
static std::vector<uint8_t> FoNetKeepalive(uint32_t seq, const uint32_t* echo = nullptr) {
    FoBW w; w.W(1, 1); w.W(0, 1); w.W(seq & 0x1FFF, 13); w.W(0, 1); w.W(1, 1); w.W(FoNetTick(), 32);
    if (echo) { w.W(1, 1); w.W(*echo, 32); } else w.W(0, 1);
    w.W(0, 1); w.W(0, 1);
    return FoFrame(w);
}
static std::vector<uint8_t> FoNetGuaranteed(uint32_t hbSeq, uint32_t gseq, const std::vector<uint8_t>& payload, int nbits, const uint32_t* echo = nullptr) {
    FoBW w; w.W(1, 1); w.W(0, 1); w.W(hbSeq & 0x1FFF, 13); w.W(0, 1); w.W(1, 1); w.W(FoNetTick(), 32);
    if (echo) { w.W(1, 1); w.W(*echo, 32); } else w.W(0, 1);
    w.W(1, 1); w.W(gseq & 0x1FFF, 13); w.W(0, 1);
    FoWriteLen(w, (uint32_t)nbits);
    for (int i = 0; i < nbits; i++) w.W((payload[(size_t)(i >> 3)] >> (i & 7)) & 1, 1);
    w.W(0, 1); w.W(0, 1);
    return FoFrame(w);
}

// ------------------------------------------------------------------ connection layer: receive side
struct FoNetMsg { int bits; std::vector<uint8_t> data; };
struct FoNetOoo { std::vector<uint8_t> data; unsigned pos; bool cont; };
struct FoNetSession {
    uint32_t expect; std::vector<uint8_t> partial; int partialN; std::vector<FoNetMsg> out;
    uint32_t hbSeqRx; bool haveAck; std::map<uint32_t, FoNetOoo> ooo;
    bool pingReq; uint32_t pingTs; DWORD pingAt; unsigned pingReqN, pingRespN;   // the server's last ping request (answered in the next frame the bot sends)
    FoNetSession() : expect(1), partialN(0), hbSeqRx(0), haveAck(false), pingReq(false), pingTs(0), pingAt(0), pingReqN(0), pingRespN(0) {}
    static void AppendBits(std::vector<uint8_t>& dst, int& n, FoBR& src, int cnt) {
        for (int i = 0; i < cnt; i++) {
            if ((size_t)(n >> 3) >= dst.size()) dst.push_back(0);
            if (src.Read(1) == 1) dst[(size_t)(n >> 3)] |= (uint8_t)(1u << (n & 7));
            n++;
        }
    }
    void Consume(const uint8_t* b, size_t len, unsigned pos, bool cont) {
        FoBR r(b, len, pos);
        expect++;
        for (;;) {
            const int l = (int)FoReadLen(r);
            if (l == 0) { if (r.Read(1) == 0) break; continue; }
            if (l > r.Left()) break;
            AppendBits(partial, partialN, r, l);
            const bool more = r.Read(1) == 1;
            if (more || !cont) { FoNetMsg m; m.bits = partialN; m.data = partial; out.push_back(m); partial.clear(); partialN = 0; }
            if (!more) break;
        }
    }
    bool Feed(const uint8_t* b, size_t len) {
        if (len < 2 || FoCrcByte(b + 1, len - 1) != b[0]) return false;
        FoBR r(b, len); r.Read(8);
        if (r.Read(1) == 1) {
            if (r.Read(1) == 0) { hbSeqRx = r.Read(13); haveAck = true; if (r.Read(1) == 1) r.Read(8); }
            else r.Read(8);
        }
        if (r.Read(1) == 1) { pingTs = r.Read(32); pingAt = GetTickCount(); pingReq = true; pingReqN++; }   // ping request: must be echoed (see FoNetKeepalive)
        if (r.Read(1) == 1) { r.Read(32); pingRespN++; }                                                     // the server's answer to our own request
        if (r.Read(1) == 1) {
            const uint32_t seq = r.Read(13); const bool cont = r.Read(1) == 1;
            const uint32_t diff = (seq - expect) & 0x1FFF;
            if (diff == 0) {
                Consume(b, len, r.pos, cont);
                for (;;) {
                    std::map<uint32_t, FoNetOoo>::iterator it = ooo.find(expect & 0x1FFF);
                    if (it == ooo.end()) break;
                    FoNetOoo p = it->second; ooo.erase(it);
                    Consume(p.data.data(), p.data.size(), p.pos, p.cont);
                }
            } else if (diff < 4096) {
                FoNetOoo o; o.data.assign(b, b + len); o.pos = r.pos; o.cont = cont; ooo[seq] = o;
            }
        }
        return true;
    }
};

// ------------------------------------------------------------------ shared state (game thread -> bot threads)
// navOn: the navigation (fo_nav.inc, game thread) drives this bot -- tgt = where its body centre is now, vel = its velocity; navMoving: walking
struct FoBotSh { volatile LONG valid; volatile LONG team; volatile LONG code; volatile LONG dead; volatile LONG alive; float pos[3];
                 volatile LONG navOn; volatile LONG navMoving; float tgt[3]; float vel[3];
                 volatile LONG blkIdx, blkValid; char blk[2][132];      // the bot's own input block (facing + eye position), written by the navigation
                 float hp;                                              // hit points as the server has them (0 = not known)
                 volatile LONG weapWant, weapCur;                       // weapon record index the bot should hold / the server has in its hands (-1 = none)
                 volatile LONG animLo, animUp;                          // the bot's own animations: index | loop << 16 for the lower / upper body (-1 = none)
                 volatile LONG objId, objSer;                           // the player's object as the network names it: id + serial (-1 = not known)
                 volatile LONG ammoIdx;                                 // ammo record index of the weapon in the hands (-1 = not known)
                 volatile LONG fireAt, fireAcc, fireMs, fireClip, fireReloadMs, firePellets;   // attack order of the brain: enemy userIdx (0 = hold fire), hit chance in 1/1000, pace, clip, reload time, hit reports per shot
                 volatile LONG reloading; };                            // set by the bot thread while it reloads
static int   g_FoNavEnabled = 1;            // bots.ini "nav=0": bots stand on their spawn points as before
static float g_FoNavSpeed = 380.f;          // bots.ini "moveSpeed=N" (units per second)
static int   g_FoNavBudgetMs = 4;           // bots.ini "navBudget=ms": nav build time per frame
// Animation part of the player update (flag 0x10, GameServer 0x1016CB90): u8 count, per tracker u8 id, u16 weight set, 1 bit "playing",
// u16 animation (index into the model's list), 1 bit [u16], 1 bit [u32 time], 1 bit loop, 1 bit [f32 rate]; then u8 (24), 2 bits.
// The bot chooses the two animations itself (fo_anim.inc / fo_ai.inc): upper body = tracker 28 (weight set 3), lower body = tracker 24 (weight set 2).
static int g_FoBotAnim = 1;                 // bots.ini "anim=0": bots send no animation part
static bool FoAnimBits(LONG lo, LONG up, char* out /* >= 200 */) {
    if (lo < 0) return false;
    int n = 0;
    #define FO_AB(v, k) for (int q = 0; q < (k); q++) out[n++] = (char)('0' + (((uint32_t)(v) >> q) & 1))
    FO_AB((up >= 0) ? 2 : 1, 8);
    for (int i = (up >= 0) ? 0 : 1; i < 2; i++) {
        const LONG v = i ? lo : up;
        FO_AB(i ? 24 : 28, 8); FO_AB(i ? 2 : 3, 16);
        FO_AB(1, 1); FO_AB(v & 0xFFFF, 16);     // playing, animation
        FO_AB(0, 1);                            // no extra u16
        FO_AB(0, 1);                            // no explicit time
        FO_AB((v >> 16) & 1, 1);                // loop
        FO_AB(1, 1); FO_AB(0x3F800000u, 32);    // rate 1.0
    }
    FO_AB(24, 8); FO_AB(0, 1); FO_AB(0, 1);
    #undef FO_AB
    out[n] = 0;
    return true;
}
static int   g_FoAiEnabled = 1;            // bots.ini "ai=0": no brains (director / combat states), the bots only patrol
static int   g_FoBotAttack = 1;            // bots.ini "attack=0": the bots do not shoot
static int   g_FoBotSkill = 50;            // bots.ini "skill=0..100": how well the bots shoot (50 = default)
static int   g_FoNavFacing = 1;             // bots.ini "facing=0": bots do not turn along their way (captured input block)
static int   g_FoBotMoveBlock = 1;          // bots.ini "moveBlock=0": walking bots keep the idle input block
static char  g_FoHostMoveBlk[130]; static volatile LONG g_FoHostMoveBlkValid = 0;   // the host's last input block of a moving update
static FoBotSh g_FoBotSh[40];                       // by userIdx
static volatile DWORD g_FoClkOrigin = 0;            // match clock: ts = GetTickCount() - origin (set from the host's own 0x64 messages)
static int  g_FoBotUpdDelay = -1;           // bots.ini "updDelay=ms": delay between the last handshake message and the first player update (-1 = per-bot variants)
static int  g_FoBotHostBlock = -1;          // bots.ini "hostBlock=0/1": 1 = every bot sends the host's idle input block, 0 = the captured blocks, -1 = even userIdx host block
static volatile LONG  g_FoClkValid = 0;
// The host's own idle input block (121 bits as '0'/'1', from its 0x64 updates that carry no movement): bots replay it so they hold the pose/weapon
// state of a real standing player instead of the old captured blocks.
static char g_FoHostBlkBuf[2][130]; static volatile LONG g_FoHostBlkIdx = 0, g_FoHostBlkValid = 0;

// ------------------------------------------------------------------ captured message templates
struct FoBotTmplRaw { std::vector<uint8_t> raw; int nbits; };
#include "fo_bottmpl.inc"
static std::map<std::string, FoBotTmplRaw> g_FoBotT; static bool g_FoBotTInit = false;
static void FoBotTInit() {
    if (g_FoBotTInit) return; g_FoBotTInit = true;
    for (int i = 0; i < kFoBotTmplCount; i++) {
        FoBotTmplRaw t; t.nbits = g_FoBotTmpls[i].nbits;
        const char* h = g_FoBotTmpls[i].hex;
        for (size_t k = 0; h[k] && h[k + 1]; k += 2) {
            auto hv = [](char c) -> int { return (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : 0; };
            t.raw.push_back((uint8_t)(hv(h[k]) * 16 + hv(h[k + 1])));
        }
        g_FoBotT[g_FoBotTmpls[i].key] = t;
    }
}
// idle input/camera blocks (121 bits), bot k replays block k % 8
static const char* const kFoIdleBlocks[8] = {
    "0000000001101100101011110010100101101000000000110110011010011101101000001101000100010010110101100000101111110100000011001",
    "0000000001111100011010000100111101101000101111100001010110110111001000001101000100111010100011100010111111110100000011001",
    "0000000000010010110011110100011001101000010011010101011100110010101000001101000100001101000101100010011111110100000011001",
    "1101111001010100101000001110111000110100100011110011000101000110101000001101000100111010001011100011100101110010000011001",
    "1111111011000010100111111110010111010000010110100000001011100010011000001101000100100110001110100100010011010010000011001",
    "1111111000111100000111110001101011010000110110100110100110110001011000001101000100000110001101100111000011010010000011001",
    "1111111001011100000000001111111011010000110111110001010101111010101000001101000101100101000111100110011011010010000011001",
    "1111111001011100001000000100111011010000000100110110000101001101001000001101000100101000001111100001100111010010000011001",
};

// ------------------------------------------------------------------ the bot
struct FoBotCfg { int userIdx; uint8_t team; /* raw team 1/2 */ float x, y, z; bool place; int block; int move; };
struct FoBotPending { uint32_t seq; std::vector<uint8_t> data; int nbits; DWORD last; bool sent; };
struct FoBotEvent { DWORD at; std::function<void()> fn; };

struct FoBot {
    FoBotCfg cfg; char nick[16];
    HANDLE thread; volatile LONG stop; volatile LONG done; volatile LONG engId; volatile LONG inWorld;
    // thread-private
    SOCKET sock; FoNetSession sess; uint32_t nextSeq; std::vector<FoBotPending> pend; std::vector<FoBotEvent> events;
    std::map<std::string, bool> state; bool updating; bool placed; DWORD t0;
    FoBot() : thread(nullptr), stop(0), done(0), engId(-1), inWorld(0), sock(INVALID_SOCKET), nextSeq(1), updating(false), placed(false), t0(0) { nick[0] = 0; memset(&cfg, 0, sizeof(cfg)); }

    void L(const char* fmt, ...) {
        char b[600]; va_list ap; va_start(ap, fmt); _vsnprintf_s(b, sizeof(b), _TRUNCATE, fmt, ap); va_end(ap);
        Log("[Bot%02d] %s", cfg.userIdx, b);
    }
    void At(DWORD ms, std::function<void()> fn) { FoBotEvent e; e.at = GetTickCount() + ms; e.fn = fn; events.push_back(e); }
    void RunEvents() {
        const DWORD now = GetTickCount();
        std::vector<FoBotEvent> due, rest;
        for (size_t i = 0; i < events.size(); i++) { if ((int)(now - events[i].at) >= 0) due.push_back(events[i]); else rest.push_back(events[i]); }
        events.swap(rest);
        std::sort(due.begin(), due.end(), [](const FoBotEvent& a, const FoBotEvent& b) { return (int)(a.at - b.at) < 0; });
        for (size_t i = 0; i < due.size(); i++) due[i].fn();
    }
    void Queue(const FoBW& w) {
        FoBotPending p; p.seq = nextSeq++; p.data = w.Bytes(1); p.nbits = w.BitLen(); p.last = 0; p.sent = false; pend.push_back(p);
    }
    static void PatchBits(std::vector<uint8_t>& raw, int pos, int width, uint32_t v) {
        for (int i = 0; i < width; i++) {
            const uint8_t bit = (uint8_t)((v >> i) & 1);
            uint8_t& by = raw[(size_t)((pos + i) >> 3)]; const int sh = (pos + i) & 7;
            by = (uint8_t)((by & ~(1u << sh)) | (bit << sh));
        }
    }
    // The captured messages carry the 8-character name "TestUser" as a zero-terminated UTF-16 string at a byte-aligned offset: it is cut out
    // and the bot's own name (1..15 characters) is put in its place; everything behind it moves by whole bytes. Returns the change in bits.
    int PatchName(std::vector<uint8_t>& raw, int off) {
        const int n = (int)strlen(nick);
        if (n < 1 || (size_t)(off + 16) > raw.size()) return 0;
        raw.erase(raw.begin() + off, raw.begin() + off + 16);
        std::vector<uint8_t> nm; for (int i = 0; i < n; i++) { nm.push_back((uint8_t)nick[i]); nm.push_back(0); }
        raw.insert(raw.begin() + off, nm.begin(), nm.end());
        return (n - 8) * 16;
    }
    // kind: 0 plain, 1 = prof (raw[2]=userIdx raw[3]=team, name@6), 2 = p67 (name@1, userIdx@bit 514), 3 = st4 reply, 4 = name@2
    void QueueGame(const char* key, int kind = 0) {
        std::map<std::string, FoBotTmplRaw>::iterator it = g_FoBotT.find(key);
        if (it == g_FoBotT.end()) { L("missing template %s", key); return; }
        std::vector<uint8_t> raw = it->second.raw;
        int nbits = it->second.nbits;
        if (kind == 1) { raw[2] = (uint8_t)cfg.userIdx; raw[3] = cfg.team; nbits += PatchName(raw, 6); }
        else if (kind == 2) { PatchBits(raw, 514, 8, (uint32_t)cfg.userIdx); nbits += PatchName(raw, 1); }   // userIdx first: its bit offset is behind the name
        else if (kind == 3) { raw[2] = 0x9C; raw[3] = 0xF5; raw[4] = 0x5B; raw[5] = 0xBD; }
        else if (kind == 4) { nbits += PatchName(raw, 2); }
        FoBW w; w.W(11, 4); w.W(1, 2);
        for (int i = 0; i < nbits && (size_t)(i >> 3) < raw.size(); i++) w.W((raw[(size_t)(i >> 3)] >> (i & 7)) & 1, 1);
        Queue(w);
    }
    void QueueEng(const char* key, uint32_t id) {
        std::map<std::string, FoBotTmplRaw>::iterator it = g_FoBotT.find(key);
        if (it == g_FoBotT.end()) return;
        FoBW w; w.W(id, 4);
        for (int i = 0; i < it->second.nbits; i++) w.W((it->second.raw[(size_t)(i >> 3)] >> (i & 7)) & 1, 1);
        Queue(w);
    }
    void QueueEng9() { FoBW w; w.W(9, 4); Queue(w); }
    void QueueRespawn(uint32_t mode) { FoBW w; w.W(11, 4); w.W(1, 2); w.W(0x52, 8); w.W(mode, 8); Queue(w); }   // gid 0x52 + 8-bit mode (GameServer 0x100DE3F0)
    bool wasDead = false; int deadTries = 0; DWORD nextTry = 0;
    LONG animLoSent = -2, animUpSent = -2; DWORD animAt = 0;
    bool wasAlive = false; int aliveN = 0;
    // ---- attack. FEAR Online reports hits from the CLIENT: gid 0xDB, sub-id 0x1A (GameServer 0x100E6380, case 0x1A) =
    //   f32 x3 where the shot starts, f32 x3 where it ends, u32 rounds left, 1 bit (0), 1 bit (1), the object that was hit
    //   (1 bit "present", id in pieces of 8 / 4 / 2 / 2 ... bits each followed by a "more" bit, u16 serial of the object) and, for a hit,
    //   the u16 record index of the skeleton node that was hit (category Character/Models/Skeletons/Nodes: 49 Upper_Torso, 152 Torso_Base,
    //   0 Pelvis, 60 HeadShot ...). A miss names object id 0xFFFFFFFF with serial 0x07FF and ends there. The server takes one round from
    //   the clip, shows the shot to the other clients and, if an enemy was named, deals the weapon's damage for that node.
    //   Reload: gid 0x86 = u16 weapon record, u16 ammo record (GameServer 0x100DDF30).
    DWORD fireNext = 0, reloadUntil = 0; int clipLeft = -1, burstLeft = 0, ammoTotal = 120, shotLogN = 0; unsigned frnd = 0;
    unsigned FRand() { if (!frnd) frnd = 77u + (unsigned)cfg.userIdx * 7919u + GetTickCount(); frnd = frnd * 1664525u + 1013904223u; return (frnd >> 8) & 0xFFFF; }
    void QueueReload(uint32_t rec, uint32_t ammo) { FoBW w; w.W(11, 4); w.W(1, 2); w.W(0x86, 8); w.W(rec & 0xFFFF, 16); w.W(ammo & 0xFFFF, 16); Queue(w); }
    void QueueShot(const float* from, const float* to, uint32_t rounds, bool hit, uint32_t objId, uint32_t serial, uint32_t node) {
        FoBW w; w.W(11, 4); w.W(1, 2); w.W(0xDB, 8); w.W(0x1A, 8);
        for (int i = 0; i < 3; i++) { uint32_t u; memcpy(&u, &from[i], 4); w.W(u, 32); }
        for (int i = 0; i < 3; i++) { uint32_t u; memcpy(&u, &to[i], 4); w.W(u, 32); }
        w.W(rounds, 32); w.W(0, 1); w.W(1, 1);
        w.W(1, 1);                                              // an object reference follows
        if (hit) {
            uint32_t rest = objId; int k = 8;
            for (;;) { w.W(rest & ((1u << k) - 1u), k); rest >>= k; if (!rest) { w.W(0, 1); break; } w.W(1, 1); if (k > 2) k >>= 1; }
            w.W(serial & 0xFFFF, 16); w.W(node & 0xFFFF, 16);
        } else {                                                // "nothing": id 0xFFFFFFFF, serial 0x07FF -- bit for bit what the real client sends for a miss
            w.W(0xFF, 8); w.W(1, 1); w.W(0xF, 4); w.W(1, 1);
            for (int i = 0; i < 9; i++) { w.W(3, 2); w.W(1, 1); }
            w.W(3, 2); w.W(0, 1); w.W(0x07FF, 16);
        }
        Queue(w);
    }
    void AttackTick() {
        FoBotSh& sw = g_FoBotSh[cfg.userIdx & 31]; const DWORD nowF = GetTickCount();
        if (!sw.valid || !sw.alive) { clipLeft = -1; reloadUntil = 0; fireNext = 0; burstLeft = 0; if (sw.reloading) InterlockedExchange(&sw.reloading, 0); return; }
        const int clip = (sw.fireClip > 0) ? (int)sw.fireClip : 30;
        if (clipLeft < 0 || clipLeft > clip) { clipLeft = clip; ammoTotal = clip * 4; }
        if (reloadUntil && (int)(nowF - reloadUntil) >= 0) { reloadUntil = 0; clipLeft = clip; InterlockedExchange(&sw.reloading, 0); }
        if (!g_FoBotAttack || reloadUntil || sw.weapWant < 0 || sw.weapWant != sw.weapCur) return;
        if (clipLeft <= 0) {   // empty: reload
            QueueReload((uint32_t)sw.weapWant, (sw.ammoIdx >= 0) ? (uint32_t)sw.ammoIdx : 0xFFFFu);
            reloadUntil = (nowF + (DWORD)((sw.fireReloadMs > 0) ? sw.fireReloadMs : 2300)) | 1; InterlockedExchange(&sw.reloading, 1);
            if (ammoTotal < clip) ammoTotal = clip * 4;
            return;
        }
        const LONG tgt = sw.fireAt;
        if (tgt <= 0 || tgt >= 32) { fireNext = 0; burstLeft = 0; return; }
        if (fireNext && (int)(nowF - fireNext) < 0) return;
        const FoBotSh& v = g_FoBotSh[tgt]; if (!v.valid || !v.alive) return;
        const float* src = sw.navOn ? sw.tgt : sw.pos;
        const float from[3] = { src[0], src[1] + 55.f, src[2] };
        const int pellets = (sw.firePellets > 1) ? (int)sw.firePellets : 1; int hits = 0;
        for (int p = 0; p < pellets; p++) {
            const bool hit = v.objId >= 0 && (LONG)(FRand() % 1000u) < sw.fireAcc;
            float to[3]; uint32_t node = 49;
            if (hit) {
                static const uint32_t kLimb[6] = { 19, 134, 359, 279, 361, 254 };
                const unsigned r = FRand() % 100u; float up = 35.f;
                if (r < 7) { node = 60; up = 72.f; } else if (r < 55) { node = 49; up = 35.f; } else if (r < 75) { node = 152; up = 12.f; } else if (r < 86) { node = 0; up = -5.f; } else { node = kLimb[FRand() % 6u]; up = -35.f; }
                to[0] = v.pos[0] + (float)((int)(FRand() % 17u) - 8); to[1] = v.pos[1] + up; to[2] = v.pos[2] + (float)((int)(FRand() % 17u) - 8);
                hits++;
            } else {   // past the enemy
                const float ox = (float)((int)(FRand() % 201u) - 100), oy = (float)((int)(FRand() % 121u) - 40), oz = (float)((int)(FRand() % 201u) - 100);
                for (int k = 0; k < 3; k++) to[k] = from[k] + ((v.pos[k] + ((k == 0) ? ox : (k == 1) ? oy : oz)) - from[k]) * 1.4f;
            }
            QueueShot(from, to, (uint32_t)((ammoTotal > 1) ? ammoTotal - 1 : 1), hit, (uint32_t)v.objId, (uint32_t)v.objSer, node);
        }
        clipLeft--; if (ammoTotal > 1) ammoTotal--;
        const DWORD iv = (DWORD)((sw.fireMs > 0) ? sw.fireMs : 110);
        fireNext = (fireNext && nowF - fireNext < 200) ? ((fireNext + iv) | 1) : ((nowF + iv) | 1);     // keeps the weapon's pace although this runs every 50 ms
        if (iv < 300) { if (burstLeft <= 0) burstLeft = 3 + (int)(FRand() % 6u); if (--burstLeft == 0) fireNext = (nowF + iv + 250 + FRand() % 500u) | 1; }   // automatic weapons: bursts
        if (shotLogN < 6) { shotLogN++; L("shoots at player userIdx=%ld (object %ld/%ld): %d of %d on target, hit chance %ld/1000, %d rounds in the clip", (long)tgt, (long)v.objId, (long)v.objSer, hits, pellets, (long)sw.fireAcc, clipLeft); }
    }
    DWORD weapAt = 0; int weapLogN = 0;
    // weapon into the hands: gid 0x81 = u16 weapon record index, u16 ammo record index (0xFFFF = none -> the weapon's default ammo)
    void QueueWeapon(uint32_t rec) { FoBW w; w.W(11, 4); w.W(1, 2); w.W(0x81, 8); w.W(rec & 0xFFFF, 16); w.W(0xFFFF, 16); Queue(w); }
    int rxOther = 0; DWORD lastRx = 0, nextStat = 0; unsigned rxCount = 0; unsigned pingEchoN = 0;
    void SendHello() {
        uint8_t blob[0x58]; memset(blob, 0, sizeof(blob));
        for (int i = 0; i < 16; i++) {
            const uint16_t c = (i < (int)strlen(nick)) ? (uint16_t)(uint8_t)nick[i] : 0; const int j = i ^ 1;
            blob[j * 2] = (uint8_t)c; blob[j * 2 + 1] = (uint8_t)(c >> 8);
        }
        FoBW w; w.W(5, 4); w.W(1, 2); w.W(sizeof(blob), 16);
        for (int i = 0; i < (int)sizeof(blob); i++) w.W(blob[i], 8);
        Queue(w);
    }
    void AckBurst() {
        QueueGame("ff32"); QueueEng("eng7a", 7);
        At(30, [this]() { QueueGame("m7a1"); QueueGame("m7a2"); });
        At(1030, [this]() { QueueGame("ff63"); });
        At(2030, [this]() { QueueGame("ff64"); QueueGame("f4"); });
        At(2530, [this]() { QueueGame("st0d"); });
    }
    void OnState(uint32_t st, uint32_t idx) {
        char key[16]; _snprintf_s(key, sizeof(key), _TRUNCATE, "st%02x", st);
        if (idx < 64) InterlockedExchange(&engId, (LONG)idx);
        if (state[key] && st != 1) return;
        state[key] = true;
        switch (st) {
        case 3: QueueGame("prof", 1); QueueGame("p67a", 2); break;
        case 4: QueueGame("st4", 3); break;
        case 8: QueueGame("st8"); break;
        case 0x0A: QueueGame("st0a"); break;
        case 0x0B: At(1000, [this]() { QueueGame("p67b", 2); }); break;
        case 0x10:
            QueueGame("m7b"); QueueGame("f0"); QueueGame("a3b"); QueueGame("m8b");
            QueueGame("st10", 4); QueueGame("p67c", 2);
            At(300, [this]() {
                QueueGame("m70"); QueueEng("eng7b", 7); QueueGame("m81a"); QueueGame("m81b"); QueueGame("m52"); QueueGame("mdb"); QueueGame("m77");
            });
            At((DWORD)UpdDelay(), [this]() { StartUpdates(); });
            break;
        default: break;
        }
    }
    void Handle(const FoNetMsg& m) {
        FoBR r(m.data.data(), m.data.size());
        const uint32_t id = r.Read(5);
        switch (id) {
        case 6: if (!state["eng6"]) { state["eng6"] = true; At(300, [this]() { QueueEng9(); }); } break;
        case 7: if (state["eng6"] && !state["eng7"]) { state["eng7"] = true; AckBurst(); } break;
        case 13: {
            const uint32_t gid = r.Read(8);
            if (gid == 0xF5) {
                const uint32_t idx = r.Read(8); const uint32_t st = r.Read(8);
                if (st == 2) L("SERVER ERROR state 2: code %u (idx %u) -- the server rejects / kicks this client", r.Read(8), idx);
                else if (st != 1 && !state[std::string("log") + (char)('A' + (st & 15))]) { state[std::string("log") + (char)('A' + (st & 15))] = true; L("server F5 state %u idx %u", st, idx); }
                OnState(st, idx);
            }
            break; }
        default: if (rxOther++ < 30) L("server engine message id %u (%u bits)", id, (unsigned)m.data.size() * 8u); break;
        }
    }
    // ---- player updates (gid 0x64)
    struct Mv { uint32_t tailBits, tailByte; uint8_t code; float pos[3]; float vel[3]; };
    void BuildUpdate(uint32_t ts, const char* blk, const Mv* mv, const char* anim = nullptr) {
        FoBW w; w.W(11, 4); w.W(1, 2); w.W(0x64, 8); w.W(ts, 32);
        w.W(0x08u | (anim ? 0x10u : 0u) | (mv ? 0x20u : 0u), 8);
        for (const char* c = blk; *c; c++) w.W(*c == '1' ? 1u : 0u, 1);
        if (anim) for (const char* c = anim; *c; c++) w.W(*c == '1' ? 1u : 0u, 1);   // animation trackers (flag 0x10) come before the movement
        if (mv) {
            w.W(mv->code, 8);
            for (int i = 0; i < 3; i++) { uint32_t u; memcpy(&u, &mv->pos[i], 4); w.W(u, 32); }
            for (int i = 0; i < 3; i++) { uint32_t u; memcpy(&u, &mv->vel[i], 4); w.W(u, 32); }
            w.W(mv->tailBits, 3); w.W(mv->tailByte, 8);
        }
        Queue(w);
    }
    int upN; DWORD upT0;
    uint32_t TsNow() {
        if (g_FoClkValid) return (uint32_t)(GetTickCount() - g_FoClkOrigin);
        return (uint32_t)(GetTickCount() - upT0) + 60000u;
    }
    bool UseHostBlock() const { return g_FoHostBlkValid && (g_FoBotHostBlock == 1 || (g_FoBotHostBlock == -1 && (cfg.userIdx & 1) == 0)); }
    int  UpdDelay() const { return g_FoBotUpdDelay >= 0 ? g_FoBotUpdDelay : 300; }   // all variants (700/1500/3500) placed correctly; the shortest delay shortens the hover at the start
    void StartUpdates() { if (updating) return; updating = true; upN = 0; upT0 = GetTickCount(); L("start player updates (clock %s, delay %d ms, %s block, move %d)", g_FoClkValid ? "host" : "local", UpdDelay(), UseHostBlock() ? "host" : "captured", cfg.move); UpdateTick(); }
    void UpdateTick() {
        upN++;
        Mv mv; bool haveMv = false;
        bool navMove = false;
        if (cfg.move != 0 && g_FoBotSh[cfg.userIdx & 31].navOn && g_FoBotSh[cfg.userIdx & 31].alive && g_FoBotSh[cfg.userIdx & 31].valid) {
            // the navigation walks this bot: send where it is now (20 times a second) with its velocity
            const FoBotSh& sh = g_FoBotSh[cfg.userIdx & 31];
            memset(&mv, 0, sizeof(mv));
            mv.code = (uint8_t)sh.code;
            for (int k = 0; k < 3; k++) { mv.pos[k] = sh.tgt[k]; mv.vel[k] = sh.vel[k]; }
            mv.tailBits = 1; mv.tailByte = 27;
            if (cfg.move == 2) { mv.tailBits = 0; mv.tailByte = 0; }
            haveMv = true; placed = true; navMove = sh.navMoving != 0;
        } else if (cfg.move != 0) {
            const FoBotSh& sh = g_FoBotSh[cfg.userIdx & 31];
            // the server object is alive but not on the bot's spawn point (first spawn or respawn: it starts at the server's own spawn point /
            // at 0,0,0) -> send the position right away and every 100 ms until it arrived, then once per 0.5 s as before
            const bool off = sh.alive && (fabsf(sh.pos[0] - cfg.x) > 40.f || fabsf(sh.pos[1] - cfg.y) > 40.f || fabsf(sh.pos[2] - cfg.z) > 40.f);
            const bool send = !placed ? true : off ? (upN % 2 == 0) : (upN % 10 == 0);
            if (send && sh.valid && cfg.place && (placed ? (bool)sh.alive : true)) {   // position is client-authoritative: put the bot on its spawn point; code = the server's expected movement code
                memset(&mv, 0, sizeof(mv));
                mv.code = (uint8_t)sh.code; mv.pos[0] = cfg.x; mv.pos[1] = cfg.y; mv.pos[2] = cfg.z;
                mv.tailBits = 1; mv.tailByte = 27;
                if (cfg.move == 2) { mv.tailBits = 0; mv.tailByte = 0; }
                haveMv = true;
                if (!placed) { placed = true; InterlockedExchange(&inWorld, 1); L("placed at (%.1f, %.1f, %.1f) code=%u", cfg.x, cfg.y, cfg.z, (unsigned)mv.code); }
            }
        }
        // Respawn: the first spawn is requested by m52 (mode byte absent = 0). After a death the engine ignores requests while the player is
        // dying (states 2/3/4), so requests are sent only while the shared state says "dead", every 3 s, 5 attempts per death. Which message
        // brings the bot back is not known yet, so the variants differ per bot: userIdx%4 = 0: mode 1 (player pressed "respawn"),
        // 1: mode 4 (forced), 2: mode 0 (round respawn), 3: world-loaded (engine msg 9) followed by mode 0.
        if (upN > 200 && upN % 120 == 0 && !g_FoBotSh[cfg.userIdx & 31].dead) QueueRespawn(0);
        {
            const FoBotSh& sh = g_FoBotSh[cfg.userIdx & 31];
            if (sh.valid && sh.dead) {
                if (!wasDead) { wasDead = true; deadTries = 0; nextTry = GetTickCount() + 2500; }
                else if ((int)(GetTickCount() - nextTry) >= 0) {
                    if (deadTries < 5) {
                        const int v = cfg.userIdx & 3;
                        const int mode = 1;   // mode 4 (forced spawn) left bots invulnerable
                        L("dead: respawn request #%d (variant %d, mode %d)", deadTries + 1, v, mode);
                        if (v == 3) QueueEng9();
                        // After a death the player is a NEW object on the server, without the animation trackers of a player. The
                        // tracker list (gid 0x7A, subtype 1 = the captured "m7b": trackers 24 and 28 + the main one; GameServer
                        // 0x101792F0 -> 0x10178F90) has to be there BEFORE the object spawns -- that is the order of the first life
                        // (list in the handshake, then the spawn), where the other clients do show the animations. Sent after the
                        // spawn the server takes the list and the animations (checked: [AnimSrv]) but the other clients show nothing.
                        QueueGame("m7b");
                        QueueRespawn(mode);
                        deadTries++; nextTry = GetTickCount() + 3000;
                    } else if (deadTries == 5) { deadTries++; nextTry = GetTickCount() + 20000; }
                    else { deadTries = 0; nextTry = GetTickCount() + 500; }
                }
            } else if (wasDead && sh.valid) { wasDead = false; L("alive again"); }
        }
        {
            const FoBotSh& shb = g_FoBotSh[cfg.userIdx & 31];
            char own[132]; own[0] = 0;
            if (shb.navOn && shb.blkValid) { memcpy(own, shb.blk[shb.blkIdx & 1], 131); own[131] = 0; }   // facing along the way
            const char* blk = own[0] ? own : (navMove && g_FoBotMoveBlock && g_FoHostMoveBlkValid) ? g_FoHostMoveBlk : UseHostBlock() ? g_FoHostBlkBuf[g_FoHostBlkIdx & 1] : kFoIdleBlocks[cfg.block & 7];
            // Coming alive again: send the current animations at once (the tracker list for the new object went out before the respawn
            // request, see there).
            { const bool al = shb.valid && shb.alive; if (al && !wasAlive) { aliveN++; animLoSent = -2; } wasAlive = al; }
            // pose / walk cycle: the animations the bot's brain chose, sent when they change and every 3 s (a respawned object starts blank)
            char ab[220]; const char* anim = nullptr;
            if (g_FoBotAnim && shb.valid && shb.alive && shb.navOn && shb.animLo >= 0) {
                const LONG lo = shb.animLo, up = shb.animUp; const DWORD nowA = GetTickCount();
                if ((lo != animLoSent || up != animUpSent || nowA - animAt > 3000) && FoAnimBits(lo, up, ab)) { anim = ab; animLoSent = lo; animUpSent = up; animAt = nowA; }
            } else animLoSent = -2;
            // weapon: ask the server to put the chosen weapon into the hands until it reports that weapon as the current one
            if (shb.valid && shb.alive && shb.weapWant >= 0 && shb.weapWant != shb.weapCur) {
                const DWORD nowW = GetTickCount();
                if (!weapAt || nowW - weapAt > 1200) { weapAt = nowW | 1; QueueWeapon((uint32_t)shb.weapWant); if (weapLogN++ < 8) L("weapon change request: record %ld (the server has %ld)", (long)shb.weapWant, (long)shb.weapCur); }
            }
            BuildUpdate(TsNow(), blk, haveMv ? &mv : nullptr, anim);
            AttackTick();
        }
        At(50, [this]() { UpdateTick(); });
    }

    // ---- thread
    bool Recv(uint8_t* buf, int cap, int* n) {
        const int r = recv(sock, (char*)buf, cap, 0);
        if (r <= 0) return false;
        *n = r; return true;
    }
    void Run() {
        FoBotTInit();
        t0 = GetTickCount();
        sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sock == INVALID_SOCKET) { L("socket() failed"); InterlockedExchange(&done, 1); return; }
        sockaddr_in a; memset(&a, 0, sizeof(a)); a.sin_family = AF_INET; a.sin_port = htons(27889); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        connect(sock, (sockaddr*)&a, sizeof(a));
        { int rb = 8 << 20; setsockopt(sock, SOL_SOCKET, SO_RCVBUF, (const char*)&rb, sizeof(rb)); }
        uint8_t buf[2048]; int n = 0;
        bool accepted = false;
        while (!stop && !accepted) {
            // 1) wait until the engine server socket answers a query (bots start in the room, before Start Host)
            bool answered = false;
            for (int i = 0; !stop && !answered; i++) {
                { std::vector<uint8_t> q = FoNetQuery((uint8_t)(i % 250 + 1)); send(sock, (const char*)q.data(), (int)q.size(), 0); }
                DWORD to = 700; setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char*)&to, sizeof(to));
                if (Recv(buf, sizeof(buf), &n)) answered = true; else Sleep(300);
            }
            // 2) connection request, resent every 300 ms for 6 s
            const DWORD st = GetTickCount();
            while (!stop && answered && !accepted && GetTickCount() - st < 6000) {
                { std::vector<uint8_t> q = FoNetConnRequest(40000); send(sock, (const char*)q.data(), (int)q.size(), 0); }
                DWORD to = 300; setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char*)&to, sizeof(to));
                if (!Recv(buf, sizeof(buf), &n)) continue;
                FoBR r(buf, (size_t)n);
                if (n >= 5 && r.Read(32) == kFoNetMagic && r.Read(3) == 3 && r.Read(1) == 1) accepted = true;
            }
        }
        if (!accepted) { closesocket(sock); InterlockedExchange(&done, 1); return; }
        L("connected to the host server (%s)", nick);
        t0 = GetTickCount();
        SendHello(); QueueGame("a3");
        DWORD nextHB = GetTickCount();
        DWORD to = 30; setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char*)&to, sizeof(to));
        while (!stop) {
            RunEvents();
            const uint32_t ack = (sess.expect - 1) & 0x1FFF;
            const DWORD now = GetTickCount();
            bool sentAny = false;
            uint32_t echoVal = 0; const uint32_t* echo = nullptr;   // answer the server's ping request in the first frame that goes out now
            if (sess.pingReq) { echoVal = sess.pingTs + (uint32_t)(now - sess.pingAt); echo = &echoVal; }
            for (size_t i = 0; i < pend.size(); i++) {
                FoBotPending& pm = pend[i];
                if (!pm.sent || now - pm.last > 400) {
                    std::vector<uint8_t> pk = FoNetGuaranteed(ack, pm.seq, pm.data, pm.nbits, echo);
                    send(sock, (const char*)pk.data(), (int)pk.size(), 0); pm.last = now; pm.sent = true; sentAny = true;
                    if (echo) { echo = nullptr; sess.pingReq = false; pingEchoN++; }
                }
            }
            if (!sentAny && ((int)(now - nextHB) >= 0 || echo)) {
                std::vector<uint8_t> k = FoNetKeepalive(ack, echo); send(sock, (const char*)k.data(), (int)k.size(), 0);
                if (echo) { echo = nullptr; sess.pingReq = false; pingEchoN++; }
            }
            if (sentAny || (int)(now - nextHB) >= 0) nextHB = now + 250;
            if ((int)(now - nextStat) >= 0) {   // diagnostics: why do bots disappear after 1-2 minutes?
                nextStat = now + 10000;
                L("stats: up %u s, received %u packets, last one %d ms ago, %u guaranteed messages waiting for an ack, next seq %u, ping requests %u / answered %u", (unsigned)((now - t0) / 1000), rxCount, lastRx ? (int)(now - lastRx) : -1, (unsigned)pend.size(), (unsigned)nextSeq, sess.pingReqN, pingEchoN);
            }
            if (!Recv(buf, sizeof(buf), &n)) continue;
            lastRx = GetTickCount(); rxCount++;
            const size_t before = sess.out.size();
            sess.Feed(buf, (size_t)n);
            if (sess.haveAck) {   // drop acknowledged messages (13-bit modular sequence)
                std::vector<FoBotPending> keep;
                for (size_t i = 0; i < pend.size(); i++) if (((sess.hbSeqRx - (pend[i].seq & 0x1FFF)) & 0x1FFF) >= 4096) keep.push_back(pend[i]);
                pend.swap(keep);
            }
            for (size_t i = before; i < sess.out.size(); i++) Handle(sess.out[i]);
            if (sess.out.size() > 4096) { sess.out.erase(sess.out.begin(), sess.out.begin() + (sess.out.size() - 64)); }
        }
        closesocket(sock); sock = INVALID_SOCKET;
        L("stopped");
        InterlockedExchange(&done, 1);
    }
};
static DWORD WINAPI FoBotThreadProc(LPVOID p) { reinterpret_cast<FoBot*>(p)->Run(); return 0; }

// ------------------------------------------------------------------ spawn points per map (extensible: add a FoBotMap)
struct FoBotPoint { float x, z; float floorY; };
struct FoBotMap { const char* nameHas; const FoBotPoint* allies; int nAllies; const FoBotPoint* enemies; int nEnemies; };
static const float kFoStandAboveFloor = 95.1f;   // capsule centre of a standing player above the floor
// TAM_Rooftop: ally deck (host spawn) floor 0; enemy spawn room floor -50 (-62 at z=196.5), enemy corridor row floor -50
static const FoBotPoint kRooftopAllies[] = {
    {3216.f, 4301.5f, 0}, {3555.f, 4246.5f, 0}, {3292.f, 3952.5f, 0}, {3745.f, 3717.5f, 0}, {3572.f, 4048.5f, 0}, {3757.f, 3970.5f, 0},
    {3248.f, 4466.5f, 0}, {3357.f, 4180.5f, 0}, {3444.f, 4489.5f, 0}, {3672.f, 4380.5f, 0}, {3400.f, 3686.5f, 0}, {3192.f, 3802.5f, 0} };
static const FoBotPoint kRooftopEnemies[] = {   // enemy spawn room points first, then midpoints between them (the corridor row z=1296 is NOT the spawn room)
    {10828.f, 596.5f, -50}, {10628.f, 596.5f, -50}, {10428.f, 596.5f, -50}, {10428.f, 396.5f, -50}, {10628.f, 396.5f, -50},
    {10828.f, 396.5f, -50}, {10828.f, 196.5f, -62},
    {10728.f, 596.5f, -50}, {10528.f, 596.5f, -50}, {10728.f, 396.5f, -50}, {10528.f, 396.5f, -50}, {10728.f, 496.5f, -50}, {10528.f, 496.5f, -50} };   // extra seats: midpoints inside the room
static const FoBotMap kFoBotMaps[] = {
    { "Rooftop", kRooftopAllies, (int)(sizeof(kRooftopAllies) / sizeof(kRooftopAllies[0])), kRooftopEnemies, (int)(sizeof(kRooftopEnemies) / sizeof(kRooftopEnemies[0])) },
};
static const FoBotMap* FoBotMapFor(const char* mapName) {
    if (!mapName) return nullptr;
    for (size_t i = 0; i < sizeof(kFoBotMaps) / sizeof(kFoBotMaps[0]); i++) if (strstr(mapName, kFoBotMaps[i].nameHas)) return &kFoBotMaps[i];
    return nullptr;
}

// ------------------------------------------------------------------ roster
// userIdx 2..kFoRosterMax. side = room side (1 ATC / 2 TF). state: 0 free, 1 planned (room), 2 live (engine client), 3 leaving.
static const int kFoRosterMax = 20;
struct FoRosterSlot { int state; int side; FoBot* bot; DWORD leaveAt; int recycle; };
static FoRosterSlot g_FoRoster[kFoRosterMax + 1];
static bool g_FoBotTag = true;              // bots.ini "tag=0": no "[BOT] " in front of the bot names
static bool g_FoNoHud = false;              // command line "+nohud 1": no HUD, no first-person weapon / hands (fo_bot.inc FoNoHudTick)
// Launch parameters on the game's command line: "+bots 0|1" (default 1; 0 = no bots join) and "+nohud 0|1" (default 0). -1 = not given.
static int FoCmdLineInt(const char* name) {
    const char* cl = GetCommandLineA(); if (!cl) return -1;
    const size_t n = strlen(name);
    for (const char* p = cl; *p; p++) {
        if (*p != '+' && *p != '-') continue;
        if (_strnicmp(p + 1, name, n) != 0) continue;
        const char* q = p + 1 + n;
        if (*q != ' ' && *q != '\t' && *q != '=') continue;
        while (*q == ' ' || *q == '\t' || *q == '=' || *q == '"') q++;
        if (*q >= '0' && *q <= '9') return atoi(q);
    }
    return -1;
}
static bool g_FoBotNames = true;            // bots.ini "names=0": FoBotVnn instead of first names
static int  g_FoBotSpawnHideMs = 3000;      // bots.ini "spawnHide=ms": a bot stays invisible for this long after its first spawn in a match (0 = off)
static int  g_FoRosterPerTeam = 8;          // seats per side; bots.ini "perTeam=N"
static int  g_FoBotRespawnDelayMs = 6000;   // bots.ini "respawnDelay=ms": a dead (state 2) bot waits this long before the game's respawn code runs
static bool g_FoBotDirectRespawn = true;    // bots.ini "directRespawn=0": no server-side ClientRespawn call for dead bots
static int  g_FoBotRecycleMs = 25000;        // bots.ini "recycleMs=N": a dead bot (object gone) leaves and joins again after N ms
static int  g_FoBotClassVariant = -1;       // bots.ini "classVariant=N" (0..3) forces one class test variant for all bots
static bool g_FoBotRecycle = false;         // bots.ini "recycle=1": last-resort fallback, dead bots leave + re-join (off: respawn in the match)
static bool g_FoBotClassesIni = true;       // bots.ini "classes=0": bots copy the host loadout (fo_botclass.inc)
static int  g_FoCmdBots = -1;               // "+bots N" from the command line (-1 = not given)
static bool g_FoRosterEnabled = true;       // bots.ini "enabled=0" switches the bots off
static int  g_FoRosterHostSide = 1;
static bool g_FoRosterCfgLoaded = false;
static void FoRosterLoadCfg() {
    if (g_FoRosterCfgLoaded) return; g_FoRosterCfgLoaded = true;
    FILE* f = nullptr;
    {   // the command line wins over bots.ini
        const int cb = FoCmdLineInt("bots");
        if (cb >= 0) Log("[Roster] command line: +bots %d", cb);
        g_FoCmdBots = cb;
    }
    if (fopen_s(&f, "C:\\fearonline\\bots.ini", "rb") != 0 || !f) { if (g_FoCmdBots >= 0) g_FoRosterEnabled = (g_FoCmdBots != 0); return; }
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        int v = 0;
        if (sscanf_s(line, "perTeam=%d", &v) == 1 && v >= 0 && v <= 9) g_FoRosterPerTeam = v;
        if (sscanf_s(line, "enabled=%d", &v) == 1) g_FoRosterEnabled = (v != 0);
        if (sscanf_s(line, "classes=%d", &v) == 1) g_FoBotClassesIni = (v != 0);
        if (sscanf_s(line, "classVariant=%d", &v) == 1) g_FoBotClassVariant = (v >= 0 && v <= 3) ? v : -1;
        if (sscanf_s(line, "recycle=%d", &v) == 1) g_FoBotRecycle = (v != 0);
        if (sscanf_s(line, "updDelay=%d", &v) == 1 && v >= 0 && v <= 10000) g_FoBotUpdDelay = v;
        if (sscanf_s(line, "hostBlock=%d", &v) == 1) g_FoBotHostBlock = (v == 0 || v == 1) ? v : -1;
        if (sscanf_s(line, "directRespawn=%d", &v) == 1) g_FoBotDirectRespawn = (v != 0);
        if (sscanf_s(line, "respawnDelay=%d", &v) == 1) g_FoBotRespawnDelayMs = v;
        if (sscanf_s(line, "names=%d", &v) == 1) g_FoBotNames = (v != 0);
        if (sscanf_s(line, "nav=%d", &v) == 1) g_FoNavEnabled = (v != 0);
        if (sscanf_s(line, "moveSpeed=%d", &v) == 1 && v >= 20 && v <= 2000) g_FoNavSpeed = (float)v;
        if (sscanf_s(line, "navBudget=%d", &v) == 1 && v >= 1 && v <= 30) g_FoNavBudgetMs = v;
        if (sscanf_s(line, "moveBlock=%d", &v) == 1) g_FoBotMoveBlock = (v != 0);
        if (sscanf_s(line, "facing=%d", &v) == 1) g_FoNavFacing = (v != 0);
        if (sscanf_s(line, "anim=%d", &v) == 1) g_FoBotAnim = (v != 0);
        if (sscanf_s(line, "ai=%d", &v) == 1) g_FoAiEnabled = (v != 0);
        if (sscanf_s(line, "attack=%d", &v) == 1) g_FoBotAttack = (v != 0);
        if (sscanf_s(line, "skill=%d", &v) == 1) g_FoBotSkill = (v < 0) ? 0 : (v > 100) ? 100 : v;
        if (sscanf_s(line, "tag=%d", &v) == 1) g_FoBotTag = (v != 0);
        if (sscanf_s(line, "spawnHide=%d", &v) == 1 && v >= 0 && v <= 30000) g_FoBotSpawnHideMs = v;
        if (sscanf_s(line, "recycleMs=%d", &v) == 1 && v >= 1000 && v <= 120000) g_FoBotRecycleMs = v;
    }
    fclose(f);
    if (g_FoCmdBots >= 0) g_FoRosterEnabled = (g_FoCmdBots != 0);
}
static int FoRosterCount(int side) { int c = 0; for (int u = 2; u <= kFoRosterMax; u++) if ((g_FoRoster[u].state == 1 || g_FoRoster[u].state == 2) && g_FoRoster[u].side == side) c++; return c; }
static bool FoRosterBotIsAlly(int ui) { return g_FoRoster[ui].side == g_FoRosterHostSide; }
// Fill / trim both sides: seats = perTeam - humans (the host = 1 human on its side). Returns true if anything changed.
static bool FoRosterReconcile(int hostSide) {
    FoRosterLoadCfg();
    if (hostSide != 1 && hostSide != 2) hostSide = 1;
    g_FoRosterHostSide = hostSide;
    bool changed = false;
    for (int side = 1; side <= 2; side++) {
        const int want = g_FoRosterEnabled ? ((g_FoRosterPerTeam - (side == hostSide ? 1 : 0)) > 0 ? (g_FoRosterPerTeam - (side == hostSide ? 1 : 0)) : 0) : 0;
        int have = FoRosterCount(side);
        while (have > want) {   // a human took the seat: the newest bot of this side leaves
            int pick = 0; for (int u = kFoRosterMax; u >= 2; u--) if ((g_FoRoster[u].state == 1 || g_FoRoster[u].state == 2) && g_FoRoster[u].side == side) { pick = u; break; }
            if (!pick) break;
            if (g_FoRoster[pick].state == 2) { g_FoRoster[pick].state = 3; g_FoRoster[pick].leaveAt = GetTickCount(); if (g_FoRoster[pick].bot) InterlockedExchange(&g_FoRoster[pick].bot->stop, 1); }
            else g_FoRoster[pick].state = 0;
            have--; changed = true; Log("[Roster] bot userIdx=%d leaves side %d (seat taken)", pick, side);
        }
        while (have < want) {   // empty seat: the lowest free userIdx joins
            int pick = 0; for (int u = 2; u <= kFoRosterMax; u++) if (g_FoRoster[u].state == 0) { pick = u; break; }
            if (!pick) break;
            g_FoRoster[pick].state = 1; g_FoRoster[pick].side = side; g_FoRoster[pick].bot = nullptr;
            have++; changed = true; Log("[Roster] bot userIdx=%d joins side %d", pick, side);
        }
    }
    return changed;
}
static void FoRosterClearPlanned() { for (int u = 2; u <= kFoRosterMax; u++) if (g_FoRoster[u].state == 1) g_FoRoster[u].state = 0; }
static int FoRosterLiveCount() { int c = 0; for (int u = 2; u <= kFoRosterMax; u++) if (g_FoRoster[u].state == 2 || g_FoRoster[u].state == 3) c++; return c; }
// Bot names (like the bot names of Counter-Strike): a first name that fits the gender of the bot's character skin, unique in the room,
// at most 8 characters (the captured profile message has an 8-character name field). bots.ini "names=0" -> the old FoBotVnn.
static const char* FoBotCharName(int ui, int side);   // fo_botclass.inc
static int FoBotCharGender(const char* ch);           // fo_botclass.inc: 0 male, 1 female, 2 unknown
static const char* const kFoNamesM[] = { "Viktor", "Marcus", "Derek", "Hank", "Boris", "Kyle", "Gunther", "Ivan", "Rocco", "Stan", "Wade", "Felix",
                                         "Dmitri", "Brock", "Cole", "Niko", "Otto", "Yuri", "Zane", "Hugo", "Grant", "Lars" };
static const char* const kFoNamesF[] = { "Nadia", "Vera", "Ilsa", "Mira", "Tasha", "Jade", "Rhea", "Kira", "Lena", "Zoe", "Dana", "Ingrid",
                                         "Petra", "Olga", "Freya", "Nina", "Tess", "Yara" };
static const char* const kFoNamesN[] = { "Raven", "Ash", "Sage", "Onyx", "Echo", "Storm" };
static char g_FoBotNickOf[40][16]; static int g_FoBotNickSide[40];
static const char* FoBotNick(int ui) {
    static char fallback[16];
    if (ui < 0 || ui >= 40 || ui > kFoRosterMax) { _snprintf_s(fallback, sizeof(fallback), _TRUNCATE, "Bot%02d", ui); return fallback; }
    const int side = g_FoRoster[ui].side;
    if (!g_FoBotNames) { _snprintf_s(g_FoBotNickOf[ui], 16, _TRUNCATE, "FoBotV%02d", ui - 1); return g_FoBotNickOf[ui]; }
    if (g_FoBotNickOf[ui][0] && g_FoBotNickSide[ui] == side) return g_FoBotNickOf[ui];   // keep the name while the bot keeps its side (= its skin)
    const int g = FoBotCharGender(FoBotCharName(ui, side));
    const char* const* pool = (g == 1) ? kFoNamesF : (g == 0) ? kFoNamesM : kFoNamesN;
    const int n = (g == 1) ? (int)(sizeof(kFoNamesF) / sizeof(kFoNamesF[0])) : (g == 0) ? (int)(sizeof(kFoNamesM) / sizeof(kFoNamesM[0])) : (int)(sizeof(kFoNamesN) / sizeof(kFoNamesN[0]));
    g_FoBotNickOf[ui][0] = 0;
    for (int k = 0; k < n; k++) {
        const char* cand = pool[(ui * 5 + k) % n]; bool used = false;
        for (int u = 0; u < 40 && !used; u++) { const char* o2 = g_FoBotNickOf[u]; if (strncmp(o2, "[BOT] ", 6) == 0) o2 += 6; if (u != ui && strcmp(o2, cand) == 0) used = true; }
        if (!used) { strcpy_s(g_FoBotNickOf[ui], 16, cand); break; }
    }
    if (!g_FoBotNickOf[ui][0]) _snprintf_s(g_FoBotNickOf[ui], 16, _TRUNCATE, "Bot%02d", ui - 1);
    g_FoBotNickSide[ui] = side;
    if (g_FoBotTag) { char t[16]; _snprintf_s(t, sizeof(t), _TRUNCATE, "[BOT] %s", g_FoBotNickOf[ui]); strcpy_s(g_FoBotNickOf[ui], 16, t); }   // 6 + up to 8 characters
    return g_FoBotNickOf[ui];
}
static void FoRosterNick(int ui, wchar_t* out16) { const char* s = FoBotNick(ui); int i = 0; for (; i < 15 && s[i]; i++) out16[i] = (wchar_t)(unsigned char)s[i]; out16[i] = L'\0'; }
