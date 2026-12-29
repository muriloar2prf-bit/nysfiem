// ===== NyxFiveM — painel GDI puro (funciona em qualquer PC) =====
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

// ================== OFFSETS GTA V / FiveM ==================
namespace Off {
    constexpr uintptr_t WorldPtr    = 0x0258C5F8;
    constexpr uintptr_t LocalPlayer = 0x0258C610;
    constexpr uintptr_t Health      = 0x280;
    constexpr uintptr_t Armor       = 0x2E0;
    constexpr uintptr_t Pos         = 0x90;
    constexpr uintptr_t Vel         = 0x300;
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

    bool Attach() {
        const wchar_t* names[] = { L"FiveM_GTAProcess.exe", L"FiveM.exe", L"GTA5.exe" };
        for (auto n : names) if (AttachByName(n)) { procName = n; return true; }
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
        if (!hProc) return false;
        HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        MODULEENTRY32W me{ sizeof(me) };
        if (Module32FirstW(ms, &me)) base = (uintptr_t)me.modBaseAddr;
        CloseHandle(ms);
        return base != 0;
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
struct AimbotCfg {
    bool enabled = true, silent = true;
    float fov = 120.f, smooth = 0.35f;
    int key = VK_LBUTTON;
};
struct EspCfg {
    bool enabled = true, box = true, health = true, dist = true;
};
struct MiscCfg {
    bool godMode = false, infiniteAmmo = false, noRecoil = false;
    bool rapidFire = false, speedHack = false, superJump = false;
    float speedMul = 1.5f;
};
struct ZaralhoCfg {
    bool enabled = false, teleportAll = false, freezeEnemies = false;
    bool instantKill = false, gravityChaos = false;
    float chaosForce = 500.f; int hotkey = VK_F6;
};

static bool g_running = true;
static AimbotCfg  g_aim{};
static EspCfg     g_esp{};
static MiscCfg    g_misc{};
static ZaralhoCfg g_zar{};
static std::string g_status = "conectado";

// ================== UTIL ==================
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

// ================== FEATURES ==================
static void TickAimbot(Mem& m, uintptr_t local, const std::vector<uintptr_t>& ents) {
    if (!g_aim.enabled || !local) return;
    Vec3 lp = m.Read<Vec3>(local + Off::Pos);
    Vec3 la = m.Read<Vec3>(local + 0x20);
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
        if (GetAsyncKeyState(g_aim.key) & 0x8000) m.Write<Vec3>(local + 0x20, bestAng);
    } else {
        Vec3 c = la;
        c.x += NormAng(bestAng.x-c.x)*g_aim.smooth;
        c.y += NormAng(bestAng.y-c.y)*g_aim.smooth;
        m.Write<Vec3>(local + 0x20, c);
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
    if (g_misc.speedHack) {
        float cur = m.Read<float>(local + 0x320);
        m.Write<float>(local + 0x320, cur * g_misc.speedMul);
    }
    if (g_misc.superJump) m.Write<float>(local + 0x330, 5.0f);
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
        if (g_zar.gravityChaos) m.Write<float>(e + 0x340, g_zar.chaosForce);
    }
}

// ================== BYPASS / CLEANER ==================
static std::string RandomGUID() {
    std::random_device rd; std::mt19937 g(rd()); std::uniform_int_distribution<int> d(0,15);
    const char* h = "0123456789abcdef"; std::string s;
    for (int i = 0; i < 32; ++i) s += h[d(g)];
    return s.substr(0,8)+"-"+s.substr(8,4)+"-"+s.substr(12,4)+"-"+s.substr(16,4)+"-"+s.substr(20,12);
}
static void RunSpoofer() {
    HKEY hk;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Cryptography", 0, KEY_ALL_ACCESS, &hk) == ERROR_SUCCESS) {
        std::string g = RandomGUID();
        RegSetValueExA(hk, "MachineGuid", 0, REG_SZ, (const BYTE*)g.c_str(), (DWORD)g.size()+1);
        RegCloseKey(hk);
    }
    system("wevtutil cl Application >nul 2>&1");
    system("wevtutil cl System >nul 2>&1");
    g_status = "spoofer: done";
}
static void RunCleaner(bool destructive, const char* confirm) {
    if (destructive && strcmp(confirm, "DESTRUIR") != 0) destructive = false;
    system("ipconfig /flushdns >nul 2>&1");
    SHEmptyRecycleBinW(nullptr, nullptr, SHERB_NOCONFIRMATION | SHERB_NOPROGRESSUI | SHERB_NOSOUND);
    if (destructive) {
        system("wevtutil cl Application >nul 2>&1");
        system("wevtutil cl Security >nul 2>&1");
        system("del /F /Q /S C:\\Windows\\Temp\\*.* >nul 2>&1");
    }
    g_status = destructive ? "cleaner: destructive done" : "cleaner: safe done";
}

// ================== UI GDI ==================
struct UIState {
    int tab = 0;
    RECT btns[16]{};
    int  btnCount = 0;
    char cleanCode[32]{};
    bool cleanDestructive = false;
    bool focusCleanInput = false;
};

static void DrawCheck(HDC dc, int x, int y, bool& val, const char* label) {
    RECT r{ x, y, x+16, y+16 };
    HBRUSH bg = CreateSolidBrush(val ? RGB(60,120,220) : RGB(40,40,50));
    FillRect(dc, &r, bg);
    DeleteObject(bg);
    FrameRect(dc, &r, (HBRUSH)GetStockObject(WHITE_BRUSH));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(230,230,240));
    TextOutA(dc, x+24, y, label, (int)strlen(label));
}

static bool HitButton(UIState& ui, int x, int y) {
    for (int i = 0; i < ui.btnCount; ++i) {
        if (PtInRect(&ui.btns[i], POINT{ x, y })) return true;
    }
    return false;
}

static void DrawButton(HDC dc, UIState& ui, int x, int y, int w, int h, const char* label, COLORREF col) {
    RECT r{ x, y, x+w, y+h };
    HBRUSH bg = CreateSolidBrush(col);
    FillRect(dc, &r, bg);
    DeleteObject(bg);
    FrameRect(dc, &r, (HBRUSH)GetStockObject(WHITE_BRUSH));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255,255,255));
    DrawTextA(dc, label, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (ui.btnCount < 16) ui.btns[ui.btnCount++] = r;
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    static UIState* g_ui = nullptr;
    if (m == WM_CREATE) {
        g_ui = new UIState();
        return 0;
    }
    if (m == WM_DESTROY) { PostQuitMessage(0); g_running = false; return 0; }
    if (m == WM_PAINT && g_ui) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc; GetClientRect(h, &rc);
        HBRUSH bg = CreateSolidBrush(RGB(15,15,20));
        FillRect(dc, &rc, bg);
        DeleteObject(bg);

        // Header
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(140,190,255));
        TextOutA(dc, 16, 12, "nyx // fivem panel", 19);
        SetTextColor(dc, RGB(150,150,160));
        TextOutA(dc, 16, 32, "shadow that learned to talk", 27);

        // Tabs
        const char* tabs[] = { "aimbot", "esp", "misc", "zaralho", "bypass", "cleaner" };
        for (int i = 0; i < 6; ++i) {
            RECT tr{ 16 + i*95, 60, 16 + i*95 + 90, 88 };
            HBRUSH tb = CreateSolidBrush(g_ui->tab == i ? RGB(45,60,110) : RGB(30,30,40));
            FillRect(dc, &tr, tb);
            DeleteObject(tb);
            FrameRect(dc, &tr, (HBRUSH)GetStockObject(WHITE_BRUSH));
            SetTextColor(dc, RGB(230,230,240));
            DrawTextA(dc, tabs[i], -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }

        // Content
        int y = 110;
        g_ui->btnCount = 0;
        if (g_ui->tab == 0) {
            DrawCheck(dc, 20, y, g_aim.enabled, "enabled"); y += 28;
            DrawCheck(dc, 20, y, g_aim.silent, "silent aim"); y += 28;
            SetTextColor(dc, RGB(200,200,210));
            char buf[64]; snprintf(buf, sizeof(buf), "fov: %.0f deg  (F1/F2)", g_aim.fov);
            TextOutA(dc, 20, y, buf, (int)strlen(buf)); y += 24;
            snprintf(buf, sizeof(buf), "smooth: %.2f  (F3/F4)", g_aim.smooth);
            TextOutA(dc, 20, y, buf, (int)strlen(buf));
        } else if (g_ui->tab == 1) {
            DrawCheck(dc, 20, y, g_esp.enabled, "enabled"); y += 28;
            DrawCheck(dc, 20, y, g_esp.box, "box"); y += 28;
            DrawCheck(dc, 20, y, g_esp.health, "health bar"); y += 28;
            DrawCheck(dc, 20, y, g_esp.dist, "distance"); y += 28;
        } else if (g_ui->tab == 2) {
            DrawCheck(dc, 20, y, g_misc.godMode, "god mode"); y += 28;
            DrawCheck(dc, 20, y, g_misc.infiniteAmmo, "infinite ammo"); y += 28;
            DrawCheck(dc, 20, y, g_misc.noRecoil, "no recoil"); y += 28;
            DrawCheck(dc, 20, y, g_misc.rapidFire, "rapid fire"); y += 28;
            DrawCheck(dc, 20, y, g_misc.speedHack, "speed hack"); y += 28;
            char buf[64]; snprintf(buf, sizeof(buf), "speed mult: %.1fx", g_misc.speedMul);
            TextOutA(dc, 20, y, buf, (int)strlen(buf)); y += 24;
            DrawCheck(dc, 20, y, g_misc.superJump, "super jump"); y += 28;
        } else if (g_ui->tab == 3) {
            DrawCheck(dc, 20, y, g_zar.enabled, "enabled (F6)"); y += 28;
            DrawCheck(dc, 20, y, g_zar.teleportAll, "teleport all"); y += 28;
            DrawCheck(dc, 20, y, g_zar.freezeEnemies, "freeze enemies"); y += 28;
            DrawCheck(dc, 20, y, g_zar.instantKill, "instant kill"); y += 28;
            DrawCheck(dc, 20, y, g_zar.gravityChaos, "gravity chaos"); y += 28;
        } else if (g_ui->tab == 4) {
            DrawButton(dc, *g_ui, 20, y, 160, 30, "run spoofer", RGB(70,70,90)); y += 40;
            SetTextColor(dc, RGB(180,180,190));
            TextOutA(dc, 20, y, "spoofer troca HWID/MachineGuid e limpa eventos", 50);
        } else if (g_ui->tab == 5) {
            DrawButton(dc, *g_ui, 20, y, 180, 30, "run cleaner (safe)", RGB(40,90,50)); y += 40;
            DrawCheck(dc, 20, y, g_ui->cleanDestructive, "destructive mode"); y += 28;
            if (g_ui->cleanDestructive) {
                RECT ir{ 20, y, 180, y+24 };
                FrameRect(dc, &ir, (HBRUSH)GetStockObject(WHITE_BRUSH));
                SetTextColor(dc, RGB(230,230,240));
                TextOutA(dc, 24, y+4, g_ui->cleanCode, (int)strlen(g_ui->cleanCode));
                if (strcmp(g_ui->cleanCode, "DESTRUIR") == 0)
                    DrawButton(dc, *g_ui, 20, y+34, 220, 30, "run cleaner (destructive)", RGB(120,40,40));
                else
                    TextOutA(dc, 20, y+40, "digite DESTRUIR para destravar", 30);
            }
        }

        // Status
        SetTextColor(dc, RGB(120,200,120));
        char st[128]; snprintf(st, sizeof(st), "status: %s", g_status.c_str());
        TextOutA(dc, 20, rc.bottom - 40, st, (int)strlen(st));
        SetTextColor(dc, RGB(120,120,130));
        TextOutA(dc, 20, rc.bottom - 20, "F5=cleaner safe  F6=zaralho  END=fechar", 41);

        EndPaint(h, &ps);
        return 0;
    }
    if (m == WM_LBUTTONDOWN && g_ui) {
        int mx = LOWORD(l), my = HIWORD(l);
        // Tabs
        for (int i = 0; i < 6; ++i) {
            RECT tr{ 16 + i*95, 60, 16 + i*95 + 90, 88 };
            if (PtInRect(&tr, POINT{ mx, my })) { g_ui->tab = i; InvalidateRect(h, nullptr, TRUE); return 0; }
        }
        // Checkboxes + buttons
        int y = 110;
        auto hit = [&](int yy, int hh) { return mx >= 16 && mx <= 400 && my >= yy && my <= yy+hh; };
        if (g_ui->tab == 0) {
            if (hit(110, 28)) g_aim.enabled = !g_aim.enabled;
            if (hit(138, 28)) g_aim.silent = !g_aim.silent;
        } else if (g_ui->tab == 1) {
            if (hit(110, 28)) g_esp.enabled = !g_esp.enabled;
            if (hit(138, 28)) g_esp.box = !g_esp.box;
            if (hit(166, 28)) g_esp.health = !g_esp.health;
            if (hit(194, 28)) g_esp.dist = !g_esp.dist;
        } else if (g_ui->tab == 2) {
            if (hit(110, 28)) g_misc.godMode = !g_misc.godMode;
            if (hit(138, 28)) g_misc.infiniteAmmo = !g_misc.infiniteAmmo;
            if (hit(166, 28)) g_misc.noRecoil = !g_misc.noRecoil;
            if (hit(194, 28)) g_misc.rapidFire = !g_misc.rapidFire;
            if (hit(222, 28)) g_misc.speedHack = !g_misc.speedHack;
            if (hit(278, 28)) g_misc.superJump = !g_misc.superJump;
        } else if (g_ui->tab == 3) {
            if (hit(110, 28)) g_zar.enabled = !g_zar.enabled;
            if (hit(138, 28)) g_zar.teleportAll = !g_zar.teleportAll;
            if (hit(166, 28)) g_zar.freezeEnemies = !g_zar.freezeEnemies;
            if (hit(194, 28)) g_zar.instantKill = !g_zar.instantKill;
            if (hit(222, 28)) g_zar.gravityChaos = !g_zar.gravityChaos;
        } else if (g_ui->tab == 4) {
            if (hit(110, 30)) RunSpoofer();
        } else if (g_ui->tab == 5) {
            if (hit(110, 30)) RunCleaner(false, "");
            if (hit(150, 28)) g_ui->cleanDestructive = !g_ui->cleanDestructive;
            if (g_ui->cleanDestructive && hit(178, 24)) g_ui->focusCleanInput = true;
            if (g_ui->cleanDestructive && strcmp(g_ui->cleanCode, "DESTRUIR") == 0 && hit(212, 30))
                RunCleaner(true, g_ui->cleanCode);
        }
        InvalidateRect(h, nullptr, TRUE);
        return 0;
    }
    if (m == WM_CHAR && g_ui && g_ui->focusCleanInput) {
        size_t len = strlen(g_ui->cleanCode);
        if (w == VK_BACK && len > 0) g_ui->cleanCode[len-1] = 0;
        else if (len < sizeof(g_ui->cleanCode) - 1) {
            g_ui->cleanCode[len] = (char)w;
            g_ui->cleanCode[len+1] = 0;
        }
        InvalidateRect(h, nullptr, TRUE);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR, int) {
    Mem mem;
    if (!mem.Attach()) {
        MessageBoxW(nullptr,
            L"Nao achei FiveM_GTAProcess.exe, FiveM.exe ou GTA5.exe.\n"
            L"Abra o FiveM primeiro e rode este programa como Administrador.",
            L"Nyx - erro", MB_OK | MB_ICONERROR);
        return 1;
    }

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.lpszClassName = L"NyxGdiClass";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);

    RECT rc{ 0, 0, 900, 650 };
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowExW(
        0, L"NyxGdiClass", L"Nyx // FiveM Panel",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT,
        rc.right - rc.left, rc.bottom - rc.top,
        nullptr, nullptr, hi, nullptr);
    if (!hwnd) { MessageBoxW(nullptr, L"Erro ao criar janela.", L"Nyx", MB_OK); return 1; }

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    SetTimer(hwnd, 1, 16, nullptr);

    MSG msg{};
    while (g_running) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) g_running = false;
        }
        if (!g_running) break;

        if (GetAsyncKeyState(VK_END) & 1) g_running = false;
        if (GetAsyncKeyState(VK_F6)  & 1) g_zar.enabled = !g_zar.enabled;
        if (GetAsyncKeyState(VK_F1)  & 1) g_aim.fov = (g_aim.fov > 10.f) ? g_aim.fov - 10.f : 10.f;
        if (GetAsyncKeyState(VK_F2)  & 1) g_aim.fov += 10.f;
        if (GetAsyncKeyState(VK_F3)  & 1) g_aim.smooth = (g_aim.smooth > 0.05f) ? g_aim.smooth - 0.05f : 0.05f;
        if (GetAsyncKeyState(VK_F4)  & 1) g_aim.smooth += 0.05f;

        uintptr_t local = GetLocalPlayer(mem);
        auto ents = GetPedList(mem);

        TickAimbot(mem, local, ents);
        TickMisc(mem, local);
        TickZaralho(mem, local, ents);

        InvalidateRect(hwnd, nullptr, FALSE);
        Sleep(16);
    }

    KillTimer(hwnd, 1);
    DestroyWindow(hwnd);
    mem.Detach();
    return 0;
}
