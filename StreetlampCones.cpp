// ============================================================================
//  StreetlampCones v3  -  GTA San Andreas 1.0 US  (ASI plugin, no Plugin-SDK)
//
//  Draws a soft, additive light cone under every streetlamp at night.
//  Colour comes from the lamp's own 2dfx light effect (white vs yellow).
//
//  Why v3: v2 read CRenderer's visible-entity list inside the post-RenderEffects
//  hook and always found it EMPTY (log: visibleEntities=0).  v3 scans the
//  building + object pools instead, so it does not depend on that list.
//
//  Build (MinGW-w64, 32-bit):
//    i686-w64-mingw32-g++ -O2 -shared -static -static-libgcc -static-libstdc++
//        -o StreetlampCones.asi StreetlampCones.cpp -Wl,--kill-at
// ============================================================================
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>
#include <map>
#include <set>
#include <algorithm>

// ----------------------------------------------------------------------------
//  Game addresses (GTA SA 1.0 US).  Items marked [V] were read out of the old
//  v2 plugin's own binary, so they are known-good for this game.
// ----------------------------------------------------------------------------
static const uintptr_t ADDR_HOOK_CALL      = 0x53E222; // [V] call site, after RenderEffects
static const uintptr_t ADDR_ENGINE_INST    = 0xC97B24; // [V] RwEngineInstance
static const uintptr_t ADDR_Im3DTransform  = 0x7EF450; // [V]
static const uintptr_t ADDR_Im3DRenderIdx  = 0x7EF550; // [V]
static const uintptr_t ADDR_Im3DEnd        = 0x7EF520; // [V]
static const uintptr_t ADDR_Get2dEffect    = 0x4C4C70; // [V] CBaseModelInfo::Get2dEffect (thiscall)
static const uintptr_t ADDR_FindGroundZ    = 0x569660; // [V] CWorld::FindGroundZForCoord(x,y)
static const uintptr_t ADDR_TheCamera      = 0xB6F028; // [V]
static const uintptr_t ADDR_ClockHours     = 0xB70153; // [V]
static const uintptr_t ADDR_ClockMinutes   = 0xB70152; // [V]
static const uintptr_t ADDR_CurrArea       = 0xB72914; // [V] CGame::currArea
static const uintptr_t ADDR_MenuMgr        = 0xBA6748; // [V] FrontEndMenuManager (+0x5C = menu active)
static const uintptr_t ADDR_Rain           = 0xC81324; // [V] CWeather::Rain
static const uintptr_t ADDR_Fog            = 0xC81300; // [V] CWeather::Foggyness
static const uintptr_t ADDR_ModelInfoPtrs  = 0xA9B0C8; // CModelInfo::ms_modelInfoPtrs
static const uintptr_t ADDR_BuildingPool   = 0xB74498; // CPools::ms_pBuildingPool
static const uintptr_t ADDR_ObjectPool     = 0xB7449C; // CPools::ms_pObjectPool

static const int MAX_MODELS = 20000;

// ----------------------------------------------------------------------------
//  Logging
// ----------------------------------------------------------------------------
static FILE* g_log = nullptr;
static void Log(const char* fmt, ...)
{
    if (!g_log) return;
    va_list ap; va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

// ----------------------------------------------------------------------------
//  Config
// ----------------------------------------------------------------------------
struct Profile { bool en = true; float br = 1.5f, op = 0.8f, len = 1.0f, rad = 1.0f; };
struct Config {
    bool  enabled = true;
    int   maxLamps = 40;
    Profile prof[2];                     // 0 = white, 1 = yellow
    float beamLen = 9.0f, coneRadius = 4.5f, edgeSoft = 0.6f, pool = 0.8f, maxSat = 0.85f;
    float whiteMaxSat = 0.20f; int yellowHueMin = 15, yellowHueMax = 70;
    int   coolHueMin = 170, coolHueMax = 260; float coolMaxSat = 0.45f;
    int   minLight = 40; int unknownColor = 0; /*0 skip 1 white 2 yellow*/ bool rejectSignals = true;
    float renderDist = 140.0f, fadeStartPct = 65.0f;
    float nightThreshold = 0.25f; float duskS = 19, duskE = 21, dawnS = 5, dawnE = 7;
    bool  filterHeight = true; float minLampH = 3.0f, topTol = 1.6f;
    std::set<int> exclude;
    float fogRed = 0.5f, rainBoost = 0.25f;
    bool  log = true, forceNight = false, logModels = true;
};
static Config C;
static std::map<std::string, std::string> g_ini;

static std::string Trim(const std::string& s)
{
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
static std::string Lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }

static bool LoadIni(const std::string& path)
{
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return false;
    char line[1024]; std::string sec;
    while (fgets(line, sizeof line, f)) {
        std::string s = line;
        size_t sc = s.find(';'); if (sc != std::string::npos) s = s.substr(0, sc);   // inline comments
        s = Trim(s);
        if (s.empty()) continue;
        if (s[0] == '[') { size_t e = s.find(']'); if (e != std::string::npos) sec = Lower(Trim(s.substr(1, e - 1))); continue; }
        size_t eq = s.find('='); if (eq == std::string::npos) continue;
        g_ini[sec + "." + Lower(Trim(s.substr(0, eq)))] = Trim(s.substr(eq + 1));
    }
    fclose(f);
    return true;
}
static float  GF(const char* sec, const char* key, float d) { auto it = g_ini.find(Lower(sec) + "." + Lower(key)); return it == g_ini.end() || it->second.empty() ? d : (float)atof(it->second.c_str()); }
static int    GI(const char* sec, const char* key, int d)   { auto it = g_ini.find(Lower(sec) + "." + Lower(key)); return it == g_ini.end() || it->second.empty() ? d : atoi(it->second.c_str()); }
static std::string GS(const char* sec, const char* key, const char* d) { auto it = g_ini.find(Lower(sec) + "." + Lower(key)); return it == g_ini.end() ? d : it->second; }
static float Clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }

static void ReadProfile(const char* sec, Profile& p)
{
    p.en  = GI(sec, "Enabled", 1) != 0;
    p.br  = Clampf(GF(sec, "Brightness", 1.5f), 0, 10);
    p.op  = Clampf(GF(sec, "Opacity", 0.8f), 0, 1);
    p.len = Clampf(GF(sec, "BeamLength", 1.0f), 0.1f, 10);
    p.rad = Clampf(GF(sec, "BeamRadius", 1.0f), 0.1f, 10);
}

static void ReadConfig()
{
    C.enabled  = GI("General", "Enabled", 1) != 0;
    C.maxLamps = std::max(1, std::min(200, GI("General", "MaxLamps", 40)));
    ReadProfile("WhiteLights", C.prof[0]);
    ReadProfile("YellowLights", C.prof[1]);
    C.beamLen    = Clampf(GF("Beam", "BeamLength", 9.0f), 1, 60);
    C.coneRadius = Clampf(GF("Beam", "ConeRadius", 4.5f), 0.2f, 30);
    C.edgeSoft   = Clampf(GF("Beam", "EdgeSoftness", 0.6f), 0, 1);
    C.pool       = Clampf(GF("Beam", "PoolIntensity", 0.8f), 0, 1);
    C.maxSat     = Clampf(GF("Beam", "MaxColorSaturation", 0.85f), 0, 1);
    C.whiteMaxSat = GF("Detection", "WhiteMaxSaturation", 0.20f);
    C.yellowHueMin = GI("Detection", "YellowHueMin", 15);  C.yellowHueMax = GI("Detection", "YellowHueMax", 70);
    C.coolHueMin = GI("Detection", "CoolHueMin", 170);     C.coolHueMax = GI("Detection", "CoolHueMax", 260);
    C.coolMaxSat = GF("Detection", "CoolWhiteMaxSaturation", 0.45f);
    C.minLight = GI("Detection", "MinLightLevel", 40);
    std::string u = Lower(GS("Detection", "UnknownColor", "Skip"));
    C.unknownColor = u == "white" ? 1 : (u == "yellow" ? 2 : 0);
    C.rejectSignals = GI("Detection", "RejectTrafficSignals", 1) != 0;
    C.renderDist = Clampf(GF("Distance", "RenderDistance", 140), 20, 400);
    C.fadeStartPct = Clampf(GF("Distance", "FadeStartPercent", 65), 0, 99);
    C.nightThreshold = Clampf(GF("Night", "ActivationThreshold", 0.25f), 0, 1);
    C.duskS = GF("Night", "DuskStartHour", 19); C.duskE = GF("Night", "DuskEndHour", 21);
    C.dawnS = GF("Night", "DawnStartHour", 5);  C.dawnE = GF("Night", "DawnEndHour", 7);
    C.filterHeight = GI("Lamps", "FilterByHeight", 1) != 0;
    C.minLampH = GF("Lamps", "MinLampHeight", 3.0f); C.topTol = GF("Lamps", "TopTolerance", 1.6f);
    std::string ex = GS("Lamps", "ExcludeModels", "");
    for (size_t p = 0; p < ex.size();) { size_t q = ex.find(',', p); if (q == std::string::npos) q = ex.size(); int id = atoi(Trim(ex.substr(p, q - p)).c_str()); if (id > 0) C.exclude.insert(id); p = q + 1; }
    C.fogRed = Clampf(GF("Weather", "FogReduction", 0.5f), 0, 1);
    C.rainBoost = Clampf(GF("Weather", "RainBoost", 0.25f), 0, 2);
    C.log = GI("Debug", "Log", 1) != 0;
    C.forceNight = GI("Debug", "ForceNight", 0) != 0;
    C.logModels = GI("Debug", "LogModels", 1) != 0;
}

// ----------------------------------------------------------------------------
//  Game helpers
// ----------------------------------------------------------------------------
template<class T> static inline T Rd(uintptr_t a) { return *(T*)a; }
static inline bool Readable(const void* p, size_t n) { return p && !IsBadReadPtr(p, n); }

typedef void* (__cdecl* Im3DTransformFn)(void*, uint32_t, void*, uint32_t);
typedef int   (__cdecl* Im3DRenderIdxFn)(int, void*, int);
typedef int   (__cdecl* Im3DEndFn)(void);
typedef int   (__cdecl* RsStdFn)(int, void*);
typedef float (__cdecl* FindGroundZFn)(float, float);
typedef void* (__attribute__((thiscall)) * Get2dFn)(void*, int);

static void RsSet(int state, uintptr_t value)
{
    char* eng = Rd<char*>(ADDR_ENGINE_INST);
    ((RsStdFn)Rd<void*>((uintptr_t)eng + 0x20))(state, (void*)value);
}
static uintptr_t RsGet(int state)
{
    char* eng = Rd<char*>(ADDR_ENGINE_INST);
    uintptr_t v = 0;
    ((RsStdFn)Rd<void*>((uintptr_t)eng + 0x24))(state, &v);
    return v;
}

// RenderWare render-state ids / values
enum { RS_TEXRASTER = 1, RS_ZTEST = 6, RS_ZWRITE = 8, RS_SRCBLEND = 10, RS_DESTBLEND = 11,
       RS_VERTEXALPHA = 12, RS_FOG = 14, RS_CULL = 20 };
enum { BLEND_ONE = 2, BLEND_SRCALPHA = 5, BLEND_INVSRCALPHA = 6 };

// ----------------------------------------------------------------------------
//  Per-model lamp cache (filled lazily from the model's own 2dfx light effects)
// ----------------------------------------------------------------------------
struct LampLight { float x, y, z; uint8_t r, g, b; uint8_t prof; };
struct ModelEntry { uint8_t state = 0; /*0 unknown, 1 not a lamp, 2 lamp*/ uint8_t n = 0; DWORD retry = 0; LampLight l[6]; };
static ModelEntry g_models[MAX_MODELS];
static int g_logModelLines = 0;

static void RgbToHsv(float r, float g, float b, float& h, float& s, float& v)
{
    float mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b)), d = mx - mn;
    v = mx; s = mx > 0 ? d / mx : 0; h = 0;
    if (d > 0) {
        if (mx == r) h = 60.0f * fmodf((g - b) / d, 6.0f);
        else if (mx == g) h = 60.0f * ((b - r) / d + 2);
        else h = 60.0f * ((r - g) / d + 4);
        if (h < 0) h += 360;
    }
}

static void Classify(int id)
{
    ModelEntry& me = g_models[id];
    char* mi = Rd<char*>(ADDR_ModelInfoPtrs + id * 4);
    if (!mi || !Readable(mi, 0x20)) { me.state = 1; return; }
    uint8_t cnt = Rd<uint8_t>((uintptr_t)mi + 0xD);
    void* rw = Rd<void*>((uintptr_t)mi + 0x1C);
    if (cnt == 0) {                                  // 2dfx only exists once the DFF is loaded
        if (rw) me.state = 1; else me.retry = GetTickCount() + 2000;
        return;
    }
    if (cnt > 40) { me.state = 1; if (C.logModels) Log("model %d: implausible 2dfx count %d -> ignored", id, cnt); return; }

    struct L { float x, y, z; int r, g, b; };
    std::vector<L> all; bool signal = false; float topZ = -1e9f;
    Get2dFn get2d = (Get2dFn)ADDR_Get2dEffect;
    for (int i = 0; i < cnt; ++i) {
        char* e = (char*)get2d(mi, i);
        if (!e || !Readable(e, 0x20)) continue;
        if (Rd<uint8_t>((uintptr_t)e + 0xC) != 0) continue;           // type 0 = light
        L l; l.x = Rd<float>((uintptr_t)e); l.y = Rd<float>((uintptr_t)e + 4); l.z = Rd<float>((uintptr_t)e + 8);
        l.r = Rd<uint8_t>((uintptr_t)e + 0x10); l.g = Rd<uint8_t>((uintptr_t)e + 0x11); l.b = Rd<uint8_t>((uintptr_t)e + 0x12);
        if (!std::isfinite(l.x) || !std::isfinite(l.y) || !std::isfinite(l.z)) continue;
        if (l.r > 150 && l.g < 90 && l.b < 90) signal = true;          // strong red
        if (l.g > 150 && l.r < 90)              signal = true;          // strong green
        topZ = std::max(topZ, l.z);
        all.push_back(l);
    }
    if (all.empty()) { me.state = 1; return; }
    if (C.rejectSignals && signal) { me.state = 1; if (C.logModels && g_logModelLines++ < 80) Log("model %d: skip: traffic-signal model", id); return; }

    me.n = 0;
    for (auto& l : all) {
        if (me.n >= 6) break;
        const char* why = nullptr; int prof = -1;
        float h, s, v; RgbToHsv(l.r / 255.f, l.g / 255.f, l.b / 255.f, h, s, v);
        if (std::max(l.r, std::max(l.g, l.b)) < C.minLight) why = "light colour too dark";
        else if (C.filterHeight && l.z < C.minLampH) why = "light too low";
        else if (C.filterHeight && l.z < topZ - C.topTol) why = "not near top of model";
        else if (s <= C.whiteMaxSat) prof = 0;
        else if (h >= C.yellowHueMin && h <= C.yellowHueMax) prof = 1;
        else if (h >= C.coolHueMin && h <= C.coolHueMax && s <= C.coolMaxSat) prof = 0;
        else if (C.unknownColor == 1) prof = 0;
        else if (C.unknownColor == 2) prof = 1;
        else why = "colour is neither white nor yellow";
        if (C.logModels && g_logModelLines++ < 80)
            Log("  model %d light: z=%.2f topZ=%.2f rgb=(%d,%d,%d) sat=%.2f hue=%.0f -> %s", id, l.z, topZ, l.r, l.g, l.b, s, h, why ? why : (prof == 0 ? "WHITE" : "YELLOW"));
        if (prof < 0) continue;
        LampLight& o = me.l[me.n++];
        o.x = l.x; o.y = l.y; o.z = l.z; o.prof = (uint8_t)prof;
        // cap saturation, keep hue (so beams never look neon)
        float mx = (float)std::max(l.r, std::max(l.g, l.b));
        float k = (s > C.maxSat && s > 0) ? C.maxSat / s : 1.0f;
        o.r = (uint8_t)Clampf(mx - (mx - l.r) * k, 0, 255);
        o.g = (uint8_t)Clampf(mx - (mx - l.g) * k, 0, 255);
        o.b = (uint8_t)Clampf(mx - (mx - l.b) * k, 0, 255);
    }
    me.state = me.n ? 2 : 1;
    if (C.logModels && me.state == 2 && g_logModelLines < 90) Log("model %d: LAMP with %d beam(s)", id, me.n);
}

// ----------------------------------------------------------------------------
//  Cone mesh
// ----------------------------------------------------------------------------
#pragma pack(push, 1)
struct Im3DVtx { float x, y, z, nx, ny, nz; uint32_t col; float u, v; };
#pragma pack(pop)

struct Cand { float x, y, z; uint8_t r, g, b, prof; float dist; };

static const int SEG = 12, RINGS = 4, SHELLS = 2;
static Im3DVtx  g_v[SHELLS * RINGS * SEG + 1 + SEG];
static uint16_t g_i[(SHELLS * (RINGS - 1) * SEG + SEG) * 6];

static uint32_t Col(uint8_t r, uint8_t g, uint8_t b, float a)
{
    uint32_t A = (uint32_t)(Clampf(a, 0, 1) * 255.0f + 0.5f);
    return (A << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}

static void DrawCone(const Cand& c, float A)
{
    const Profile& P = C.prof[c.prof];
    float L = C.beamLen * P.len;
    float R = C.coneRadius * P.rad;

    // shorten the beam so it ends on the ground under the lamp
    float gz = ((FindGroundZFn)ADDR_FindGroundZ)(c.x, c.y);
    float drop = c.z - gz;
    if (std::isfinite(drop) && drop > 1.5f && drop < L) { R *= (drop / L); L = drop - 0.03f; }

    static const float ringT[RINGS]  = { 0.0f, 0.30f, 0.65f, 1.0f };
    static const float shellS[SHELLS] = { 1.0f, 0.55f };
    static const float shellW[SHELLS] = { 0.55f, 1.0f };
    float fallPow = 1.0f + 2.0f * C.edgeSoft;

    int nv = 0, ni = 0;
    for (int s = 0; s < SHELLS; ++s) {
        for (int r = 0; r < RINGS; ++r) {
            float t = ringT[r];
            float rad = R * shellS[s] * (0.05f + 0.95f * t);
            float a = A * shellW[s] * powf(1.0f - t, fallPow);
            uint32_t col = Col(c.r, c.g, c.b, a);
            for (int j = 0; j < SEG; ++j) {
                float ang = 6.2831853f * j / SEG;
                Im3DVtx& v = g_v[nv++];
                v.x = c.x + cosf(ang) * rad; v.y = c.y + sinf(ang) * rad; v.z = c.z - 0.12f - L * t;
                v.nx = v.ny = v.nz = 0; v.col = col; v.u = v.v = 0;
            }
        }
        int base = s * RINGS * SEG;
        for (int r = 0; r < RINGS - 1; ++r)
            for (int j = 0; j < SEG; ++j) {
                int j2 = (j + 1) % SEG;
                uint16_t a0 = (uint16_t)(base + r * SEG + j),  a1 = (uint16_t)(base + r * SEG + j2);
                uint16_t b0 = (uint16_t)(base + (r + 1) * SEG + j), b1 = (uint16_t)(base + (r + 1) * SEG + j2);
                g_i[ni++] = a0; g_i[ni++] = a1; g_i[ni++] = b1;
                g_i[ni++] = a0; g_i[ni++] = b1; g_i[ni++] = b0;
            }
    }
    if (C.pool > 0.01f) {                                  // soft light pool on the ground
        int centre = nv;
        Im3DVtx& cv = g_v[nv++];
        cv.x = c.x; cv.y = c.y; cv.z = c.z - L + 0.03f; cv.nx = cv.ny = cv.nz = 0; cv.col = Col(c.r, c.g, c.b, A * C.pool * 0.9f); cv.u = cv.v = 0;
        uint32_t edge = Col(c.r, c.g, c.b, 0);
        for (int j = 0; j < SEG; ++j) {
            float ang = 6.2831853f * j / SEG;
            Im3DVtx& v = g_v[nv++];
            v.x = c.x + cosf(ang) * R; v.y = c.y + sinf(ang) * R; v.z = c.z - L + 0.03f;
            v.nx = v.ny = v.nz = 0; v.col = edge; v.u = v.v = 0;
        }
        for (int j = 0; j < SEG; ++j) {
            g_i[ni++] = (uint16_t)centre; g_i[ni++] = (uint16_t)(centre + 1 + j); g_i[ni++] = (uint16_t)(centre + 1 + (j + 1) % SEG);
        }
    }
    void* buf = ((Im3DTransformFn)ADDR_Im3DTransform)(g_v, nv, nullptr, 0x3001 /*UV|XYZ|RGBA*/);
    if (!buf) return;
    ((Im3DRenderIdxFn)ADDR_Im3DRenderIdx)(3 /*TRILIST*/, g_i, ni);
    ((Im3DEndFn)ADDR_Im3DEnd)();
}

// ----------------------------------------------------------------------------
//  Per-frame work
// ----------------------------------------------------------------------------
static bool   g_dead = false;
static DWORD  g_lastStat = 0, g_firstFrameLogged = 0;
static int    g_frames = 0, g_statCands = 0, g_statDrawn = 0, g_statLampEnt = 0, g_statScanned = 0, g_statValid = 0;
static float  g_nightSeen = 0;
static const char* g_state = "init";

static float NightFactor(float h)
{
    if (h >= C.duskE || h < C.dawnS) return 1.0f;
    if (h >= C.duskS) return (h - C.duskS) / std::max(0.01f, C.duskE - C.duskS);
    if (h >= C.dawnE) return 0.0f;
    return (C.dawnE - h) / std::max(0.01f, C.dawnE - C.dawnS);
}

static bool EntityPos(char* ent, float& x, float& y, float& z, float** matOut)
{
    float* m = Rd<float*>((uintptr_t)ent + 0x14);
    if (m) {
        if (!Readable(m, 0x34)) return false;
        x = m[12]; y = m[13]; z = m[14]; *matOut = m;
    } else { x = Rd<float>((uintptr_t)ent + 4); y = Rd<float>((uintptr_t)ent + 8); z = Rd<float>((uintptr_t)ent + 12); *matOut = nullptr; }
    return std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
}

struct Scan { float cx, cy, cz, fx, fy; float R2; int classified; std::vector<Cand>* out; };

static void ScanPool(uintptr_t poolAddr, int elemSize, int wantType, Scan& S)
{
    char* pool = Rd<char*>(poolAddr);
    if (!Readable(pool, 0x10)) return;
    char* objs = Rd<char*>((uintptr_t)pool);
    uint8_t* map = Rd<uint8_t*>((uintptr_t)pool + 4);
    int n = Rd<int>((uintptr_t)pool + 8);
    if (!objs || !map || n <= 0 || n > 60000) return;
    if (IsBadReadPtr(map, n) || IsBadReadPtr(objs, (size_t)n * elemSize)) return;

    for (int i = 0; i < n; ++i) {
        if (map[i] & 0x80) continue;
        char* ent = objs + (size_t)i * elemSize;
        ++g_statScanned;
        if ((Rd<uint8_t>((uintptr_t)ent + 0x36) & 7) != wantType) continue;
        uint16_t id = Rd<uint16_t>((uintptr_t)ent + 0x22);
        if (id >= MAX_MODELS) continue;
        ++g_statValid;
        ModelEntry& me = g_models[id];
        if (me.state == 1) continue;
        float x, y, z; float* m;
        if (!EntityPos(ent, x, y, z, &m)) continue;
        float dx = x - S.cx, dy = y - S.cy, dz = z - S.cz;
        float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > S.R2) continue;
        if (me.state == 0) {
            if (S.classified >= 24 || GetTickCount() < me.retry) continue;
            ++S.classified; Classify(id);
            if (me.state != 2) continue;
        }
        if (m && m[10] < 0.85f) continue;                      // knocked-over lamp
        float d = sqrtf(d2);
        if (d > 12.0f && (dx * S.fx + dy * S.fy) < -0.2f * d) continue;   // behind camera
        ++g_statLampEnt;
        for (int k = 0; k < me.n; ++k) {
            const LampLight& L = me.l[k];
            if (!C.prof[L.prof].en) continue;
            Cand c; c.r = L.r; c.g = L.g; c.b = L.b; c.prof = L.prof; c.dist = d;
            if (m) { c.x = m[12] + m[0] * L.x + m[4] * L.y + m[8] * L.z; c.y = m[13] + m[1] * L.x + m[5] * L.y + m[9] * L.z; c.z = m[14] + m[2] * L.x + m[6] * L.y + m[10] * L.z; }
            else {
                float hd = Rd<float>((uintptr_t)ent + 0x10), cs = cosf(hd), sn = sinf(hd);
                c.x = x + L.x * cs - L.y * sn; c.y = y + L.x * sn + L.y * cs; c.z = z + L.z;
            }
            S.out->push_back(c);
        }
    }
}

static void Stat()
{
    DWORD now = GetTickCount();
    if (now - g_lastStat < 5000) return;
    g_lastStat = now;
    Log("[5s] state=%s hour=%02d:%02d night=%.2f frames=%d scanned=%d validEntities=%d lampEntities=%d candidates=%d conesDrawn=%d",
        g_state, Rd<uint8_t>(ADDR_ClockHours), Rd<uint8_t>(ADDR_ClockMinutes), g_nightSeen, g_frames, g_statScanned, g_statValid, g_statLampEnt, g_statCands, g_statDrawn);
    g_frames = g_statScanned = g_statValid = g_statLampEnt = g_statCands = g_statDrawn = 0;
}

static void OnFrame()
{
    ++g_frames;
    if (!g_firstFrameLogged) { g_firstFrameLogged = 1; Log("frame hook is firing (first call)"); g_lastStat = GetTickCount(); }
    if (!C.enabled) { g_state = "disabled in ini"; Stat(); return; }
    if (Rd<uint8_t>(ADDR_MenuMgr + 0x5C)) { g_state = "menu"; Stat(); return; }
    if (Rd<int>(ADDR_CurrArea) != 0) { g_state = "interior"; Stat(); return; }

    float hour = Rd<uint8_t>(ADDR_ClockHours) + Rd<uint8_t>(ADDR_ClockMinutes) / 60.0f;
    float night = C.forceNight ? 1.0f : NightFactor(hour);
    float fog = Rd<float>(ADDR_Fog), rain = Rd<float>(ADDR_Rain);
    if (!std::isfinite(fog))  fog = 0;
    if (!std::isfinite(rain)) rain = 0;
    fog = Clampf(fog, 0, 1); rain = Clampf(rain, 0, 1);
    night *= 1.0f - C.fogRed * fog;
    g_nightSeen = night;
    if (night < C.nightThreshold) { g_state = "daytime (not night yet)"; Stat(); return; }
    g_state = "active";

    char* cam = (char*)ADDR_TheCamera;           // TheCamera is a static object: its address is the object
    float cx, cy, cz; float* cm;
    if (!EntityPos(cam, cx, cy, cz, &cm)) { g_state = "no camera"; Stat(); return; }
    float fx = 0, fy = 1;
    if (cm) { fx = cm[4]; fy = cm[5]; }

    static std::vector<Cand> cands; cands.clear();
    Scan S; S.cx = cx; S.cy = cy; S.cz = cz; S.fx = fx; S.fy = fy; S.R2 = C.renderDist * C.renderDist; S.classified = 0; S.out = &cands;
    ScanPool(ADDR_BuildingPool, 0x38, 1, S);     // CBuilding, entity type 1
    ScanPool(ADDR_ObjectPool, 0x19C, 4, S);      // CObject,   entity type 4
    g_statCands += (int)cands.size();
    if (cands.empty()) { Stat(); return; }

    size_t keep = std::min<size_t>(cands.size(), (size_t)C.maxLamps);
    std::partial_sort(cands.begin(), cands.begin() + keep, cands.end(), [](const Cand& a, const Cand& b) { return a.dist < b.dist; });

    // remember render state, set ours, draw, restore
    uintptr_t sv[8]; const int ids[8] = { RS_TEXRASTER, RS_ZTEST, RS_ZWRITE, RS_SRCBLEND, RS_DESTBLEND, RS_VERTEXALPHA, RS_FOG, RS_CULL };
    for (int i = 0; i < 8; ++i) sv[i] = RsGet(ids[i]);
    RsSet(RS_TEXRASTER, 0); RsSet(RS_ZTEST, 1); RsSet(RS_ZWRITE, 0); RsSet(RS_VERTEXALPHA, 1);
    RsSet(RS_SRCBLEND, BLEND_SRCALPHA); RsSet(RS_DESTBLEND, BLEND_ONE); RsSet(RS_CULL, 1 /*none*/); RsSet(RS_FOG, 0);

    float fadeStart = C.renderDist * C.fadeStartPct / 100.0f, fadeSpan = std::max(1.0f, C.renderDist - fadeStart);
    float weather = 1.0f + C.rainBoost * rain;
    for (size_t k = 0; k < keep; ++k) {
        const Cand& c = cands[k];
        const Profile& P = C.prof[c.prof];
        float fade = c.dist <= fadeStart ? 1.0f : 1.0f - Clampf((c.dist - fadeStart) / fadeSpan, 0, 1);
        float A = Clampf(0.35f * P.br * P.op * night * fade * weather, 0, 1);
        if (A < 0.01f) continue;
        DrawCone(c, A);
        ++g_statDrawn;
    }
    for (int i = 0; i < 8; ++i) RsSet(ids[i], sv[i]);
    Stat();
}

extern "C" void __cdecl OnFrameC()
{
    if (g_dead) return;
    OnFrame();
}

// ----------------------------------------------------------------------------
//  Hook: redirect the CALL at 0x53E222 to a register-preserving stub that runs
//  our frame code and then jumps to the original callee.
// ----------------------------------------------------------------------------
extern "C" { uintptr_t g_origTarget = 0; }   // C linkage so the asm stub can reference it as _g_origTarget

extern "C" __attribute__((naked)) void HookStub()
{
    asm(
        "pushal\n\t"
        "pushfl\n\t"
        "call _OnFrameC\n\t"
        "popfl\n\t"
        "popal\n\t"
        "jmp *_g_origTarget\n\t");
}

static std::string ModuleDir(HMODULE h, std::string* stem)
{
    char p[MAX_PATH]; GetModuleFileNameA(h, p, MAX_PATH);
    std::string s = p; size_t sl = s.find_last_of("\\/"); std::string dir = s.substr(0, sl + 1);
    std::string file = s.substr(sl + 1); size_t dot = file.find_last_of('.');
    if (stem) *stem = dot == std::string::npos ? file : file.substr(0, dot);
    return dir;
}

static void Init(HMODULE self)
{
    std::string stem; std::string dir = ModuleDir(self, &stem);
    bool haveIni = LoadIni(dir + stem + ".ini");
    ReadConfig();
    if (C.log) g_log = fopen((dir + stem + ".log").c_str(), "w");
    Log("StreetlampCones v3 (pool-scan build) starting. module: %s%s.asi", dir.c_str(), stem.c_str());
    Log("ini: %s%s.ini (%s)", dir.c_str(), stem.c_str(), haveIni ? "found" : "NOT FOUND - using defaults");
    Log("config: enabled=%d maxLamps=%d white{en=%d br=%.2f op=%.2f len=%.2f rad=%.2f} yellow{en=%d br=%.2f op=%.2f len=%.2f rad=%.2f}",
        C.enabled, C.maxLamps, C.prof[0].en, C.prof[0].br, C.prof[0].op, C.prof[0].len, C.prof[0].rad, C.prof[1].en, C.prof[1].br, C.prof[1].op, C.prof[1].len, C.prof[1].rad);
    Log("config: forceNight=%d filterByHeight=%d unknownColor=%d rejectSignals=%d renderDist=%.0f", C.forceNight, C.filterHeight, C.unknownColor, C.rejectSignals, C.renderDist);
    for (int id : C.exclude) if (id > 0 && id < MAX_MODELS) g_models[id].state = 1;

    // version / sanity check: the hook site must be a 5-byte relative CALL
    uint8_t* site = (uint8_t*)ADDR_HOOK_CALL;
    if (IsBadReadPtr(site, 5) || site[0] != 0xE8) {
        Log("WRONG GAME VERSION (byte at 0x53E222 is 0x%02X, expected 0xE8). Plugin disabled. This build supports GTA SA 1.0 US only.", IsBadReadPtr(site, 1) ? 0 : site[0]);
        g_dead = true; return;
    }
    g_origTarget = ADDR_HOOK_CALL + 5 + *(int32_t*)(site + 1);
    DWORD old;
    if (!VirtualProtect(site, 5, PAGE_EXECUTE_READWRITE, &old)) { Log("VirtualProtect failed"); g_dead = true; return; }
    *(int32_t*)(site + 1) = (int32_t)((uintptr_t)&HookStub - (ADDR_HOOK_CALL + 5));
    VirtualProtect(site, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, 5);
    Log("hooked call at 0x53E222 (original target 0x%08X)", (unsigned)g_origTarget);
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) { DisableThreadLibraryCalls(h); Init(h); }
    return TRUE;
}
