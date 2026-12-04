/*
 * Eye - Crimson :: Live ASCII eye wallpaper for Windows 10/11
 * Runs behind the desktop icons and follows the mouse.
 * Build (from Linux):  x86_64-w64-mingw32-gcc -O2 -municode -mwindows crimson_eye.c icon.res.o -o CrimsonEye.exe -lgdi32 -luser32 -lshell32 -ladvapi32 -lm -static
 */
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <math.h>
#include <stdlib.h>
#include <wchar.h>
#include <stdio.h>

#define WM_TRAY       (WM_APP + 1)
#define ID_EXIT       1001
#define ID_STARTUP    1002
#define ID_HUD        1003
#define ID_FPS        1004
#define TIMER_ID      1
#define NT            6
#define APP_NAME      L"CrimsonEye"

/* ---------- globals ---------- */
static HINSTANCE g_inst;
static HWND g_hwnd, g_trayWnd;
static int g_mode = -1;               /* 0 = WorkerW (classic), 1 = Progman (Win11 24H2+), 2 = fallback bottom window */
static int g_winW, g_winH;            /* our window size */
static int g_monX, g_monY, g_monW, g_monH; /* primary monitor rect inside our window */
static int g_eyeCX, g_eyeCY;          /* eye center, monitor-local */
static int g_scrMonX, g_scrMonY;      /* primary monitor origin in screen coords (always 0,0) */
static HDC g_mem;
static HBITMAP g_bmp, g_oldBmp;
static HFONT g_font, g_hudFont;
static int C, R, CW, FS, OX;          /* grid columns, rows, cell width/height px, x offset */
static wchar_t *g_rows[NT];
static INT *g_dx;
static signed char *g_shift;
static NOTIFYICONDATAW g_nid;
static UINT g_msgTaskbarCreated;
static BOOL g_showHud = TRUE, g_hiFps = TRUE;
static LARGE_INTEGER g_freq, g_t0;
static double g_fps = 60, g_fpsT = 0; static int g_frames = 0;
static int g_tick = 0;

static const COLORREF TONE[NT] = {
    RGB(0x3d, 0x07, 0x0c), RGB(0x8f, 0x11, 0x1d), RGB(0xd0, 0x1a, 0x2a),
    RGB(0xf0, 0x5a, 0x62), RGB(0xf4, 0xec, 0xe8), RGB(0x8e, 0x85, 0x82)
};
static const wchar_t RAMP[] = L" .`:-=+*cxoa#%&@";
#define RAMP_N 16
static const wchar_t GLITCH[] = L"#@%&$!/\\";

/* ---------- eye state ---------- */
static struct {
    double yaw, pitch, tYaw, tPitch, pupil, tPupil, lid, blinkT, nextBlink;
    double glitch, lastInput, nextWander;
    POINT lastCur;
} st;

static double now(void) {
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    return (double)(c.QuadPart - g_t0.QuadPart) / (double)g_freq.QuadPart;
}
static double clampd(double v, double a, double b) { return v < a ? a : (v > b ? b : v); }
static double frac(double v) { return v - floor(v); }
static double hsh(double x, double y) { return frac(sin(x * 127.1 + y * 311.7) * 43758.5453); }
static double rnd(void) { return (double)rand() / (double)RAND_MAX; }

/* ---------- desktop attach ---------- */
static HWND g_progman;
static HWND g_workerw;

static BOOL CALLBACK enumTop(HWND top, LPARAM lp) {
    (void)lp;
    HWND dv = FindWindowExW(top, NULL, L"SHELLDLL_DefView", NULL);
    if (dv) g_workerw = FindWindowExW(NULL, top, L"WorkerW", NULL);
    return TRUE;
}

static void layout(void) {
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    int pw = GetSystemMetrics(SM_CXSCREEN), ph = GetSystemMetrics(SM_CYSCREEN);
    if (g_mode == 2) { g_winW = pw; g_winH = ph; g_monX = 0; g_monY = 0; }
    else { g_winW = vw; g_winH = vh; g_monX = -vx; g_monY = -vy; }
    g_monW = pw; g_monH = ph;
    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    g_eyeCX = (wa.left + wa.right) / 2; g_eyeCY = (wa.top + wa.bottom) / 2;

    /* grid */
    C = g_monW < 1000 ? 120 : 168;
    CW = g_monW / C; if (CW < 4) CW = 4;
    C = g_monW / CW;
    FS = (int)floor(CW / 0.6 + 0.5);
    OX = (g_monW - C * CW) / 2;
    R = g_monH / FS + 1;

    for (int k = 0; k < NT; k++) { free(g_rows[k]); g_rows[k] = (wchar_t *)malloc(sizeof(wchar_t) * R * (C + 1)); }
    free(g_dx); g_dx = (INT *)malloc(sizeof(INT) * C); for (int i = 0; i < C; i++) g_dx[i] = CW;
    free(g_shift); g_shift = (signed char *)malloc(R);

    if (g_font) DeleteObject(g_font);
    g_font = CreateFontW(-FS, CW, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                         ANTIALIASED_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    if (!g_hudFont)
        g_hudFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                                ANTIALIASED_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");

    HDC hdc = GetDC(g_hwnd);
    if (g_mem) { SelectObject(g_mem, g_oldBmp); DeleteObject(g_bmp); DeleteDC(g_mem); }
    g_mem = CreateCompatibleDC(hdc);
    g_bmp = CreateCompatibleBitmap(hdc, g_winW, g_winH);
    g_oldBmp = (HBITMAP)SelectObject(g_mem, g_bmp);
    ReleaseDC(g_hwnd, hdc);
    RECT all = {0, 0, g_winW, g_winH};
    HBRUSH b = CreateSolidBrush(RGB(5, 3, 4)); FillRect(g_mem, &all, b); DeleteObject(b);
    SetBkMode(g_mem, TRANSPARENT);
}

static void attachToDesktop(void) {
    DWORD_PTR res;
    g_progman = FindWindowW(L"Progman", NULL);
    g_workerw = NULL;
    if (g_progman) {
        SendMessageTimeoutW(g_progman, 0x052C, 0xD, 0x1, SMTO_NORMAL, 1000, &res);
        SendMessageTimeoutW(g_progman, 0x052C, 0, 0, SMTO_NORMAL, 1000, &res);
    }
    HWND dvInProgman = g_progman ? FindWindowExW(g_progman, NULL, L"SHELLDLL_DefView", NULL) : NULL;
    HWND wwInProgman = g_progman ? FindWindowExW(g_progman, NULL, L"WorkerW", NULL) : NULL;

    LONG_PTR style = GetWindowLongPtrW(g_hwnd, GWL_STYLE);
    if (dvInProgman && wwInProgman) {
        /* Windows 11 24H2+ layout: Progman { DefView, WorkerW } */
        g_mode = 1;
        SetWindowLongPtrW(g_hwnd, GWL_STYLE, (style & ~WS_POPUP) | WS_CHILD | WS_VISIBLE);
        SetWindowLongPtrW(g_hwnd, GWL_EXSTYLE, WS_EX_LAYERED | WS_EX_NOACTIVATE);
        SetLayeredWindowAttributes(g_hwnd, 0, 255, LWA_ALPHA);
        SetParent(g_hwnd, g_progman);
        layout();
        SetWindowPos(g_hwnd, dvInProgman, 0, 0, g_winW, g_winH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        SetWindowPos(wwInProgman, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        return;
    }
    EnumWindows(enumTop, 0);
    if (g_workerw) {
        /* classic layout: WorkerW (behind icons) is a top-level sibling */
        g_mode = 0;
        SetWindowLongPtrW(g_hwnd, GWL_STYLE, (style & ~WS_POPUP) | WS_CHILD | WS_VISIBLE);
        SetParent(g_hwnd, g_workerw);
        layout();
        SetWindowPos(g_hwnd, HWND_TOP, 0, 0, g_winW, g_winH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        return;
    }
    /* fallback: a plain window kept at the bottom of the z-order */
    g_mode = 2;
    layout();
    SetWindowPos(g_hwnd, HWND_BOTTOM, 0, 0, g_winW, g_winH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

static void refreshSystemWallpaper(void) {
    wchar_t path[MAX_PATH] = {0};
    SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, path, 0);
    SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, path, SPIF_SENDCHANGE);
}

/* ---------- startup with Windows ---------- */
static const wchar_t *RUN_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static BOOL startupEnabled(void) {
    HKEY k; BOOL on = FALSE;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        on = RegQueryValueExW(k, APP_NAME, NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
        RegCloseKey(k);
    }
    return on;
}
static void setStartup(BOOL on) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_WRITE, &k) != ERROR_SUCCESS) return;
    if (on) {
        wchar_t exe[MAX_PATH], val[MAX_PATH + 4];
        GetModuleFileNameW(NULL, exe, MAX_PATH);
        swprintf(val, MAX_PATH + 4, L"\"%ls\"", exe);
        RegSetValueExW(k, APP_NAME, 0, REG_SZ, (const BYTE *)val, (DWORD)((wcslen(val) + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(k, APP_NAME);
    }
    RegCloseKey(k);
}

/* ---------- tray ---------- */
static void addTray(void) {
    ZeroMemory(&g_nid, sizeof(g_nid));
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_trayWnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = LoadIconW(g_inst, MAKEINTRESOURCEW(1));
    if (!g_nid.hIcon) g_nid.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    wcscpy(g_nid.szTip, L"Eye - Crimson");
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}
static void showMenu(void) {
    POINT p; GetCursorPos(&p);
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING | (g_showHud ? MF_CHECKED : 0), ID_HUD, L"إظهار نصوص المحرّك");
    AppendMenuW(m, MF_STRING | (g_hiFps ? MF_CHECKED : 0), ID_FPS, L"60 FPS (أنعم)");
    AppendMenuW(m, MF_STRING | (startupEnabled() ? MF_CHECKED : 0), ID_STARTUP, L"تشغيل مع ويندوز");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, ID_EXIT, L"إغلاق الخلفية");
    SetForegroundWindow(g_trayWnd);
    TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, p.x, p.y, 0, g_trayWnd, NULL);
    PostMessageW(g_trayWnd, WM_NULL, 0, 0);
    DestroyMenu(m);
}

/* ---------- pause when something covers the screen ---------- */
static BOOL desktopCovered(void) {
    HWND fg = GetForegroundWindow();
    if (!fg || fg == g_hwnd) return FALSE;
    wchar_t cls[64]; GetClassNameW(fg, cls, 64);
    if (!wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Shell_TrayWnd")) return FALSE;
    if (IsIconic(fg) || !IsWindowVisible(fg)) return FALSE;
    if (IsZoomed(fg)) return TRUE;
    RECT r; GetWindowRect(fg, &r);
    return r.left <= 0 && r.top <= 0 && r.right >= g_monW && r.bottom >= g_monH;
}

/* ---------- renderer ---------- */
static void render(double t) {
    const double W = g_monW, H = g_monH;
    const double cx = g_eyeCX, cy = g_eyeCY;
    const double S = fmin(W * 0.47, H * 0.62);
    const double yaw = st.yaw, pitch = st.pitch;
    const double gx = sin(yaw) * cos(pitch), gy = sin(pitch), gz = cos(yaw) * cos(pitch);
    double e1x = gz, e1z = -gx; double l1 = hypot(e1x, e1z); if (l1 < 1e-9) l1 = 1; e1x /= l1; e1z /= l1;
    const double e2x = gy * e1z, e2y = gz * e1x - gx * e1z, e2z = -gy * e1x;
    const double lid = st.lid, pupR = 0.2 * st.pupil, irisR = 0.43;
    const double cosIris = cos(irisR), cosPup = cos(pupR), cosLimb = cos(irisR - 0.06);
    const double lidShift = pitch * 0.18;
    const double gl = st.glitch;
    const double tf = floor(t * 12);

    for (int k = 0; k < NT; k++) wmemset(g_rows[k], L' ', R * (C + 1));
    for (int j = 0; j < R; j++) {
        g_shift[j] = 0;
        if (gl > 0.05 && hsh(j, floor(t * 18)) < gl * 0.25) g_shift[j] = (signed char)lround((hsh(j * 3.1, t) - 0.5) * 14 * gl);
    }

    for (int j = 0; j < R; j++) {
        const double y = ((j + 0.5) * FS - cy) / S;
        for (int i = 0; i < C; i++) {
            const double x = ((i + 0.5) * CW + OX - cx) / S;
            int tone = -1; double lum = 0;
            const double ax = fabs(x);
            const double base = ax < 1 ? pow(1 - x * x, 0.75) : 0;
            const double top = -(0.58 * lid) * base + lidShift * base - 0.02;
            const double bot = (0.40 * (0.55 + 0.45 * lid)) * pow(fmax(0, 1 - x * x), 0.9) + lidShift * 0.5 * base;
            const int inside = ax < 1 && y > top && y < bot && lid > 0.03;
            if (inside) {
                const double rr = x * x + y * y, Rb = 1.06;
                const double z = sqrt(fmax(0, Rb * Rb - rr)) / Rb;
                const double nx = x / Rb, ny = y / Rb;
                const double d = nx * gx + ny * gy + z * gz;
                const double shade = clampd(fmin(y - top, bot - y) / 0.12, 0, 1);
                if (d > cosPup) {
                    const double hx = x - (gx * 0.98 - 0.09), hy = y - (gy * 0.98 - 0.11);
                    if (hx * hx + hy * hy < 0.0028 * st.pupil) { tone = 4; lum = 0.95; }
                    else { tone = 0; lum = 0.05 + 0.04 * hsh(i, j + tf); }
                } else if (d > cosIris) {
                    const double px = nx * e1x + z * e1z, py = nx * e2x + ny * e2y + z * e2z;
                    const double th = atan2(py, px);
                    const double radial = (acos(clampd(d, -1, 1)) - pupR) / (irisR - pupR);
                    double s = 0.5 + 0.5 * sin(th * 26 + 2.2 * sin(th * 7 + radial * 3));
                    s = s * 0.7 + 0.3 * hsh(floor(th * 40), floor(radial * 6));
                    if (d < cosLimb) { tone = 0; lum = 0.25; }
                    else if (radial < 0.18) { tone = 1; lum = 0.45; }
                    else if (s > 0.78) { tone = 4; lum = 0.55 + 0.4 * s; }
                    else if (s > 0.25) { tone = 2; lum = 0.55 + 0.45 * s; }
                    else { tone = 3; lum = 0.45 + 0.3 * s; }
                    lum *= 0.6 + 0.4 * shade;
                } else {
                    double l = 0.18 + 0.5 * z;
                    l *= 0.3 + 0.7 * shade;
                    const double v = sin(x * 14 + sin(y * 9) * 2.4) * sin(y * 17 + sin(x * 6) * 2.1);
                    const double fr = 1 - d;
                    if (fabs(v) < 0.05 + fr * 0.07 && fr > 0.35) { tone = 2; lum = l * 0.9; }
                    else if (shade < 0.35) { tone = 1; lum = l * 0.8; }
                    else { tone = 5; lum = l; }
                }
            } else {
                const double dTop = top - y, dBot = y - bot;
                if (ax < 1.05 && dTop > 0 && dTop < 0.07 && lid > 0.03) { tone = 0; lum = 0.75; }
                else if (ax < 1.05 && dBot > 0 && dBot < 0.035) { tone = 1; lum = 0.55; }
                else {
                    const double r = hypot(x * 0.8, y * 1.3);
                    const double fold = fabs(y - (top - 0.22 * base - 0.08));
                    const double l = clampd(0.5 - r * 0.28, 0, 0.5) + (fold < 0.03 && ax < 0.95 ? 0.35 : 0);
                    const double n = hsh(i, j);
                    if (n > 0.68 + r * 0.1) { tone = n > 0.95 ? 5 : (n > 0.83 ? 1 : 0); lum = l * (0.6 + n * 0.6); }
                }
                if (lid <= 0.03 && fabs(y - 0.05) < 0.05 && ax < 1) { tone = 0; lum = 0.8; }
            }
            if (tone < 0 || lum < 0.04) continue;
            int k = (int)floor(clampd(lum + (hsh(i + tf, j) - 0.5) * 0.08, 0, 0.999) * RAMP_N);
            wchar_t ch = RAMP[k];
            if (gl > 0.2 && hsh(i * 1.7, j + tf) < gl * 0.06) ch = GLITCH[(int)floor(hsh(i, tf) * 8) & 7];
            if (ch == L' ') continue;
            int col = i + g_shift[j]; if (col < 0) col = 0; if (col > C - 1) col = C - 1;
            g_rows[tone][j * (C + 1) + col] = ch;
        }
    }

    /* draw into the memory bitmap */
    RECT mon = {g_monX, g_monY, g_monX + g_monW, g_monY + g_monH};
    HBRUSH b = CreateSolidBrush(RGB(5, 3, 4)); FillRect(g_mem, &mon, b); DeleteObject(b);
    HFONT of = (HFONT)SelectObject(g_mem, g_font);
    if (gl > 0.15) {
        SetTextColor(g_mem, RGB((int)(5 + 10 * gl), (int)(60 * gl), (int)(70 * gl)));
        int ox = g_monX + OX - (int)(2 * gl * CW);
        for (int j = 0; j < R; j++) ExtTextOutW(g_mem, ox, g_monY + j * FS, 0, NULL, g_rows[2] + j * (C + 1), C, g_dx);
    }
    for (int k = 0; k < NT; k++) {
        SetTextColor(g_mem, TONE[k]);
        int ox = g_monX + OX + ((k == 2 || k == 3) && gl > 0.15 ? (int)(1.5 * gl * CW) : 0);
        for (int j = 0; j < R; j++) {
            const wchar_t *row = g_rows[k] + j * (C + 1);
            int any = 0; for (int i = 0; i < C; i++) if (row[i] != L' ') { any = 1; break; }
            if (any) ExtTextOutW(g_mem, ox, g_monY + j * FS, 0, NULL, row, C, g_dx);
        }
    }
    SelectObject(g_mem, of);

    if (g_showHud) {
        RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        wchar_t l1[160], l2[160], l3[160];
        const wchar_t *src = (t - st.lastInput < 3.5) ? L"MOUSE" : L"IDLE";
        swprintf(l1, 160, L"[ENGINE] Eye - Crimson :: 3D Spherical Ink ASCII (%d glyphs)", C * R);
        swprintf(l2, 160, L"[SHADER] Gothic 3-Tone Xerox Ramp | %.0f FPS | Source: %ls", g_fps, src);
        swprintf(l3, 160, L"[MOUSE] x=%04ld y=%04ld | yaw=%+.2f pitch=%+.2f | pupil=%.2f%ls",
                 st.lastCur.x, st.lastCur.y, st.yaw, st.pitch, st.pupil, gl > 0.5 ? L"  [OVERDRIVE]" : L"");
        of = (HFONT)SelectObject(g_mem, g_hudFont);
        SetTextAlign(g_mem, TA_RIGHT | TA_TOP);
        int rx = g_monX + wa.right - 18, by = g_monY + wa.bottom - 18 - 3 * 18;
        SetTextColor(g_mem, RGB(0xd0, 0x1a, 0x2a)); TextOutW(g_mem, rx, by, l1, (int)wcslen(l1));
        SetTextColor(g_mem, RGB(0xb8, 0xb0, 0xad)); TextOutW(g_mem, rx, by + 18, l2, (int)wcslen(l2));
        TextOutW(g_mem, rx, by + 36, l3, (int)wcslen(l3));
        SetTextAlign(g_mem, TA_LEFT | TA_TOP);
        SelectObject(g_mem, of);
    }

    HDC hdc = GetDC(g_hwnd);
    BitBlt(hdc, g_monX, g_monY, g_monW, g_monH, g_mem, g_monX, g_monY, SRCCOPY);
    ReleaseDC(g_hwnd, hdc);
}

/* ---------- simulation step ---------- */
static double g_last = 0;
static void step(void) {
    double t = now(), dt = fmin(0.05, t - g_last); g_last = t;
    POINT p; GetCursorPos(&p);
    if (p.x != st.lastCur.x || p.y != st.lastCur.y) {
        st.lastCur = p;
        double mx = p.x - g_scrMonX, my = p.y - g_scrMonY;
        double W = g_monW, H = g_monH;
        st.tYaw = clampd((mx - g_eyeCX) / (W * 0.5) * 0.75, -0.75, 0.75);
        st.tPitch = clampd((my - g_eyeCY) / (H * 0.5) * 0.55, -0.55, 0.55);
        double d = hypot(mx - g_eyeCX, my - g_eyeCY) / fmin(W, H);
        st.tPupil = 0.75 + d * 0.9;
        st.lastInput = t;
    }
    if (GetAsyncKeyState(VK_LBUTTON) & 1) st.glitch = fmax(st.glitch, 0.55);

    if (t - st.lastInput > 3.5 && t > st.nextWander) {
        st.tYaw = (rnd() - 0.5) * 1.0; st.tPitch = (rnd() - 0.5) * 0.6;
        st.nextWander = t + 0.8 + rnd() * 2.2;
    }
    double k = 1 - exp(-dt * 10);
    st.yaw += (st.tYaw - st.yaw) * k;
    st.pitch += (st.tPitch - st.pitch) * k;
    st.pupil += (clampd(st.tPupil, 0.6, 1.6) - st.pupil) * (1 - exp(-dt * 4));

    double lidTarget = 1 - fmax(0, st.pitch) * 0.25;
    if (st.blinkT < 0 && t > st.nextBlink) st.blinkT = 0;
    if (st.blinkT >= 0) {
        st.blinkT += dt;
        double q = st.blinkT / 0.22;
        lidTarget = q < 0.5 ? 1 - q * 2 : (q - 0.5) * 2;
        if (q >= 1) { st.blinkT = -1; st.nextBlink = t + 2 + rnd() * 4; }
    }
    st.lid += (clampd(lidTarget, 0, 1) - st.lid) * (1 - exp(-dt * 30));
    if (rnd() < dt * 0.25) st.glitch = fmax(st.glitch, 0.35 + rnd() * 0.4);
    st.glitch = fmax(0, st.glitch - dt * 1.6);

    render(t);
    g_frames++;
    if (t - g_fpsT > 0.5) { g_fps = g_frames / (t - g_fpsT); g_frames = 0; g_fpsT = t; }
}

/* ---------- window proc ---------- */
static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (h == g_trayWnd && m == g_msgTaskbarCreated && g_msgTaskbarCreated) {
        /* Explorer restarted: re-attach the wallpaper and re-add the tray icon */
        SetParent(g_hwnd, NULL);
        SetWindowLongPtrW(g_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowLongPtrW(g_hwnd, GWL_EXSTYLE, WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
        attachToDesktop();
        addTray();
        return 0;
    }
    switch (m) {
    case WM_TIMER:
        if (h != g_hwnd) return 0;
        g_tick++;
        if (desktopCovered()) { if (g_tick % 30) return 0; }      /* nearly paused */
        else if (!g_hiFps && (g_tick & 1)) return 0;             /* 30 FPS mode */
        step();
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC hdc = BeginPaint(h, &ps);
        if (g_mem && h == g_hwnd) BitBlt(hdc, 0, 0, g_winW, g_winH, g_mem, 0, 0, SRCCOPY);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
        if (h == g_trayWnd && g_mem) {
            layout();
            SetWindowPos(g_hwnd, NULL, 0, 0, g_winW, g_winH, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    case WM_WINDOWPOSCHANGING:
        if (h == g_hwnd && g_mode == 2) ((WINDOWPOS *)l)->hwndInsertAfter = HWND_BOTTOM;
        break;
    case WM_TRAY:
        if (LOWORD(l) == WM_RBUTTONUP || LOWORD(l) == WM_LBUTTONUP) showMenu();
        return 0;
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case ID_EXIT: DestroyWindow(g_hwnd); DestroyWindow(g_trayWnd); break;
        case ID_HUD: g_showHud = !g_showHud; break;
        case ID_FPS: g_hiFps = !g_hiFps; break;
        case ID_STARTUP: setStartup(!startupEnabled()); break;
        }
        return 0;
    case WM_DESTROY:
        if (h == g_hwnd) KillTimer(h, TIMER_ID);
        if (h == g_trayWnd) { Shell_NotifyIconW(NIM_DELETE, &g_nid); PostQuitMessage(0); }
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE prev, PWSTR cmd, int show) {
    (void)prev; (void)cmd; (void)show;
    g_inst = hInst;
    HANDLE mtx = CreateMutexW(NULL, TRUE, L"Local\\CrimsonEyeWallpaper");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(NULL, L"الخلفية شغّالة من قبل.\nتلقينها في أيقونات شريط المهام (جنب الساعة).", L"Eye - Crimson", MB_OK | MB_ICONINFORMATION);
        return 0;
    }
    SetProcessDPIAware();
    QueryPerformanceFrequency(&g_freq); QueryPerformanceCounter(&g_t0);
    srand(GetTickCount());
    st.pupil = st.tPupil = 1; st.lid = 1; st.blinkT = -1; st.nextBlink = 2.5; st.lastInput = -10;
    GetCursorPos(&st.lastCur);

    WNDCLASSEXW wc = {0};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = L"CrimsonEyeWallpaper";
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(1));
    RegisterClassExW(&wc);

    g_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"Eye - Crimson",
                             WS_POPUP, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
                             NULL, NULL, hInst, NULL);
    if (!g_hwnd) return 1;
    g_trayWnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"Eye - Crimson tray", WS_POPUP,
                                0, 0, 0, 0, NULL, NULL, hInst, NULL);
    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    attachToDesktop();
    ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
    addTray();
    SetTimer(g_hwnd, TIMER_ID, 15, NULL);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }

    refreshSystemWallpaper();
    if (mtx) { ReleaseMutex(mtx); CloseHandle(mtx); }
    return 0;
}
