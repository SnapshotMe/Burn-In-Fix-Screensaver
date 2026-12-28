#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <shellapi.h>
#include <mmsystem.h>
#include <commctrl.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <exception>
#include <initializer_list>
#include <vector>

#ifdef _MSC_VER
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "comctl32.lib")
#endif

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kStandardCount = 20;
constexpr int kTotalCount = 28;
constexpr int kConicLutLen = 1024;
constexpr int kRadialSub = 4;
constexpr UINT_PTR kTimerId = 1;
constexpr wchar_t kRegPath[] = L"Software\\FixBurnInScr";
constexpr wchar_t kScrClass[] = L"FixBurnInScrClass";
constexpr wchar_t kCfgClass[] = L"FixBurnInCfgClass";

constexpr GUID kGuidConsoleDisplayState = {
    0x6fe69556, 0x704a, 0x47a0, { 0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47 }
};

const wchar_t* kPatternNames[kTotalCount] = {
    L"1. Black-White Checkerboard (64x64)",
    L"2. RGB Color Cycle",
    L"3. Thick RGB Vertical Stripes (100px)",
    L"4. Fine Slanted Checkerboard (32x4)",
    L"5. Inverted Checkerboard (48x48)",
    L"6. Horizontal RGB Noise (1x1800)",
    L"7. Diagonal Rainbow Flow",
    L"8. 3x3 RGB Blocks (60x30)",
    L"9. Snow Noise (Static BW)",
    L"10. Thin RGB Vertical Stripes (10px)",
    L"11. Pixel Storm (Conic + Ring)",
    L"12. Thick CMY Horizontal Stripes (200px)",
    L"13. Bidirectional Sonar Sweep",
    L"14. Dual-Layer Checkerboard (64x32)",
    L"15. Hyperspace Tunnel",
    L"16. Thin CMY Horizontal Stripes (6px)",
    L"17. Vertical RGB Noise (1800x1)",
    L"18. Horizontal Checkerboard (32x16)",
    L"19. Thick CMY Vertical Stripes (40px)",
    L"20. Thin CMY Vertical Stripes (6px)",
    L"21. [Turbo] Plasma Lava",
    L"22. [Turbo] EMI Field (4px Diagonal)",
    L"23. [Turbo] Magnetic Storm",
    L"24. [Turbo] Pixel Rain",
    L"25. [Turbo] Cross Grid",
    L"26. [Turbo] Fission Spin",
    L"27. [Turbo] 10-Color Spectrum Flow",
    L"28. [Turbo] Reverse Orbit"
};

struct AppSettings {
    bool turboMode = false;
    int fixedPatternIndex = -1;
    int switchSeconds = 10;
    bool repairMode = false;
};

static DWORD RegReadDword(HKEY hKey, const wchar_t* name, DWORD fallback) {
    DWORD val = 0, type = 0, sz = sizeof(val);
    if (RegQueryValueExW(hKey, name, nullptr, &type, reinterpret_cast<LPBYTE>(&val), &sz) == ERROR_SUCCESS &&
        type == REG_DWORD) {
        return val;
    }
    return fallback;
}

static AppSettings LoadSettings() {
    AppSettings s;
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRegPath, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        s.turboMode = RegReadDword(hKey, L"TurboMode", 0) != 0;
        s.fixedPatternIndex = static_cast<int32_t>(RegReadDword(hKey, L"FixedPatternIndex", static_cast<DWORD>(-1)));
        int sw = static_cast<int32_t>(RegReadDword(hKey, L"SwitchSeconds", 10));
        s.switchSeconds = std::clamp(sw, 1, 300);
        s.repairMode = RegReadDword(hKey, L"RepairMode", 0) != 0;
        RegCloseKey(hKey);
    }
    if (s.fixedPatternIndex < -1 || s.fixedPatternIndex >= kTotalCount) {
        s.fixedPatternIndex = -1;
    }
    return s;
}

static void SaveSettings(const AppSettings& s) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegPath, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        DWORD vTurbo = s.turboMode ? 1u : 0u;
        DWORD vPat = static_cast<DWORD>(s.fixedPatternIndex);
        DWORD vSec = static_cast<DWORD>(std::clamp(s.switchSeconds, 1, 300));
        DWORD vRep = s.repairMode ? 1u : 0u;
        RegSetValueExW(hKey, L"TurboMode", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&vTurbo), sizeof(DWORD));
        RegSetValueExW(hKey, L"FixedPatternIndex", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&vPat), sizeof(DWORD));
        RegSetValueExW(hKey, L"SwitchSeconds", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&vSec), sizeof(DWORD));
        RegSetValueExW(hKey, L"RepairMode", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&vRep), sizeof(DWORD));
        RegCloseKey(hKey);
    }
}

static inline int PosMod(int a, int m) {
    if (m <= 0) return 0;
    int r = a % m;
    return r < 0 ? r + m : r;
}

static inline int WrapOffset(double value, int period) {
    if (period <= 0 || !std::isfinite(value)) return 0;
    double m = std::fmod(value, static_cast<double>(period));
    int r = static_cast<int>(m);
    return r < 0 ? r + period : r;
}

static inline double Frac(double v) {
    return v - std::floor(v);
}

static inline uint32_t LerpColor(uint32_t a, uint32_t b, double t) {
    uint32_t ar = (a >> 16) & 0xFFu, ag = (a >> 8) & 0xFFu, ab = a & 0xFFu;
    uint32_t br = (b >> 16) & 0xFFu, bg = (b >> 8) & 0xFFu, bb = b & 0xFFu;
    uint32_t r = static_cast<uint32_t>(std::clamp(ar + (static_cast<double>(br) - ar) * t, 0.0, 255.0));
    uint32_t g = static_cast<uint32_t>(std::clamp(ag + (static_cast<double>(bg) - ag) * t, 0.0, 255.0));
    uint32_t bl = static_cast<uint32_t>(std::clamp(ab + (static_cast<double>(bb) - ab) * t, 0.0, 255.0));
    return 0xFF000000u | (r << 16) | (g << 8) | bl;
}

static inline uint32_t AlphaBlendPx(uint32_t dst, uint32_t src) {
    uint32_t a = (src >> 24) & 0xFFu;
    if (a == 0) return dst;
    if (a == 255) return src;
    uint32_t ia = 255u - a;
    uint32_t r = (((src >> 16) & 0xFFu) * a + ((dst >> 16) & 0xFFu) * ia) / 255u;
    uint32_t g = (((src >> 8) & 0xFFu) * a + ((dst >> 8) & 0xFFu) * ia) / 255u;
    uint32_t b = ((src & 0xFFu) * a + (dst & 0xFFu) * ia) / 255u;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static inline uint32_t ScreenBlendPx(uint32_t dst, uint32_t src) {
    if (src == 0) return dst;
    uint32_t dr = (dst >> 16) & 0xFFu, dg = (dst >> 8) & 0xFFu, db = dst & 0xFFu;
    uint32_t sr = (src >> 16) & 0xFFu, sg = (src >> 8) & 0xFFu, sb = src & 0xFFu;
    uint32_t r = dr + sr - ((dr * sr) / 255u);
    uint32_t g = dg + sg - ((dg * sg) / 255u);
    uint32_t b = db + sb - ((db * sb) / 255u);
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static inline void FillRowU32(uint32_t* dst, size_t count, uint32_t color) {
    for (size_t i = 0; i < count; ++i) dst[i] = color;
}

static inline void FillRowFromTile(uint32_t* dst, const uint32_t* tileRow, int tileW, int dstW, int offsetX) {
    int ox = PosMod(offsetX, tileW);
    int copied = 0;
    while (copied < dstW) {
        int take = std::min(tileW - ox, dstW - copied);
        std::memcpy(dst + copied, tileRow + ox, static_cast<size_t>(take) * 4);
        copied += take;
        ox = 0;
    }
}

static inline void CopyFirstRowDown(uint32_t* dst, int w, int h) {
    if (h <= 1) return;
    size_t rowBytes = static_cast<size_t>(w) * 4;
    for (int y = 1; y < h; ++y) {
        std::memcpy(dst + static_cast<size_t>(y) * w, dst, rowBytes);
    }
}

struct Band { int from; int to; uint32_t color; };
struct FBand { float from; float to; uint32_t color; };

static std::vector<uint32_t> BuildBands(int period, std::initializer_list<Band> bands) {
    std::vector<uint32_t> arr(period, 0);
    for (const auto& b : bands) {
        int s = std::clamp(b.from, 0, period);
        int e = std::clamp(b.to, 0, period);
        for (int i = s; i < e; ++i) arr[i] = b.color;
    }
    return arr;
}

static std::vector<uint32_t> BuildHardBandsLut(int lutLen, float period, std::initializer_list<FBand> bands) {
    std::vector<uint32_t> arr(lutLen, 0);
    for (int i = 0; i < lutLen; ++i) {
        float pos = (i + 0.5f) / static_cast<float>(lutLen) * period;
        uint32_t col = 0;
        for (const auto& b : bands) {
            if (pos >= b.from && pos < b.to) { col = b.color; break; }
        }
        arr[i] = col;
    }
    return arr;
}

static bool IsCssDiag45(int x, int y, int tw, int th) {
    double u = (PosMod(x, tw) + 0.5) / tw;
    double v = (PosMod(y, th) + 0.5) / th;
    double p = (u + (1.0 - v)) * 0.5;
    return p < 0.25 || p >= 0.75;
}

static std::vector<uint32_t> BuildDualDiagChecker(int tw, int th, int offX, int offY) {
    std::vector<uint32_t> arr(static_cast<size_t>(tw) * th);
    for (int y = 0; y < th; ++y) {
        for (int x = 0; x < tw; ++x) {
            bool hit = IsCssDiag45(x, y, tw, th) || IsCssDiag45(x + offX, y + offY, tw, th);
            arr[y * tw + x] = hit ? 0xFF000000u : 0xFFFFFFFFu;
        }
    }
    return arr;
}

static std::vector<uint32_t> BuildSingleDiagTile(int tw, int th, int offX, int offY, uint32_t fg, uint32_t bg) {
    std::vector<uint32_t> arr(static_cast<size_t>(tw) * th);
    for (int y = 0; y < th; ++y) {
        for (int x = 0; x < tw; ++x) {
            arr[y * tw + x] = IsCssDiag45(x + offX, y + offY, tw, th) ? fg : bg;
        }
    }
    return arr;
}

static std::vector<uint32_t> BuildCrispChecker(int period, int cell) {
    std::vector<uint32_t> arr(static_cast<size_t>(period) * period);
    for (int y = 0; y < period; ++y) {
        for (int x = 0; x < period; ++x) {
            bool white = (((x / cell) ^ (y / cell)) & 1) == 0;
            arr[y * period + x] = white ? 0xFFFFFFFFu : 0xFF000000u;
        }
    }
    return arr;
}

static std::vector<uint32_t> BuildNineBlocks() {
    constexpr int tw = 60, th = 30;
    const uint32_t grid[3][3] = {
        { 0xFFFF0000u, 0xFF0000FFu, 0xFF00FF00u },
        { 0xFF00FF00u, 0xFFFF0000u, 0xFF0000FFu },
        { 0xFF0000FFu, 0xFF00FF00u, 0xFFFF0000u }
    };
    std::vector<uint32_t> arr(tw * th);
    for (int y = 0; y < th; ++y) {
        int gy = y / 10;
        for (int x = 0; x < tw; ++x) {
            arr[y * tw + x] = grid[gy][x / 20];
        }
    }
    return arr;
}

class PatternRenderer {
public:
    explicit PatternRenderer(uint32_t seed)
        : rngState_(seed == 0 ? 0x13579BDFu : seed) {
        tileBw64_ = BuildDualDiagChecker(64, 64, 32, 32);
        tileBw32x4_ = BuildDualDiagChecker(32, 4, 16, 16);
        tileBw32x16_ = BuildDualDiagChecker(32, 16, 16, 16);
        tileBw4Bottom_ = BuildSingleDiagTile(64, 32, -32, 32, 0xFF000000u, 0xFFFFFFFFu);
        tileBw4Top_ = BuildSingleDiagTile(64, 32, 0, 0, 0xFF000000u, 0x00000000u);
        tileChecker48_ = BuildCrispChecker(48, 24);
        tileNineBlocks_ = BuildNineBlocks();
        tileSnow_ = BuildSnowNoise(256, 256);

        stripBlocks100_ = BuildBands(300, { {0, 100, 0xFFFF0000u}, {100, 200, 0xFF00FF00u}, {200, 300, 0xFF0000FFu} });
        stripBlocks10_ = BuildBands(30, { {0, 10, 0xFFFF0000u}, {10, 20, 0xFF00FF00u}, {20, 30, 0xFF0000FFu} });
        stripY1_ = BuildBands(600, { {0, 200, 0xFF00FFFFu}, {200, 400, 0xFFFF00FFu}, {400, 600, 0xFFFFFF00u} });
        stripY2_ = BuildBands(20, { {0, 7, 0xFF00FFFFu}, {7, 13, 0xFFFF00FFu}, {13, 20, 0xFFFFFF00u} });
        stripX1_ = BuildBands(120, { {0, 40, 0xFF00FFFFu}, {40, 80, 0xFFFF00FFu}, {80, 120, 0xFFFFFF00u} });
        stripX2_ = BuildBands(18, { {0, 6, 0xFF00FFFFu}, {6, 12, 0xFFFF00FFu}, {12, 18, 0xFFFFFF00u} });

        stripDiag_ = BuildHardBandsLut(453, 320.0f, {
            {0, 40, 0xFFFF0033u}, {40, 80, 0xFFFFAA00u}, {80, 120, 0xFFFFFF00u}, {120, 160, 0xFF00FF66u},
            {160, 200, 0xFF00FFFFu}, {200, 240, 0xFF0066FFu}, {240, 280, 0xFFCC00FFu}, {280, 320, 0xFFFFFFFFu}
        });
        stripEmi_ = BuildHardBandsLut(45, 32.0f, {
            {0, 4, 0xFF00FF88u}, {4, 8, 0xFF000000u}, {8, 12, 0xFFFF00FFu}, {12, 16, 0xFF000000u},
            {16, 20, 0xFF00CCFFu}, {20, 24, 0xFF000000u}, {24, 28, 0xFFFFFF00u}, {28, 32, 0xFF000000u}
        });
        stripSpectrum_ = BuildBands(240, {
            {0, 24, 0xFFFF0000u}, {24, 48, 0xFFFF8800u}, {48, 72, 0xFFFFFF00u}, {72, 96, 0xFF00FF00u}, {96, 120, 0xFF00FFFFu},
            {120, 144, 0xFF0000FFu}, {144, 168, 0xFF8800FFu}, {168, 192, 0xFFFF00FFu}, {192, 216, 0xFFFFFFFFu}, {216, 240, 0xFF000000u}
        });

        pixelFallA_ = BuildBands(24, {
            {0, 4, 0xFFFF0000u}, {4, 8, 0xFF000000u}, {8, 12, 0xFF00FF00u},
            {12, 16, 0xFF000000u}, {16, 20, 0xFF0000FFu}, {20, 24, 0xFF000000u}
        });
        pixelFallB_ = BuildBands(18, {
            {0, 2, 0xFFFFFF00u}, {2, 6, 0x00000000u}, {6, 8, 0xFFFF00FFu},
            {8, 12, 0x00000000u}, {12, 14, 0xFF00FFFFu}, {14, 18, 0x00000000u}
        });

        crossGridV_ = BuildBands(54, { {0, 6, 0xFFFF0055u}, {18, 24, 0xFF00FF88u}, {36, 42, 0xFF3366FFu} });
        crossGridH_ = BuildBands(54, { {0, 6, 0xFFFFCC00u}, {18, 24, 0xFF00FFFFu}, {36, 42, 0xFFFF00FFu} });

        conicStorm_ = BuildHardBandsLut(kConicLutLen, 60.0f, {
            {0.0f, 7.5f, 0xFFFF0055u}, {7.5f, 15.0f, 0xFF000000u}, {15.0f, 22.5f, 0xFF00FFCCu}, {22.5f, 30.0f, 0xFF000000u},
            {30.0f, 37.5f, 0xFFFFCC00u}, {37.5f, 45.0f, 0xFF000000u}, {45.0f, 52.5f, 0xFF3333FFu}, {52.5f, 60.0f, 0xFF000000u}
        });
        conicSonarCW_ = BuildHardBandsLut(kConicLutLen, 360.0f, {
            {0.0f, 3.0f, 0xFFFFFFFFu}, {3.0f, 30.0f, 0xFF00FFCCu}, {30.0f, 65.0f, 0xFF0066FFu},
            {65.0f, 100.0f, 0xFFFF00FFu}, {100.0f, 120.0f, 0xFFFFFF00u}
        });
        conicSonarCCW_ = BuildHardBandsLut(kConicLutLen, 360.0f, {
            {0.0f, 3.0f, 0xFFFFFFFFu}, {3.0f, 30.0f, 0xFFFF0055u}, {30.0f, 65.0f, 0xFFFFBB00u},
            {65.0f, 100.0f, 0xFF00FF66u}, {100.0f, 120.0f, 0xFF00CCFFu}
        });
        conicWarp_ = BuildHardBandsLut(kConicLutLen, 90.0f, {
            {0.0f, 15.0f, 0xFFFF0033u}, {15.0f, 30.0f, 0xFFFFAA00u}, {30.0f, 45.0f, 0xFF00FF66u},
            {45.0f, 60.0f, 0xFF00FFFFu}, {60.0f, 75.0f, 0xFF0066FFu}, {75.0f, 90.0f, 0xFFFF00FFu}
        });
        conicFission_ = BuildHardBandsLut(kConicLutLen, 360.0f, {
            {0, 30, 0xFFFF0000u}, {30, 60, 0xFF00FF00u}, {60, 90, 0xFF0000FFu}, {90, 120, 0xFFFFFF00u},
            {120, 150, 0xFFFF00FFu}, {150, 180, 0xFF00FFFFu}, {180, 210, 0xFFFF8800u}, {210, 240, 0xFF88FF00u},
            {240, 270, 0xFF0088FFu}, {270, 300, 0xFFFF0088u}, {300, 330, 0xFFFFFFFFu}, {330, 360, 0xFF000000u}
        });
        conicRetro_ = BuildHardBandsLut(kConicLutLen, 90.0f, {
            {0, 15, 0xFFFF0055u}, {15, 30, 0xFF000000u}, {30, 45, 0xFF00FFCCu},
            {45, 60, 0xFF000000u}, {60, 75, 0xFFFFCC00u}, {75, 90, 0xFF000000u}
        });

        radStorm_ = BuildHardBandsLut(72 * kRadialSub, 72.0f, { {24, 36, 0xF2FFFFFFu} });
        radWarp_ = BuildHardBandsLut(64 * kRadialSub, 64.0f, { {0, 16, 0xFF000000u}, {32, 40, 0xFFFFFFFFu} });
        radPlasmaA_ = BuildHardBandsLut(80 * kRadialSub, 80.0f, {
            {0, 20, 0xFFFF0055u}, {20, 40, 0xFF000000u}, {40, 60, 0xFFFFCC00u}, {60, 80, 0xFF000000u}
        });
        radPlasmaB_ = BuildHardBandsLut(64 * kRadialSub, 64.0f, { {0, 16, 0xFF00FFCCu}, {32, 48, 0xFF3333FFu} });
        radMagA_ = BuildHardBandsLut(48 * kRadialSub, 48.0f, {
            {0, 12, 0xFFFF0033u}, {12, 24, 0xFF000000u}, {24, 36, 0xFF00FF66u}, {36, 48, 0xFF000000u}
        });
        radMagB_ = BuildHardBandsLut(40 * kRadialSub, 40.0f, { {0, 10, 0xFF0088FFu}, {20, 30, 0xFFFFCC00u} });
        radFission_ = BuildHardBandsLut(40 * kRadialSub, 40.0f, { {0, 8, 0xFF000000u}, {20, 28, 0xFF000000u} });
        radRetro_ = BuildHardBandsLut(84 * kRadialSub, 84.0f, {
            {0, 14, 0xFF0066FFu}, {28, 42, 0xFFFF00FFu}, {56, 70, 0xFF00FF66u}
        });

        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        int cores = std::max(1, static_cast<int>(si.dwNumberOfProcessors));
        workerCount_ = std::min(7, cores - 1);
        if (workerCount_ > 0) {
            work_ = CreateThreadpoolWork(ThreadPoolCallback, this, nullptr);
        }
    }

    PatternRenderer(const PatternRenderer&) = delete;
    PatternRenderer& operator=(const PatternRenderer&) = delete;

    ~PatternRenderer() {
        if (work_) {
            CloseThreadpoolWork(work_);
            work_ = nullptr;
        }
    }

    void Render(uint32_t* dst, int w, int h, int idx, double elapsedSec, bool turbo) {
        if (!dst || w <= 0 || h <= 0) return;

        double mult = turbo ? 0.55 : 1.0;
        double dir = (turbo && (idx & 1) == 1) ? -1.0 : 1.0;
        double t = elapsedSec * dir;

        switch (idx) {
            case 0:
                RenderTile(dst, w, h, tileBw64_, 64, 64, WrapOffset(t / (turbo ? 0.06 : 0.10) * 64.0, 64), 0);
                break;
            case 1:
                RenderRgbCycle(dst, static_cast<size_t>(w) * h, elapsedSec, turbo ? 2.0 : 4.0);
                break;
            case 2:
                RenderStripX(dst, w, h, stripBlocks100_, WrapOffset(t / (turbo ? 0.45 : 1.50) * 300.0, static_cast<int>(stripBlocks100_.size())));
                break;
            case 3: {
                double p = t / (turbo ? 0.08 : 0.15);
                RenderTile(dst, w, h, tileBw32x4_, 32, 4, WrapOffset(-p * 32.0, 32), WrapOffset(-p * 32.0, 4));
                break;
            }
            case 4: {
                double p = t / (turbo ? 0.12 : 0.22);
                RenderTile(dst, w, h, tileChecker48_, 48, 48, WrapOffset(p * 48.0, 48), WrapOffset(p * 48.0, 48));
                break;
            }
            case 5:
                RenderNoiseHorizontal(dst, w, h, elapsedSec, turbo ? 27.0 : 15.0);
                break;
            case 6:
                RenderDiagonal(dst, w, h, stripDiag_, WrapOffset(t / (0.70 * mult) * stripDiag_.size(), static_cast<int>(stripDiag_.size())), true);
                break;
            case 7:
                RenderTile(dst, w, h, tileNineBlocks_, 60, 30, 0, WrapOffset(-t / (turbo ? 0.25 : 0.90) * 30.0, 30));
                break;
            case 8: {
                double stepDur = (turbo ? 0.09 : 0.16) / 4.0;
                int step = WrapOffset(std::floor(t / stepDur), 4);
                int ox = (step == 1) ? 64 : (step == 2 ? 192 : (step == 3 ? 128 : 0));
                int oy = (step == 1) ? 128 : (step == 2 ? 32 : (step == 3 ? 224 : 0));
                RenderTile(dst, w, h, tileSnow_, 256, 256, ox, oy);
                break;
            }
            case 9:
                RenderStripX(dst, w, h, stripBlocks10_, WrapOffset(t / (turbo ? 0.12 : 0.36) * 30.0, static_cast<int>(stripBlocks10_.size())));
                break;
            case 10:
                EnsurePolarLuts(w, h);
                DispatchConicAndRadial(dst, w, h, conicStorm_, 6, t / (0.75 * mult), radStorm_, 72, t / (0.55 * mult), 0.15f, 2.2f, false);
                break;
            case 11:
                RenderStripY(dst, w, h, stripY1_, WrapOffset(t / (1.80 * mult) * 600.0, static_cast<int>(stripY1_.size())));
                break;
            case 12:
                EnsurePolarLuts(w, h);
                DispatchSonar(dst, w, h, t / (0.70 * mult), -t / (0.93 * mult));
                break;
            case 13: {
                double p = t / (0.20 * mult);
                RenderDualLayerTile(dst, w, h, tileBw4Bottom_, tileBw4Top_, 64, 32,
                    WrapOffset(p * 96.0, 64), WrapOffset(p * 32.0, 32),
                    WrapOffset(p * 32.0, 64), WrapOffset(p * 32.0, 32));
                break;
            }
            case 14:
                EnsurePolarLuts(w, h);
                DispatchConicAndRadial(dst, w, h, conicWarp_, 4, t / (1.10 * mult), radWarp_, 64, t / (0.50 * mult), 0.15f, 2.2f, false);
                break;
            case 15:
                RenderStripY(dst, w, h, stripY2_, WrapOffset(t / (0.15 * mult) * 20.0, static_cast<int>(stripY2_.size())));
                break;
            case 16:
                RenderNoiseVertical(dst, w, h, elapsedSec, turbo ? 27.0 : 15.0);
                break;
            case 17:
                RenderTile(dst, w, h, tileBw32x16_, 32, 16, WrapOffset(-t / (turbo ? 0.06 : 0.10) * 32.0, 32), 0);
                break;
            case 18:
                RenderStripX(dst, w, h, stripX1_, WrapOffset(t / (0.60 * mult) * 120.0, static_cast<int>(stripX1_.size())));
                break;
            case 19:
                RenderStripX(dst, w, h, stripX2_, WrapOffset(t / (0.15 * mult) * 18.0, static_cast<int>(stripX2_.size())));
                break;
            case 20:
                EnsurePolarLuts(w, h);
                DispatchPlasma(dst, w, h, t / (0.60 * mult), t / (0.45 * mult));
                break;
            case 21:
                RenderDiagonal(dst, w, h, stripEmi_, WrapOffset(t / (turbo ? 0.09 : 0.15) * stripEmi_.size(), static_cast<int>(stripEmi_.size())), false);
                break;
            case 22:
                DispatchMagStorm(dst, w, h, t / (0.55 * mult), t / (0.42 * mult));
                break;
            case 23:
                RenderPixelFall(dst, w, h,
                    WrapOffset(-t / (0.18 * mult) * 24.0, static_cast<int>(pixelFallA_.size())),
                    WrapOffset(-t / (0.25 * mult) * 18.0, static_cast<int>(pixelFallB_.size())));
                break;
            case 24:
                RenderCrossGrid(dst, w, h,
                    WrapOffset(-t / (0.28 * mult) * 54.0, static_cast<int>(crossGridV_.size())),
                    WrapOffset(-t / (0.22 * mult) * 54.0, static_cast<int>(crossGridH_.size())));
                break;
            case 25:
                EnsurePolarLuts(w, h);
                DispatchConicAndRadial(dst, w, h, conicFission_, 1, t / (2.40 * mult), radFission_, 40, t / (0.35 * mult), 2.5f, 0.1f, false);
                break;
            case 26:
                RenderStripX(dst, w, h, stripSpectrum_, WrapOffset(-t / (0.60 * mult) * 240.0, static_cast<int>(stripSpectrum_.size())));
                break;
            case 27:
                EnsurePolarLuts(w, h);
                DispatchConicAndRadial(dst, w, h, conicRetro_, 4, t / (1.20 * mult), radRetro_, 84, t / (0.50 * mult), 0.1f, 2.5f, true);
                break;
        }
    }

private:
    struct PolarTask {
        uint32_t* dst = nullptr;
        int w = 0, h = 0;
        int mode = 0;
        const uint32_t* conic = nullptr;
        const uint32_t* radA = nullptr;
        const uint32_t* radB = nullptr;
        int repeats = 1;
        uint16_t rotA = 0, rotB = 0;
        float invA = 1.0f, invB = 1.0f;
        uint32_t lenA = 1, lenB = 1;
        bool screenBlend = false;
        float cxA = 0, cyA = 0, cxB = 0, cyB = 0;
        int bandCount = 1;
    };

    void RunPolarWorker() const {
        for (;;) {
            LONG b = InterlockedIncrement(&activeNextBand_) - 1;
            if (b >= activeTask_.bandCount) break;
            int y0 = static_cast<int>(static_cast<int64_t>(b) * activeTask_.h / activeTask_.bandCount);
            int y1 = static_cast<int>(static_cast<int64_t>(b + 1) * activeTask_.h / activeTask_.bandCount);
            RenderPolarRows(activeTask_, y0, y1);
        }
    }

    static VOID CALLBACK ThreadPoolCallback(PTP_CALLBACK_INSTANCE, PVOID ctx, PTP_WORK) {
        static_cast<const PatternRenderer*>(ctx)->RunPolarWorker();
    }

    void DispatchPolar(PolarTask& task) const {
        if (task.h < 256 || workerCount_ <= 0 || !work_) {
            task.bandCount = 1;
            RenderPolarRows(task, 0, task.h);
            return;
        }
        activeTask_ = task;
        activeTask_.bandCount = std::min(16, std::max(1, task.h / 32));
        InterlockedExchange(&activeNextBand_, 0);
        for (int i = 0; i < workerCount_; ++i) SubmitThreadpoolWork(work_);
        RunPolarWorker();
        WaitForThreadpoolWorkCallbacks(work_, FALSE);
    }

    void RenderPolarRows(const PolarTask& t, int y0, int y1) const {
        const int w = t.w;
        if (t.mode == 0) {
            for (int y = y0; y < y1; ++y) {
                int rowStart = y * w;
                uint32_t* out = t.dst + rowStart;
                const uint16_t* ang = angleLut_.data() + rowStart;
                const uint16_t* dist = distLut_.data() + rowStart;
                for (int x = 0; x < w; ++x) {
                    uint16_t a = static_cast<uint16_t>((ang[x] + t.rotA) * t.repeats);
                    uint32_t cBase = t.conic[a >> 6];
                    uint32_t rIdx = static_cast<uint32_t>(dist[x] * t.invA) % t.lenA;
                    uint32_t cTop = t.radA[rIdx];
                    out[x] = t.screenBlend ? ScreenBlendPx(cBase, cTop) : AlphaBlendPx(cBase, cTop);
                }
            }
        } else if (t.mode == 1) {
            for (int y = y0; y < y1; ++y) {
                int rowStart = y * w;
                uint32_t* out = t.dst + rowStart;
                const uint16_t* ang = angleLut_.data() + rowStart;
                for (int x = 0; x < w; ++x) {
                    uint16_t a = ang[x];
                    uint32_t cw = conicSonarCW_[static_cast<uint16_t>(a + t.rotA) >> 6];
                    uint32_t ccw = conicSonarCCW_[static_cast<uint16_t>(a + t.rotB) >> 6];
                    out[x] = AlphaBlendPx(AlphaBlendPx(0xFF000000u, cw), ccw);
                }
            }
        } else if (t.mode == 2) {
            for (int y = y0; y < y1; ++y) {
                int rowStart = y * w;
                uint32_t* out = t.dst + rowStart;
                const uint16_t* dist = distLut_.data() + rowStart;
                for (int x = 0; x < w; ++x) {
                    float d = static_cast<float>(dist[x]);
                    uint32_t cA = t.radA[static_cast<uint32_t>(d * t.invA) % t.lenA];
                    uint32_t cB = t.radB[static_cast<uint32_t>(d * t.invB) % t.lenB];
                    out[x] = ScreenBlendPx(cA, cB);
                }
            }
        } else {
            for (int y = y0; y < y1; ++y) {
                float dyA2 = (y - t.cyA) * (y - t.cyA);
                float dyB2 = (y - t.cyB) * (y - t.cyB);
                uint32_t* out = t.dst + static_cast<size_t>(y) * w;
                for (int x = 0; x < w; ++x) {
                    float dxA = x - t.cxA;
                    float dxB = x - t.cxB;
                    float dA = std::sqrt(dxA * dxA + dyA2);
                    float dB = std::sqrt(dxB * dxB + dyB2);
                    uint32_t cA = t.radA[static_cast<uint32_t>(dA * t.invA) % t.lenA];
                    uint32_t cB = t.radB[static_cast<uint32_t>(dB * t.invB) % t.lenB];
                    out[x] = ScreenBlendPx(cA, cB);
                }
            }
        }
    }

    void EnsurePolarLuts(int w, int h) {
        size_t total = static_cast<size_t>(w) * h;
        if (lutW_ == w && lutH_ == h && angleLut_.size() == total && distLut_.size() == total) return;

        std::vector<uint16_t> newAngle(total);
        std::vector<uint16_t> newDist(total);

        float cx = w * 0.5f;
        float cy = h * 0.5f;
        const double angleScale = 65536.0 / (2.0 * kPi);
        for (int y = 0; y < h; ++y) {
            float dy = y - cy;
            float dy2 = dy * dy;
            size_t row = static_cast<size_t>(y) * w;
            for (int x = 0; x < w; ++x) {
                float dx = x - cx;
                double norm = (std::atan2(static_cast<double>(dy), static_cast<double>(dx)) + kPi) * angleScale;
                newAngle[row + x] = static_cast<uint16_t>(static_cast<int>(norm) & 0xFFFF);
                int d = static_cast<int>(std::sqrt(dx * dx + dy2));
                newDist[row + x] = static_cast<uint16_t>(d > 65535 ? 65535 : d);
            }
        }

        angleLut_.swap(newAngle);
        distLut_.swap(newDist);
        lutW_ = w;
        lutH_ = h;
    }

    void DispatchConicAndRadial(uint32_t* dst, int w, int h,
        const std::vector<uint32_t>& conic, int repeats, double rotPhase,
        const std::vector<uint32_t>& rad, int radPeriodPx, double radPhase,
        float sMin, float sMax, bool screenBlend) const {
        PolarTask t;
        t.dst = dst;
        t.w = w;
        t.h = h;
        t.mode = 0;
        t.conic = conic.data();
        t.radA = rad.data();
        t.repeats = repeats;
        t.rotA = static_cast<uint16_t>(static_cast<int64_t>(Frac(rotPhase) * 65536.0));
        float scale = sMin + (sMax - sMin) * static_cast<float>(Frac(radPhase));
        t.invA = kRadialSub / std::max(0.05f, scale);
        t.lenA = static_cast<uint32_t>(radPeriodPx * kRadialSub);
        t.screenBlend = screenBlend;
        DispatchPolar(t);
    }

    void DispatchSonar(uint32_t* dst, int w, int h, double pCW, double pCCW) const {
        PolarTask t;
        t.dst = dst;
        t.w = w;
        t.h = h;
        t.mode = 1;
        t.rotA = static_cast<uint16_t>(static_cast<int64_t>(Frac(pCW) * 65536.0));
        t.rotB = static_cast<uint16_t>(static_cast<int64_t>(Frac(pCCW) * 65536.0));
        DispatchPolar(t);
    }

    void DispatchPlasma(uint32_t* dst, int w, int h, double pA, double pB) const {
        PolarTask t;
        t.dst = dst;
        t.w = w;
        t.h = h;
        t.mode = 2;
        t.radA = radPlasmaA_.data();
        t.radB = radPlasmaB_.data();
        float sA = 0.1f + 2.4f * static_cast<float>(Frac(pA));
        float sB = 0.15f + 2.85f * static_cast<float>(Frac(pB));
        t.invA = kRadialSub / sA;
        t.invB = kRadialSub / sB;
        t.lenA = static_cast<uint32_t>(radPlasmaA_.size());
        t.lenB = static_cast<uint32_t>(radPlasmaB_.size());
        DispatchPolar(t);
    }

    void DispatchMagStorm(uint32_t* dst, int w, int h, double pA, double pB) const {
        PolarTask t;
        t.dst = dst;
        t.w = w;
        t.h = h;
        t.mode = 3;
        t.radA = radMagA_.data();
        t.radB = radMagB_.data();
        float sA = 0.08f + 1.72f * static_cast<float>(Frac(pA));
        float sB = 0.10f + 2.10f * static_cast<float>(Frac(pB));
        t.invA = kRadialSub / sA;
        t.invB = kRadialSub / sB;
        t.lenA = static_cast<uint32_t>(radMagA_.size());
        t.lenB = static_cast<uint32_t>(radMagB_.size());
        t.cxA = w * 0.30f; t.cyA = h * 0.30f;
        t.cxB = w * 0.70f; t.cyB = h * 0.70f;
        DispatchPolar(t);
    }

    static void RenderRgbCycle(uint32_t* dst, size_t totalPx, double elapsed, double period) {
        double p = Frac(elapsed / period);
        uint32_t c0, c1;
        double local;
        if (p < 0.2)      { c0 = 0xFFFF0000u; c1 = 0xFF00FF00u; local = p / 0.2; }
        else if (p < 0.4) { c0 = 0xFF00FF00u; c1 = 0xFF0000FFu; local = (p - 0.2) / 0.2; }
        else if (p < 0.6) { c0 = 0xFF0000FFu; c1 = 0xFFFFFFFFu; local = (p - 0.4) / 0.2; }
        else if (p < 0.8) { c0 = 0xFFFFFFFFu; c1 = 0xFF000000u; local = (p - 0.6) / 0.2; }
        else              { c0 = 0xFF000000u; c1 = 0xFFFF0000u; local = (p - 0.8) / 0.2; }
        double e = local * local * (3.0 - 2.0 * local);
        FillRowU32(dst, totalPx, LerpColor(c0, c1, e));
    }

    static void RenderStripX(uint32_t* dst, int w, int h, const std::vector<uint32_t>& strip, int offsetX) {
        FillRowFromTile(dst, strip.data(), static_cast<int>(strip.size()), w, offsetX);
        CopyFirstRowDown(dst, w, h);
    }

    static void RenderStripY(uint32_t* dst, int w, int h, const std::vector<uint32_t>& strip, int offsetY) {
        int len = static_cast<int>(strip.size());
        for (int y = 0; y < h; ++y) {
            FillRowU32(dst + static_cast<size_t>(y) * w, static_cast<size_t>(w), strip[PosMod(y + offsetY, len)]);
        }
    }

    static void RenderDiagonal(uint32_t* dst, int w, int h, const std::vector<uint32_t>& strip, int offset, bool plusY) {
        int len = static_cast<int>(strip.size());
        for (int y = 0; y < h; ++y) {
            int rowOff = plusY ? (y + offset) : (-y + offset);
            FillRowFromTile(dst + static_cast<size_t>(y) * w, strip.data(), len, w, rowOff);
        }
    }

    static void RenderTile(uint32_t* dst, int w, int h, const std::vector<uint32_t>& tile, int tw, int th, int offX, int offY) {
        int ox = PosMod(offX, tw);
        for (int y = 0; y < h; ++y) {
            int ty = PosMod(y + offY, th);
            FillRowFromTile(dst + static_cast<size_t>(y) * w, tile.data() + ty * tw, tw, w, ox);
        }
    }

    static void RenderDualLayerTile(uint32_t* dst, int w, int h,
        const std::vector<uint32_t>& bottom, const std::vector<uint32_t>& top,
        int tw, int th, int bx, int by, int tx, int ty) {
        int bOx = PosMod(bx, tw);
        int tOx = PosMod(tx, tw);
        for (int y = 0; y < h; ++y) {
            const uint32_t* rowB = bottom.data() + PosMod(y + by, th) * tw;
            const uint32_t* rowT = top.data() + PosMod(y + ty, th) * tw;
            uint32_t* out = dst + static_cast<size_t>(y) * w;
            int xB = bOx, xT = tOx;
            for (int x = 0; x < w; ++x) {
                uint32_t tc = rowT[xT];
                out[x] = tc != 0 ? tc : rowB[xB];
                if (++xB == tw) xB = 0;
                if (++xT == tw) xT = 0;
            }
        }
    }

    void RenderNoiseVertical(uint32_t* dst, int w, int h, double elapsed, double fps) {
        if (noiseLen_ != w || elapsed - lastNoiseTime_ >= 1.0 / fps || elapsed < lastNoiseTime_) {
            noiseCache_.resize(w);
            noiseLen_ = w;
            lastNoiseTime_ = elapsed;
            for (int x = 0; x < w; ++x) noiseCache_[x] = NextRgb();
        }
        std::memcpy(dst, noiseCache_.data(), static_cast<size_t>(w) * 4);
        CopyFirstRowDown(dst, w, h);
    }

    void RenderNoiseHorizontal(uint32_t* dst, int w, int h, double elapsed, double fps) {
        if (noiseLen_ != h || elapsed - lastNoiseTime_ >= 1.0 / fps || elapsed < lastNoiseTime_) {
            noiseCache_.resize(h);
            noiseLen_ = h;
            lastNoiseTime_ = elapsed;
            for (int y = 0; y < h; ++y) noiseCache_[y] = NextRgb();
        }
        for (int y = 0; y < h; ++y) {
            FillRowU32(dst + static_cast<size_t>(y) * w, static_cast<size_t>(w), noiseCache_[y]);
        }
    }

    void RenderPixelFall(uint32_t* dst, int w, int h, int offA, int offB) const {
        int lenA = static_cast<int>(pixelFallA_.size());
        int lenB = static_cast<int>(pixelFallB_.size());
        for (int y = 0; y < h; ++y) {
            uint32_t cA = pixelFallA_[PosMod(y + offA, lenA)];
            uint32_t cB = pixelFallB_[PosMod(y + offB, lenB)];
            uint32_t normal = ScreenBlendPx(cA, cB);
            uint32_t dimmed = ScreenBlendPx(0xFF000000u | ((cA & 0x00FEFEFEu) >> 1), cB);
            uint32_t* row = dst + static_cast<size_t>(y) * w;
            int m = 0;
            for (int x = 0; x < w; ++x) {
                row[x] = (m == 6) ? dimmed : normal;
                if (++m == 7) m = 0;
            }
        }
    }

    void RenderCrossGrid(uint32_t* dst, int w, int h, int offV, int offH) const {
        int pV = static_cast<int>(crossGridV_.size());
        int pH = static_cast<int>(crossGridH_.size());
        uint32_t blendedRow[54];
        for (int y = 0; y < h; ++y) {
            uint32_t vCol = crossGridV_[PosMod(y + offV, pV)];
            uint32_t* out = dst + static_cast<size_t>(y) * w;
            if (vCol == 0) {
                FillRowFromTile(out, crossGridH_.data(), pH, w, offH);
            } else {
                for (int i = 0; i < pH; ++i) blendedRow[i] = ScreenBlendPx(vCol, crossGridH_[i]);
                FillRowFromTile(out, blendedRow, pH, w, offH);
            }
        }
    }

    uint32_t NextRgb() {
        uint32_t x = rngState_;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        rngState_ = x;
        return 0xFF000000u | (x & 0x00FFFFFFu);
    }

    std::vector<uint32_t> BuildSnowNoise(int tw, int th) {
        std::vector<uint32_t> arr(static_cast<size_t>(tw) * th);
        for (auto& px : arr) {
            uint32_t c = NextRgb();
            uint32_t g = ((c >> 16) & 0xFFu) > 127 ? 0xFFu : 0x00u;
            if (((c >> 8) & 0xFFu) < 60) g = (c & 0xFFu);
            px = 0xFF000000u | (g << 16) | (g << 8) | g;
        }
        return arr;
    }

    std::vector<uint32_t> tileBw64_, tileBw32x4_, tileBw32x16_, tileBw4Bottom_, tileBw4Top_;
    std::vector<uint32_t> tileChecker48_, tileNineBlocks_, tileSnow_;
    std::vector<uint32_t> stripBlocks100_, stripBlocks10_, stripY1_, stripY2_, stripX1_, stripX2_;
    std::vector<uint32_t> stripDiag_, stripEmi_, stripSpectrum_, pixelFallA_, pixelFallB_;
    std::vector<uint32_t> crossGridV_, crossGridH_;
    std::vector<uint32_t> conicStorm_, conicSonarCW_, conicSonarCCW_, conicWarp_, conicFission_, conicRetro_;
    std::vector<uint32_t> radStorm_, radWarp_, radPlasmaA_, radPlasmaB_, radMagA_, radMagB_, radFission_, radRetro_;

    int lutW_ = 0, lutH_ = 0;
    std::vector<uint16_t> angleLut_, distLut_;

    uint32_t rngState_ = 0x13579BDFu;
    double lastNoiseTime_ = -10.0;
    std::vector<uint32_t> noiseCache_;
    int noiseLen_ = 0;

    int workerCount_ = 0;
    PTP_WORK work_ = nullptr;
    mutable PolarTask activeTask_{};
    mutable LONG activeNextBand_ = 0;
};

struct ScrWindowState {
    bool isPreview = false;
    bool isPrimary = false;
    HWND previewHwnd = nullptr;
    HPOWERNOTIFY powerNotify = nullptr;
    PatternRenderer renderer;
    HDC memDC = nullptr;
    HBITMAP dib = nullptr;
    HBITMAP oldBmp = nullptr;
    uint32_t* pixels = nullptr;
    int bufW = 0;
    int bufH = 0;
    bool hasFrame = false;
    bool paintPending = false;
    UINT refreshMs = 16;

    explicit ScrWindowState(uint32_t seed) : renderer(seed) {}
    ~ScrWindowState() { FreeDib(); }

    void FreeDib() {
        if (dib) GdiFlush();
        if (memDC) {
            if (oldBmp) SelectObject(memDC, oldBmp);
            DeleteDC(memDC);
        }
        if (dib) {
            DeleteObject(dib);
        }
        memDC = nullptr;
        dib = nullptr;
        oldBmp = nullptr;
        pixels = nullptr;
        bufW = 0;
        bufH = 0;
        hasFrame = false;
        paintPending = false;
    }

    void EnsureDib(HDC refDC, int w, int h) {
        if (!refDC || w <= 0 || h <= 0) return;
        if (dib && memDC && pixels && bufW == w && bufH == h) return;

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        HBITMAP newDib = CreateDIBSection(refDC, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!newDib || !bits) {
            if (newDib) DeleteObject(newDib);
            return;
        }

        HDC newDC = CreateCompatibleDC(refDC);
        if (!newDC) {
            DeleteObject(newDib);
            return;
        }

        HBITMAP newOld = static_cast<HBITMAP>(SelectObject(newDC, newDib));
        if (!newOld || newOld == HGDI_ERROR) {
            DeleteDC(newDC);
            DeleteObject(newDib);
            return;
        }

        FreeDib();
        memDC = newDC;
        dib = newDib;
        oldBmp = newOld;
        pixels = static_cast<uint32_t*>(bits);
        bufW = w;
        bufH = h;
        hasFrame = false;
    }
};

AppSettings g_settings;
std::vector<HWND> g_scrWindows;
LARGE_INTEGER g_qpcFreq{};
LARGE_INTEGER g_startQpc{};
bool g_paused = false;
int64_t g_pauseStartQpc = 0;
int64_t g_pauseOffsetQpc = 0;
POINT g_initMouse{};
bool g_mouseInit = false;
bool g_cursorHidden = false;
bool g_exiting = false;
bool g_displayOff = false;
uint32_t g_sharedSeed = 0;

static void EnableDpiAwareness() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        using Fn = BOOL(WINAPI*)(HANDLE);
        auto fn = reinterpret_cast<Fn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (fn && fn(reinterpret_cast<HANDLE>(static_cast<intptr_t>(-4)))) return;
    }
    SetProcessDPIAware();
}

static int GetMonitorRefreshHz(const wchar_t* deviceName) {
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(deviceName, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency >= 30) {
        return std::clamp(static_cast<int>(dm.dmDisplayFrequency), 30, 240);
    }
    return 60;
}

static double ActiveElapsedSec() {
    if (g_qpcFreq.QuadPart <= 0) return 0.0;
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    int64_t ticks = now.QuadPart - g_startQpc.QuadPart - g_pauseOffsetQpc;
    if (ticks < 0) ticks = 0;
    return static_cast<double>(ticks) / static_cast<double>(g_qpcFreq.QuadPart);
}

static void RenderFrame(ScrWindowState* s) {
    if (!s || !s->pixels || s->bufW <= 0 || s->bufH <= 0) return;
    GdiFlush();
    double elapsed = ActiveElapsedSec();
    int pool = g_settings.turboMode ? kTotalCount : kStandardCount;
    int pattern = (g_settings.fixedPatternIndex >= 0 && g_settings.fixedPatternIndex < kTotalCount)
        ? g_settings.fixedPatternIndex
        : WrapOffset(std::floor(elapsed / g_settings.switchSeconds), pool);
    try {
        s->renderer.Render(s->pixels, s->bufW, s->bufH, pattern, elapsed, g_settings.turboMode);
        s->hasFrame = true;
    } catch (const std::exception&) {
        s->hasFrame = false;
    } catch (...) {
        s->hasFrame = false;
    }
}

static void RequestExitAll() {
    if (g_exiting) return;
    g_exiting = true;
    if (g_cursorHidden) {
        ShowCursor(TRUE);
        g_cursorHidden = false;
    }
    auto copy = g_scrWindows;
    for (HWND h : copy) {
        if (IsWindow(h)) DestroyWindow(h);
    }
}

static void TogglePauseAll() {
    if (g_exiting) return;
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    g_paused = !g_paused;
    if (g_paused) {
        g_pauseStartQpc = now.QuadPart;
        if (g_cursorHidden) { ShowCursor(TRUE); g_cursorHidden = false; }
    } else {
        g_pauseOffsetQpc += now.QuadPart - g_pauseStartQpc;
        if (!g_cursorHidden) { ShowCursor(FALSE); g_cursorHidden = true; }
    }
    for (HWND h : g_scrWindows) {
        if (IsWindow(h)) InvalidateRect(h, nullptr, FALSE);
    }
}

static bool CheckMouseMovedExit() {
    if (g_settings.repairMode || g_exiting) return false;
    if (!g_mouseInit) {
        g_mouseInit = (GetCursorPos(&g_initMouse) != FALSE);
        return false;
    }
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    if (g_qpcFreq.QuadPart > 0 && now.QuadPart - g_startQpc.QuadPart > g_qpcFreq.QuadPart / 2) {
        POINT cur{};
        if (GetCursorPos(&cur) &&
            (std::abs(cur.x - g_initMouse.x) > 10 || std::abs(cur.y - g_initMouse.y) > 10)) {
            RequestExitAll();
            return true;
        }
    }
    return false;
}

static LRESULT CALLBACK ScrWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* s = reinterpret_cast<ScrWindowState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_NCCREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        case WM_CREATE: {
            if (s) {
                RECT rc{};
                GetClientRect(hwnd, &rc);
                HDC hdc = GetDC(hwnd);
                if (hdc) {
                    s->EnsureDib(hdc, rc.right - rc.left, rc.bottom - rc.top);
                    ReleaseDC(hwnd, hdc);
                }
                RenderFrame(s);
                SetTimer(hwnd, kTimerId, s->refreshMs, nullptr);
                if (!s->isPreview && s->isPrimary) {
                    s->powerNotify = RegisterPowerSettingNotification(
                        hwnd, &kGuidConsoleDisplayState, DEVICE_NOTIFY_WINDOW_HANDLE);
                }
            }
            return 0;
        }
        case WM_SIZE: {
            if (s && wParam != SIZE_MINIMIZED) {
                int w = LOWORD(lParam);
                int h = HIWORD(lParam);
                if (w > 0 && h > 0) {
                    HDC hdc = GetDC(hwnd);
                    if (hdc) {
                        s->EnsureDib(hdc, w, h);
                        ReleaseDC(hwnd, hdc);
                    }
                    if (!g_paused && !g_displayOff) {
                        RenderFrame(s);
                        InvalidateRect(hwnd, nullptr, FALSE);
                    } else {
                        s->hasFrame = false;
                    }
                }
            }
            return 0;
        }
        case WM_POWERBROADCAST: {
            if (s && !s->isPreview) {
                bool wasOff = g_displayOff;
                if (wParam == PBT_APMSUSPEND) {
                    g_displayOff = true;
                } else if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
                    g_displayOff = false;
                } else if (wParam == PBT_POWERSETTINGCHANGE && lParam) {
                    auto* pbs = reinterpret_cast<POWERBROADCAST_SETTING*>(lParam);
                    if (pbs->DataLength >= sizeof(DWORD) &&
                        std::memcmp(&pbs->PowerSetting, &kGuidConsoleDisplayState, sizeof(GUID)) == 0) {
                        DWORD state = 0;
                        std::memcpy(&state, pbs->Data, sizeof(DWORD));
                        g_displayOff = (state == 0);
                    }
                }
                if (wasOff && !g_displayOff) {
                    for (HWND h : g_scrWindows) {
                        if (!IsWindow(h)) continue;
                        auto* ws = reinterpret_cast<ScrWindowState*>(GetWindowLongPtrW(h, GWLP_USERDATA));
                        if (ws) {
                            ws->hasFrame = false;
                            ws->paintPending = false;
                        }
                        InvalidateRect(h, nullptr, FALSE);
                    }
                }
                return TRUE;
            }
            break;
        }
        case WM_DISPLAYCHANGE: {
            if (s && !s->isPreview) {
                HMONITOR hMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
                MONITORINFOEXW mi{};
                mi.cbSize = sizeof(mi);
                if (hMon && GetMonitorInfoW(hMon, &mi)) {
                    const RECT& r = mi.rcMonitor;
                    int w = r.right - r.left;
                    int h = r.bottom - r.top;
                    if (w > 0 && h > 0) {
                        SetWindowPos(hwnd, HWND_TOPMOST, r.left, r.top, w, h,
                            SWP_NOACTIVATE | SWP_SHOWWINDOW);
                        HDC hdc = GetDC(hwnd);
                        if (hdc) {
                            s->EnsureDib(hdc, w, h);
                            ReleaseDC(hwnd, hdc);
                        }
                        int hz = GetMonitorRefreshHz(mi.szDevice);
                        s->refreshMs = static_cast<UINT>(std::max(4, static_cast<int>(std::lround(1000.0 / hz))));
                        SetTimer(hwnd, kTimerId, s->refreshMs, nullptr);
                        s->hasFrame = false;
                        s->paintPending = false;
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                }
                return 0;
            }
            break;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_SETCURSOR:
            if (s && !s->isPreview && !g_paused) {
                SetCursor(nullptr);
                return TRUE;
            }
            break;
        case WM_TIMER: {
            if (!s) return 0;
            if (s->isPreview && !IsWindow(s->previewHwnd)) {
                DestroyWindow(hwnd);
                return 0;
            }
            if (!s->isPreview && CheckMouseMovedExit()) {
                return 0;
            }
            if (!g_paused && !g_displayOff) {
                if (s->paintPending && !GetUpdateRect(hwnd, nullptr, FALSE)) {
                    s->paintPending = false;
                }
                if (!s->paintPending) {
                    RECT rc{};
                    GetClientRect(hwnd, &rc);
                    int cw = rc.right - rc.left;
                    int ch = rc.bottom - rc.top;
                    if (cw > 0 && ch > 0 && (!s->pixels || !s->memDC || s->bufW != cw || s->bufH != ch)) {
                        HDC hdc = GetDC(hwnd);
                        if (hdc) {
                            s->EnsureDib(hdc, cw, ch);
                            ReleaseDC(hwnd, hdc);
                        }
                    }
                    if (s->pixels && s->memDC) {
                        RenderFrame(s);
                        s->paintPending = true;
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                }
            }
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            if (s) {
                s->paintPending = false;
                if (g_paused && !s->isPreview) {
                    RECT rc{};
                    GetClientRect(hwnd, &rc);
                    FillRect(hdc, &rc, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
                    if (s->isPrimary) {
                        HFONT hf = CreateFontW(-20, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
                        HFONT oldF = hf ? static_cast<HFONT>(SelectObject(hdc, hf)) : nullptr;
                        SetBkMode(hdc, TRANSPARENT);
                        SetTextColor(hdc, RGB(180, 200, 220));
                        const wchar_t* text = L"PAUSED\nTo resume: Space or Left Click\nTo exit: ESC or Right Click";
                        RECT calc = rc;
                        DrawTextW(hdc, text, -1, &calc, DT_CALCRECT | DT_CENTER);
                        int th = calc.bottom - calc.top;
                        RECT draw = rc;
                        draw.top = rc.top + ((rc.bottom - rc.top) - th) / 2;
                        DrawTextW(hdc, text, -1, &draw, DT_CENTER);
                        if (hf) {
                            if (oldF) SelectObject(hdc, oldF);
                            DeleteObject(hf);
                        }
                    }
                } else {
                    if (!s->pixels || !s->memDC) {
                        RECT rc{};
                        GetClientRect(hwnd, &rc);
                        s->EnsureDib(hdc, rc.right - rc.left, rc.bottom - rc.top);
                    }
                    if (!s->hasFrame) RenderFrame(s);
                    if (s->memDC && s->bufW > 0 && s->bufH > 0) {
                        BitBlt(hdc, 0, 0, s->bufW, s->bufH, s->memDC, 0, 0, SRCCOPY);
                    }
                }
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (s && !s->isPreview) {
                if (g_settings.repairMode) {
                    if (wParam == VK_ESCAPE) RequestExitAll();
                    else if (wParam == VK_SPACE || wParam == 'P') TogglePauseAll();
                } else {
                    RequestExitAll();
                }
                return 0;
            }
            break;
        case WM_LBUTTONDOWN:
            if (s && !s->isPreview) {
                if (g_settings.repairMode) TogglePauseAll();
                else RequestExitAll();
                return 0;
            }
            break;
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN:
            if (s && !s->isPreview) {
                RequestExitAll();
                return 0;
            }
            break;
        case WM_MOUSEMOVE:
            if (s && !s->isPreview) {
                CheckMouseMovedExit();
                return 0;
            }
            break;
        case WM_CLOSE:
            if (s && s->isPreview) DestroyWindow(hwnd);
            else RequestExitAll();
            return 0;
        case WM_DESTROY: {
            KillTimer(hwnd, kTimerId);
            if (s && s->powerNotify) {
                UnregisterPowerSettingNotification(s->powerNotify);
                s->powerNotify = nullptr;
            }
            auto it = std::find(g_scrWindows.begin(), g_scrWindows.end(), hwnd);
            if (it != g_scrWindows.end()) g_scrWindows.erase(it);
            delete s;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            if (g_scrWindows.empty()) {
                if (g_cursorHidden) { ShowCursor(TRUE); g_cursorHidden = false; }
                PostQuitMessage(0);
            }
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

struct EnumMonCtx {
    HINSTANCE hInst;
    int index;
};

static BOOL CALLBACK MonitorEnumProc(HMONITOR hMon, HDC, LPRECT, LPARAM lParam) {
    auto* ctx = reinterpret_cast<EnumMonCtx*>(lParam);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hMon, &mi)) return TRUE;

    const RECT& r = mi.rcMonitor;
    int w = r.right - r.left;
    int h = r.bottom - r.top;

    auto* st = new ScrWindowState(g_sharedSeed);
    st->isPreview = false;
    st->isPrimary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0 || ctx->index == 0;
    int hz = GetMonitorRefreshHz(mi.szDevice);
    st->refreshMs = static_cast<UINT>(std::max(4, static_cast<int>(std::lround(1000.0 / hz))));
    ctx->index++;

    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kScrClass,
        L"",
        WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
        r.left, r.top, w, h,
        nullptr, nullptr, ctx->hInst, st);
    if (!hwnd) {
        delete st;
        return TRUE;
    }
    g_scrWindows.push_back(hwnd);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    return TRUE;
}

static bool RegisterScrClass(HINSTANCE hInst) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = ScrWndProc;
    wc.hInstance = hInst;
    wc.hCursor = nullptr;
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kScrClass;
    return RegisterClassExW(&wc) != 0;
}

static int RunScreenSaver(HINSTANCE hInst) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\FixBurnInScr_Mutex");
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (mutex) CloseHandle(mutex);
        return 0;
    }

    g_paused = false;
    g_pauseStartQpc = 0;
    g_pauseOffsetQpc = 0;
    g_exiting = false;
    g_displayOff = false;

    timeBeginPeriod(1);
    QueryPerformanceFrequency(&g_qpcFreq);
    QueryPerformanceCounter(&g_startQpc);
    g_sharedSeed = static_cast<uint32_t>(GetTickCount64());
    g_mouseInit = (GetCursorPos(&g_initMouse) != FALSE);

    if (!RegisterScrClass(hInst)) {
        timeEndPeriod(1);
        CloseHandle(mutex);
        return 1;
    }

    ShowCursor(FALSE);
    g_cursorHidden = true;

    EnumMonCtx ctx{ hInst, 0 };
    EnumDisplayMonitors(nullptr, nullptr, MonitorEnumProc, reinterpret_cast<LPARAM>(&ctx));

    if (!g_scrWindows.empty()) {
        SetForegroundWindow(g_scrWindows[0]);
        SetFocus(g_scrWindows[0]);
    } else {
        if (g_cursorHidden) { ShowCursor(TRUE); g_cursorHidden = false; }
        timeEndPeriod(1);
        CloseHandle(mutex);
        return 0;
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    timeEndPeriod(1);
    CloseHandle(mutex);
    return 0;
}

static int RunPreview(HINSTANCE hInst, HWND previewHwnd) {
    if (!previewHwnd || !IsWindow(previewHwnd)) return 0;
    if (!RegisterScrClass(hInst)) return 1;

    g_paused = false;
    g_pauseStartQpc = 0;
    g_pauseOffsetQpc = 0;
    g_exiting = false;
    g_displayOff = false;

    QueryPerformanceFrequency(&g_qpcFreq);
    QueryPerformanceCounter(&g_startQpc);

    RECT rc{};
    GetClientRect(previewHwnd, &rc);
    int w = std::max(1, static_cast<int>(rc.right - rc.left));
    int h = std::max(1, static_cast<int>(rc.bottom - rc.top));

    auto* st = new ScrWindowState(static_cast<uint32_t>(GetTickCount64()));
    st->isPreview = true;
    st->isPrimary = true;
    st->previewHwnd = previewHwnd;
    st->refreshMs = 33;

    HWND hwnd = CreateWindowExW(
        0,
        kScrClass,
        L"",
        WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
        0, 0, w, h,
        previewHwnd, nullptr, hInst, st);
    if (!hwnd) {
        delete st;
        return 1;
    }
    g_scrWindows.push_back(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

enum CtrlId {
    kIdMode = 101,
    kIdPattern = 102,
    kIdInterval = 103,
    kIdRepair = 104,
    kIdWarn = 105
};

struct CfgState {
    HWND cbMode = nullptr;
    HWND cbPattern = nullptr;
    HWND edInterval = nullptr;
    HWND chkRepair = nullptr;
    HFONT font = nullptr;
    HFONT fontBold = nullptr;
    bool done = false;
};

static int ScaleDpi(int px, UINT dpi) {
    return MulDiv(px, static_cast<int>(dpi), 96);
}

static LRESULT CALLBACK CfgWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* c = reinterpret_cast<CfgState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_NCCREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        case WM_CREATE: {
            UINT dpi = 96;
            HDC hdc = GetDC(hwnd);
            if (hdc) {
                dpi = static_cast<UINT>(GetDeviceCaps(hdc, LOGPIXELSY));
                ReleaseDC(hwnd, hdc);
                if (dpi == 0) dpi = 96;
            }
            auto S = [dpi](int v) { return ScaleDpi(v, dpi); };

            c->font = CreateFontW(-S(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            c->fontBold = CreateFontW(-S(13), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");

            auto AddCtrl = [&](DWORD ex, const wchar_t* cls, const wchar_t* txt, DWORD style,
                int x, int y, int w, int h, int id, HFONT f) -> HWND {
                HWND hw = CreateWindowExW(ex, cls, txt, WS_CHILD | WS_VISIBLE | style,
                    S(x), S(y), S(w), S(h), hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(id)), nullptr, nullptr);
                if (f) SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
                return hw;
            };

            AddCtrl(0, L"STATIC", L"FixBurnIn Screensaver (28 Patterns)",
                0, 16, 14, 400, 22, 0, c->fontBold);

            AddCtrl(0, L"STATIC", L"Mode:", 0, 16, 52, 130, 22, 0, c->font);
            c->cbMode = AddCtrl(0, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP,
                152, 48, 260, 160, kIdMode, c->font);
            SendMessageW(c->cbMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Standard Mode (20 patterns)"));
            SendMessageW(c->cbMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Turbo Deep Mode (28 patterns, ~2x faster)"));
            SendMessageW(c->cbMode, CB_SETCURSEL, g_settings.turboMode ? 1 : 0, 0);

            AddCtrl(0, L"STATIC", L"Pattern:", 0, 16, 88, 130, 22, 0, c->font);
            c->cbPattern = AddCtrl(0, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                152, 84, 260, 280, kIdPattern, c->font);
            SendMessageW(c->cbPattern, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Cycle through all patterns"));
            for (const auto* name : kPatternNames) {
                SendMessageW(c->cbPattern, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
            }
            int selPat = (g_settings.fixedPatternIndex >= 0 && g_settings.fixedPatternIndex < kTotalCount)
                ? g_settings.fixedPatternIndex + 1 : 0;
            SendMessageW(c->cbPattern, CB_SETCURSEL, selPat, 0);

            AddCtrl(0, L"STATIC", L"Switch Interval (s):", 0, 16, 124, 130, 22, 0, c->font);
            wchar_t numBuf[32]{};
            swprintf_s(numBuf, L"%d", g_settings.switchSeconds);
            c->edInterval = AddCtrl(WS_EX_CLIENTEDGE, L"EDIT", numBuf, ES_NUMBER | WS_TABSTOP,
                152, 120, 72, 24, kIdInterval, c->font);
            AddCtrl(0, L"STATIC", L"(1 - 300)", 0, 232, 124, 80, 22, 0, c->font);

            c->chkRepair = AddCtrl(0, L"BUTTON",
                L"Repair mode (ignore mouse movement; Space/Left click pauses, ESC/Right click exits)",
                BS_AUTOCHECKBOX | BS_MULTILINE | WS_TABSTOP,
                16, 158, 396, 38, kIdRepair, c->font);
            SendMessageW(c->chkRepair, BM_SETCHECK, g_settings.repairMode ? BST_CHECKED : BST_UNCHECKED, 0);

            AddCtrl(0, L"STATIC",
                L"Warning: Contains rapidly flashing imagery. Not recommended for photosensitive viewers.",
                0, 16, 204, 396, 34, kIdWarn, c->font);

            AddCtrl(0, L"BUTTON", L"Save", BS_DEFPUSHBUTTON | WS_TABSTOP,
                228, 248, 88, 30, IDOK, c->font);
            AddCtrl(0, L"BUTTON", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP,
                324, 248, 88, 30, IDCANCEL, c->font);

            return 0;
        }
        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            HWND ctl = reinterpret_cast<HWND>(lParam);
            SetBkMode(hdc, TRANSPARENT);
            if (GetDlgCtrlID(ctl) == kIdWarn) {
                SetTextColor(hdc, RGB(150, 75, 0));
            } else {
                SetTextColor(hdc, GetSysColor(COLOR_BTNTEXT));
            }
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
        }
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id == IDOK && c) {
                g_settings.turboMode = SendMessageW(c->cbMode, CB_GETCURSEL, 0, 0) == 1;
                LRESULT p = SendMessageW(c->cbPattern, CB_GETCURSEL, 0, 0);
                g_settings.fixedPatternIndex = (p <= 0) ? -1 : static_cast<int>(p - 1);
                wchar_t buf[32]{};
                GetWindowTextW(c->edInterval, buf, 32);
                int sec = static_cast<int>(wcstol(buf, nullptr, 10));
                g_settings.switchSeconds = std::clamp(sec > 0 ? sec : 10, 1, 300);
                g_settings.repairMode = SendMessageW(c->chkRepair, BM_GETCHECK, 0, 0) == BST_CHECKED;
                SaveSettings(g_settings);
                DestroyWindow(hwnd);
                return 0;
            }
            if (id == IDCANCEL) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            if (c) {
                if (c->font) DeleteObject(c->font);
                if (c->fontBold) DeleteObject(c->fontBold);
                c->done = true;
            }
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static int RunSettings(HINSTANCE hInst, HWND ownerHwnd) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = CfgWndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    wc.lpszClassName = kCfgClass;
    RegisterClassExW(&wc);

    UINT dpi = 96;
    HDC scrDC = GetDC(nullptr);
    if (scrDC) {
        dpi = static_cast<UINT>(GetDeviceCaps(scrDC, LOGPIXELSY));
        ReleaseDC(nullptr, scrDC);
        if (dpi == 0) dpi = 96;
    }

    RECT rc{ 0, 0, ScaleDpi(430, dpi), ScaleDpi(294, dpi) };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectEx(&rc, style, FALSE, 0);
    int winW = rc.right - rc.left;
    int winH = rc.bottom - rc.top;

    RECT base{};
    if (ownerHwnd && IsWindow(ownerHwnd)) GetWindowRect(ownerHwnd, &base);
    else SystemParametersInfoW(SPI_GETWORKAREA, 0, &base, 0);
    int posX = base.left + ((base.right - base.left) - winW) / 2;
    int posY = base.top + ((base.bottom - base.top) - winH) / 2;

    CfgState state{};
    bool disabledOwner = false;
    if (ownerHwnd && IsWindow(ownerHwnd) && IsWindowEnabled(ownerHwnd)) {
        EnableWindow(ownerHwnd, FALSE);
        disabledOwner = true;
    }

    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME,
        kCfgClass,
        L"Burn-In Fixer — Settings",
        style,
        posX, posY, winW, winH,
        ownerHwnd, nullptr, hInst, &state);

    if (hwnd) {
        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (!IsDialogMessageW(hwnd, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
    }

    if (disabledOwner && IsWindow(ownerHwnd)) {
        EnableWindow(ownerHwnd, TRUE);
        SetForegroundWindow(ownerHwnd);
    }
    return 0;
}

static HWND ParseHwndArg(const wchar_t* s) {
    if (!s || !*s) return nullptr;
    unsigned long long val = wcstoull(s, nullptr, 10);
    return reinterpret_cast<HWND>(static_cast<uintptr_t>(val));
}

}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    EnableDpiAwareness();
    g_settings = LoadSettings();

    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    wchar_t mode = L'c';
    HWND hwndArg = nullptr;

    if (argv && argc > 1 && argv[1][0] != L'\0') {
        const wchar_t* a1 = argv[1];
        if (a1[0] == L'/' || a1[0] == L'-') {
            mode = static_cast<wchar_t>(towlower(a1[1]));
            const wchar_t* rest = a1 + 2;
            if (*rest == L':' || *rest == L' ') ++rest;
            if (*rest != L'\0') hwndArg = ParseHwndArg(rest);
            else if (argc > 2) hwndArg = ParseHwndArg(argv[2]);
        }
    }
    if (argv) LocalFree(argv);

    if (mode == L's') return RunScreenSaver(hInstance);
    if (mode == L'p') return RunPreview(hInstance, hwndArg);
    return RunSettings(hInstance, hwndArg);
}