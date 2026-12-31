// ===== NyxFiveM — painel GDI com diagnóstico =====
#include <Windows.h>
#include <TlHelp32.h>
#include <winreg.h>
#include <shlobj.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")

// ================== MATH ==================
struct Vec3 { float x, y, z; };
static inline float Len(const Vec3& v) { return std::sqrt(v.x*v.x + v.y*v.y + v.z*v.z); }
static inline Vec3 Sub(const Vec3& a, const Vec3& b) { return { a.x-b.x, a.y-b.y, a.z-b.z }; }
static inline float NormAng(float a) {
    while (a > 180.f) a -= 360.f;
    while (a < -180.f) a += 360.f;
    return a;
}
static inline Vec3 CalcAngle(const Vec3& src, const Vec3& dst) {
    Vec3 d = Sub(dst, src);
    float hyp = std::sqrt(d.x*d.x + d.y*d.y);
    return { -std::atan2(d.z, hyp) * 57.2957795f, std::atan2(d.y, d.x) * 57.2957795f, 0.f };
}

// ================== OFFSETS GTA V b3258 ==================
// Ajuste se o FiveM atualizar. Estes sao da build b3258 (a do seu print).
namespace Off {
    constexpr uintptr_t WorldPtr    = 0x0259B840;
    constexpr uintptr_t LocalPlayer = 0x0259B858;
    constexpr uintptr_t Health      = 0x280;
    constexpr uintptr_t Armor       = 0x2E0;
    constexpr uintptr_t Pos         = 0x90;
    constexpr uintptr_t Vel         = 0x300;
    constexpr uintptr_t ViewAngles  = 0x20;
    constexpr uintptr_t WeaponMgr   = 0x10B8;
    constexpr uintptr_t Ammo        = 0x78;
    constexpr uintptr_t Recoil      = 0x2F4;
}

// ================== MEM ==================
class Mem {
public:
    HANDLE hProc = nullptr;
    DWORD pid = 0;
    uintptr_t base = 0;
    std::wstring procName;
    std::string lastError;

    bool EnableDebugPrivilege() {
        HANDLE hToken;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken))
            return false;
        TOKEN_PRIVILEGES tp{};
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        LookupPrivilegeValueW(nullptr, SE_DEBUG_NAME, &tp.Privileges[0].Luid);
        bool ok = AdjustTokenPrivileges(hToken, FALSE, &tp, sizeof(tp), nullptr, nullptr) != 0;
        CloseHandle(hToken);
        return ok;
    }

    bool Attach() {
        EnableDebugPrivilege();
        const wchar_t* names[] = { L"FiveM_GTAProcess.exe", L"GTA5.exe", L"FiveM.exe" };
        for (auto n : names) {
            if (AttachByName(n)) return true;
        }
        lastError = "processo FiveM/GTA5 nao encontrado";
        return false;
    }

    bool AttachByName(const wchar_t* n) {
        HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (s == INVALID_HANDLE_VALUE) return false;
        PROCESSENTRY32W pe{ sizeof(pe) };
        bool found = false;
        if (Process32FirstW(s, &pe)) {
            do {
                if (_wcsicmp(pe.szExeFile, n) == 0) { pid = pe.th32ProcessID; found = true; break; }
            } while (Process32NextW(s, &pe));
        }
        CloseHandle(s);
        if (!found) return false;

        hProc = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
        if (!hProc) {
            lastError = "OpenProcess falhou (rode como Administrador)";
            return false;
        }

        HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        MODULEENTRY32W me{ sizeof(me) };
        if (Module32FirstW(ms, &me)) base = (uintptr_t)me.modBaseAddr;
        CloseHandle(ms);

        if (base == 0) {
            lastError = "base do modulo nao encontrada";
            return false;
        }
        procName = n;
        return true;
    }

    void Detach() { if (hProc) CloseHandle(hProc); hProc = nullptr; }

    template<typename T> T Read(uintptr_t a) {
        T v{}; ReadProcessMemory(hProc, (LPCVOID)a, &v, sizeof(T), nullptr); return v;
    }
    template<typename T> bool Write(uintptr_t a, const T& v) {
        return WriteProcessMemory(hProc, (LPVOID)a, &v, sizeof(T), nullptr) != 0;
    }
};

// ================== CONFIGS ==================
struct AimbotCfg { bool enabled = true, silent = true; float fov = 120.f, smooth = 0.35f; int key = VK_LBUTTON; };
struct EspCfg    { bool enabled = true, box = true, health = true, dist = true; };
struct MiscCfg   { bool godMode = false, infiniteAmmo = false, noRecoil = false, rapidFire = false, speedHack = false, superJump = false; float speedMul = 1.5f; };
struct ZaralhoCfg{ bool enabled = false, teleportAll = false, freezeEnemies = false, instantKill = false, gravityChaos = false; float chaosForce = 500.f; int hotkey = VK_F6; };

static bool g_running = true;
static AimbotCfg  g_aim{};
static EspCfg     g_esp{};
static MiscCfg    g_misc{};
static ZaralhoCfg g_zar{};
static std::string g_status = "iniciando...";
static uintptr_t g_local = 0;
static size_t g_pedCount = 0;

static uintptr_t GetLocalPlayer(Mem& m) { return m.Read<uintptr_t>(m.base + Off::LocalPlayer); }
static uintptr_t GetWorld(Mem& m) { return m.Read<uintptr_t>(m.base + Off::WorldPtr); }

static std::vector<uintptr_t> GetPedList(Mem& m) {
    std::vector<uintptr_t> out;
    uintptr_t world = GetWorld(m);
    if (!world) return out;
    uintptr_t pedList = m.Read<uintptr_t>(world + 0x8);
    if (!pedList) return out;
    uintptr_t pedPtr = m.Read<uintptr_t>(pedList + 0x10);
    if (!pedPtr) return out;
    for (int i = 0; i < 128; ++i) {
        uintptr_t e = m.Read<uintptr_t>(pedPtr + i * 0x8);
        if (e) out.push_back(e);
    }
    return out;
}

static void TickAimbot(Mem& m, uintptr_t local, const std::vector<uintptr_t>& ents) {
    if (!g_aim.enabled || !local) return;
    Vec3 lp = m.Read<Vec3>(local + Off::Pos);
    Vec3 la = m.Read<Vec3>(local + Off::ViewAngles);
    float best = g_aim.fov; Vec3 bestAng{}; bool found = false;
    for (auto e : ents) {
        if (!e || e == local) continue;
        if ((float)m.Read<int>(e + Off::Health) <= 0.f) continue;
        Vec3 pos = m.Read<Vec3>(e + Off::Pos);
        Vec3 head{ pos.x, pos.y, pos.z + 0.75f };
        Vec3 ang = CalcAngle(lp, head);
        float d = std::sqrt(NormAng(ang.x-la.x)*NormAng(ang.x-la.x) + NormAng(ang.y-la.y)*NormAng(ang.y-la.y));
        if (d < best) { best = d; bestAng = ang; found = true; }
    }
    if (!found) return;
    if (g_aim.silent) {
        if (GetAsyncKeyState(g_aim.key) & 0x8000) m.Write<Vec3>(local + Off::ViewAngles, bestAng);
    } else {
        Vec3 c = la;
        c.x += NormAng(bestAng.x-c.x)*g_aim.smooth;
        c.y += NormAng(bestAng.y-c.y)*g_aim.smooth;
        m.Write<Vec3>(local + Off::ViewAngles, c);
    }
}

static void TickMisc(Mem& m, uintptr_t local) {
    if (!local) return;
    if (g_misc.godMode) {
        m.Write<int>(local + Off::Health, 200);
        m.Write<int>(local + Off::Armor, 100);
    }
    uintptr_t wm = m.Read<uintptr_t>(local + Off::WeaponMgr);
    if (wm) {
        if (g_misc.infiniteAmmo) m.Write<int>(wm + Off::Ammo, 999);
        if (g_misc.rapidFire)    m.Write<float>(wm + Off::Ammo, 0.001f);
        if (g_misc.noRecoil)     m.Write<Vec3>(local + Off::Recoil, {0,0,0});
    }
}

static void TickZaralho(Mem& m, uintptr_t local, const std::vector<uintptr_t>& ents) {
    if (!g_zar.enabled || !local) return;
    if (!(GetAsyncKeyState(g_zar.hotkey) & 0x8000)) return;
    Vec3 mp = m.Read<Vec3>(local + Off::Pos);
    for (auto e : ents) {
        if (!e || e == local) continue;
        if (g_zar.teleportAll) m.Write<Vec3>(e + Off::Pos, { mp.x+2.f, mp.y, mp.z });
        if (g_zar.freezeEnemies) m.Write<Vec3>(e + Off::Vel, {0,0,0});
        if (g_zar.instantKill) m.Write<int>(e + Off::Health, 0);
    }
}

// ================== UI GDI ==================
struct UIState { int tab = 0; RECT btns[16]{}; int btnCount = 0; };

static void DrawCheck(HDC dc, int x, int y, bool& val, const char* label) {
    RECT r{ x, y, x+16, y+16 };
    HBRUSH bg = CreateSolidBrush(val ? RGB(60,120,220) : RGB(40,40,50));
    FillRect(dc, &r, bg); DeleteObject(bg);
    FrameRect(dc, &r, (HBRUSH)GetStockObject(WHITE_BRUSH));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(230,230,240));
    TextOutA(dc, x+24, y, label, (int)strlen(label));
}

static void DrawButton(HDC dc, UIState& ui, int x, int y, int w, int h, const char* label, COLORREF col) {
    RECT r{ x, y, x+w, y+h };
    HBRUSH bg = CreateSolidBrush(col);
    FillRect(dc, &r, bg); DeleteObject(bg);
    FrameRect(dc, &r, (HBRUSH)GetStockObject(WHITE_BRUSH));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255,255,255));
    DrawTextA(dc, label, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (ui.btnCount < 16) ui.btns[ui.btnCount++] = r;
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    static UIState* g_ui = nullptr;
    if (m == WM_CREATE) { g_ui = new UIState(); return 0; }
    if (m == WM_DESTROY) { PostQuitMessage(0); g_running = false; return 0; }
    if (m == WM_PAINT && g_ui) {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        RECT rc; GetClientRect(h, &rc);
        HBRUSH bg = CreateSolidBrush(RGB(15,15,20));
        FillRect(dc, &rc, bg); DeleteObject(bg);

        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(140,190,255));
        TextOutA(dc, 16, 12, "nyx // fivem", 12);
        SetTextColor(dc, RGB(150,150,160));
        TextOutA(dc, 16, 30, "shadow that learned to talk", 27);

        // Diagnostico no topo
        char diag[256];
        snprintf(diag, sizeof(diag), "local: 0x%llX | peds: %zu | %s",
                 (unsigned long long)g_local, g_pedCount, g_status.c_str());
        SetTextColor(dc, g_local ? RGB(120,220,120) : RGB(220,120,120));
        TextOutA(dc, 16, 50, diag, (int)strlen(diag));

        const char* tabs[] = { "aimbot", "esp", "misc", "zaralho" };
        for (int i = 0; i < 4; ++i) {
            RECT tr{ 16 + i*95, 80, 16 + i*95 + 90, 108 };
            HBRUSH tb = CreateSolidBrush(g_ui->tab == i ? RGB(45,60,110) : RGB(30,30,40));
            FillRect(dc, &tr, tb); DeleteObject(tb);
            FrameRect(dc, &tr, (HBRUSH)GetStockObject(WHITE_BRUSH));
            SetTextColor(dc, RGB(230,230,240));
            DrawTextA(dc, tabs[i], -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }

        int y = 130; g_ui->btnCount = 0;
        if (g_ui->tab == 0) {
            DrawCheck(dc, 20, y, g_aim.enabled, "enabled"); y += 28;
            DrawCheck(dc, 20, y, g_aim.silent, "silent aim"); y += 28;
            char buf[64]; snprintf(buf, sizeof(buf), "fov: %.0f (F1/F2)", g_aim.fov); TextOutA(dc, 20, y, buf, (int)strlen(buf)); y += 24;
            snprintf(buf, sizeof(buf), "smooth: %.2f (F3/F4)", g_aim.smooth); TextOutA(dc, 20, y, buf, (int)strlen(buf));
        } else if (g_ui->tab == 1) {
            DrawCheck(dc, 20, y, g_esp.enabled, "enabled"); y += 28;
            DrawCheck(dc, 20, y, g_esp.box, "box"); y += 28;
            DrawCheck(dc, 20, y, g_esp.health, "health bar"); y += 28;
            DrawCheck(dc, 20, y, g_esp.dist, "distance"); y += 28;
            SetTextColor(dc, RGB(160,160,170));
            TextOutA(dc, 20, y, "(ESP em overlay: use modo janela)", 35);
        } else if (g_ui->tab == 2) {
            DrawCheck(dc, 20, y, g_misc.godMode, "god mode"); y += 28;
            DrawCheck(dc, 20, y, g_misc.infiniteAmmo, "infinite ammo"); y += 28;
            DrawCheck(dc, 20, y, g_misc.noRecoil, "no recoil"); y += 28;
            DrawCheck(dc, 20, y, g_misc.rapidFire, "rapid fire"); y += 28;
            DrawCheck(dc, 20, y, g_misc.speedHack, "speed hack"); y += 28;
            DrawCheck(dc, 20, y, g_misc.superJump, "super jump"); y += 28;
        } else if (g_ui->tab == 3) {
            DrawCheck(dc, 20, y, g_zar.enabled, "enabled (F6)"); y += 28;
            DrawCheck(dc, 20, y, g_zar.teleportAll, "teleport all"); y += 28;
            DrawCheck(dc, 20, y, g_zar.freezeEnemies, "freeze enemies"); y += 28;
            DrawCheck(dc, 20, y, g_zar.instantKill, "instant kill"); y += 28;
            DrawCheck(dc, 20, y, g_zar.gravityChaos, "gravity chaos"); y += 28;
        }

        SetTextColor(dc, RGB(120,120,130));
        TextOutA(dc, 20, rc.bottom - 20, "F1/F2=fov  F3/F4=smooth  F6=zaralho  END=fechar", 48);
        EndPaint(h, &ps);
        return 0;
    }
    if (m == WM_LBUTTONDOWN && g_ui) {
        int mx = LOWORD(l), my = HIWORD(l);
        for (int i = 0; i < 4; ++i) {
            RECT tr{ 16 + i*95, 80, 16 + i*95 + 90, 108 };
            if (PtInRect(&tr, POINT{ mx, my })) { g_ui->tab = i; InvalidateRect(h, nullptr, TRUE); return 0; }
        }
        auto hit = [&](int yy, int hh) { return mx >= 16 && mx <= 400 && my >= yy && my <= yy+hh; };
        if (g_ui->tab == 0) {
            if (hit(130, 28)) g_aim.enabled = !g_aim.enabled;
            if (hit(158, 28)) g_aim.silent = !g_aim.silent;
        } else if (g_ui->tab == 1) {
            if (hit(130, 28)) g_esp.enabled = !g_esp.enabled;
            if (hit(158, 28)) g_esp.box = !g_esp.box;
            if (hit(186, 28)) g_esp.health = !g_esp.health;
            if (hit(214, 28)) g_esp.dist = !g_esp.dist;
        } else if (g_ui->tab == 2) {
            if (hit(130, 28)) g_misc.godMode = !g_misc.godMode;
            if (hit(158, 28)) g_misc.infiniteAmmo = !g_misc.infiniteAmmo;
            if (hit(186, 28)) g_misc.noRecoil = !g_misc.noRecoil;
            if (hit(214, 28)) g_misc.rapidFire = !g_misc.rapidFire;
            if (hit(242, 28)) g_misc.speedHack = !g_misc.speedHack;
            if (hit(270, 28)) g_misc.superJump = !g_misc.superJump;
        } else if (g_ui->tab == 3) {
            if (hit(130, 28)) g_zar.enabled = !g_zar.enabled;
            if (hit(158, 28)) g_zar.teleportAll = !g_zar.teleportAll;
            if (hit(186, 28)) g_zar.freezeEnemies = !g_zar.freezeEnemies;
            if (hit(214, 28)) g_zar.instantKill = !g_zar.instantKill;
            if (hit(242, 28)) g_zar.gravityChaos = !g_zar.gravityChaos;
        }
        InvalidateRect(h, nullptr, TRUE);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR, int) {
    Mem mem;
    if (!mem.Attach()) {
        std::wstring msg = L"Nao consegui conectar:\n";
        msg += std::wstring(mem.lastError.begin(), mem.lastError.end());
        msg += L"\n\nAbra o FiveM primeiro e rode este programa como Administrador.";
        MessageBoxW(nullptr, msg.c_str(), L"Nyx - erro", MB_OK | MB_ICONERROR);
        return 1;
    }
    g_status = "conectado em " + std::string(mem.procName.begin(), mem.procName.end());

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = WndProc; wc.hInstance = hi;
    wc.lpszClassName = L"NyxGdiClass";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);

    RECT rc{ 0, 0, 700, 450 };
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowExW(0, L"NyxGdiClass", L"Nyx // FiveM Panel",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT,
        rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, hi, nullptr);
    if (!hwnd) return 1;

    ShowWindow(hwnd, SW_SHOW); UpdateWindow(hwnd);

    MSG msg{};
    while (g_running) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg); DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) g_running = false;
        }
        if (!g_running) break;

        if (GetAsyncKeyState(VK_END) & 1) g_running = false;
        if (GetAsyncKeyState(VK_F6)  & 1) g_zar.enabled = !g_zar.enabled;
        if (GetAsyncKeyState(VK_F1)  & 1) g_aim.fov = (g_aim.fov > 10.f) ? g_aim.fov - 10.f : 10.f;
        if (GetAsyncKeyState(VK_F2)  & 1) g_aim.fov += 10.f;
        if (GetAsyncKeyState(VK_F3)  & 1) g_aim.smooth = (g_aim.smooth > 0.05f) ? g_aim.smooth - 0.05f : 0.05f;
        if (GetAsyncKeyState(VK_F4)  & 1) g_aim.smooth += 0.05f;

        g_local = GetLocalPlayer(mem);
        auto ents = GetPedList(mem);
        g_pedCount = ents.size();

        TickAimbot(mem, g_local, ents);
        TickMisc(mem, g_local);
        TickZaralho(mem, g_local, ents);

        InvalidateRect(hwnd, nullptr, FALSE);
        Sleep(16);
    }

    DestroyWindow(hwnd);
    mem.Detach();
    return 0;
}
