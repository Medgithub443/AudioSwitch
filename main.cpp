// AudioSwitch v1 — lightweight tray utility for switching default audio output.
// Win32 + Core Audio, dark theme only, English UI, physical scan-code hotkeys.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dwmapi.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <propvarutil.h>
#include <shellapi.h>
#include <shlobj.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>

// Small fixed-capacity buffers: keep the binary tiny and avoid libstdc++ strings.
static const int MAX_DEV = 16;

struct WStr {
    static const size_t CAP = 259;
    wchar_t b[CAP + 1];
    WStr() { b[0] = 0; }
    WStr(const wchar_t* s) { set(s); }
    WStr(const WStr& o) { set(o.b); }
    void set(const wchar_t* s) {
        if (!s) { b[0] = 0; return; }
        wcsncpy_s(b, s, CAP);
        b[CAP] = 0;
    }
    const wchar_t* c_str() const { return b; }
    bool empty() const { return b[0] == 0; }
    size_t len() const { return wcslen(b); }
    void clear() { b[0] = 0; }
    WStr& operator=(const wchar_t* s) { set(s); return *this; }
    WStr& operator=(const WStr& o) { set(o.b); return *this; }
    void cat(const wchar_t* s) {
        if (!s) return;
        size_t n = len();
        while (*s && n < CAP) b[n++] = *s++;
        b[n] = 0;
    }
};

struct AStr {
    char b[4096];
    size_t n = 0;
    AStr() { b[0] = 0; }
    void add(const char* p, size_t k) {
        if (k > sizeof(b) - 1 - n) k = sizeof(b) - 1 - n;
        if (k == 0) return;
        memcpy(b + n, p, k);
        n += k;
        b[n] = 0;
    }
    void add(const char* p) { add(p, strlen(p)); }
    void lower() { for (size_t i = 0; i < n; ++i) if (b[i] >= 'A' && b[i] <= 'Z') b[i] = (char)(b[i] + 32); }
    size_t find(const char* needle, size_t from = 0) const {
        size_t nl = strlen(needle);
        if (nl > n) return (size_t)-1;
        for (size_t i = from; i <= n - nl; ++i)
            if (memcmp(b + i, needle, nl) == 0) return i;
        return (size_t)-1;
    }
    size_t findChar(char c, size_t from = 0) const {
        for (size_t i = from; i < n; ++i) if (b[i] == c) return i;
        return (size_t)-1;
    }
};

#ifndef GET_X_LPARAM
#define GET_X_LPARAM(lp) ((int)(short)LOWORD(lp))
#define GET_Y_LPARAM(lp) ((int)(short)HIWORD(lp))
#endif
#ifndef LLKHF_REPEATED
#define LLKHF_REPEATED 0x80
#endif

// ---------------------------------------------------------------------------
// Constants & theme
// ---------------------------------------------------------------------------
static const wchar_t* kSettingsClass = L"AudioSwitchSettingsWnd";
static const wchar_t* kToastClass    = L"AudioSwitchToastWnd";
static const wchar_t* kMutexName     = L"Local\\AudioSwitch_SingleInstance";

static const UINT WM_TRAYICON = WM_APP + 1;
static const UINT ID_SETTINGS = 1001;
static const UINT ID_RESTART  = 1002;
static const UINT ID_EXIT     = 1003;

static const int IDC_HOTKEY   = 201;
static const int IDC_CLEAR    = 202;
static const int IDC_DEFAULT  = 203;
static const int IDC_CLOSE    = 204;
static const int IDC_EXIT     = 205;
static const int IDC_TITLE    = 206;
static const int IDC_HINT     = 207;
static const int IDC_HK_LBL   = 210;
static const int IDC_SEP1     = 211;
static const int IDC_SEP2     = 212;
static const int IDC_DEV_TOGGLE = 213;
static const int IDC_DEV_ROW_BASE = 300;

static const COLORREF C_BG     = RGB(28, 30, 34);
static const COLORREF C_CARD   = RGB(37, 40, 46);
static const COLORREF C_CARD_H = RGB(48, 52, 60);
static const COLORREF C_BORDER = RGB(62, 67, 76);
static const COLORREF C_TEXT   = RGB(232, 236, 241);
static const COLORREF C_MUTED  = RGB(148, 156, 168);
static const COLORREF C_ACCENT = RGB(86, 180, 230);
static const COLORREF C_DANGER = RGB(226, 108, 108);

static const DWORD HK_LCTRL = 0x01;
static const DWORD HK_RCTRL = 0x02;
static const DWORD HK_ALT   = 0x04;
static const DWORD HK_SHIFT = 0x08;
static const DWORD HK_WIN   = 0x10;
static const WORD  DEFAULT_SCAN = 0x28; // physical "'" key = "Э" on Russian ЙЦУКЕН

static const DWORD FADE_IN_MS  = 120;
static const DWORD HOLD_MS     = 1500;
static const DWORD FADE_OUT_MS = 450;
static const DWORD TICK_MS     = 25;

// ---------------------------------------------------------------------------
// Undocumented but stable Core Audio policy interface for setting default
// ---------------------------------------------------------------------------
static const CLSID CLSID_PolicyConfigClient = {
    0x870AF99C, 0x171D, 0x4F9E, {0xAF, 0x0D, 0xE6, 0x3D, 0xF4, 0x0C, 0x2B, 0xC9}
};
static const IID IID_IPolicyConfig = {
    0xF8679F50, 0x850A, 0x41CF, {0x9C, 0x72, 0x43, 0x0F, 0x29, 0x02, 0x90, 0xC8}
};
static const IID IID_IAudioPolicyConfigFactory = {
    0x2A59116D, 0x6C4F, 0x45E8, {0xA7, 0x4F, 0x70, 0x7E, 0x3F, 0xEF, 0x92, 0x58}
};
static const CLSID kClsidMMDeviceEnumerator = {
    0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}
};
static const IID kIidMMDeviceEnumerator = {
    0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}
};
static const PROPERTYKEY kPkeyFriendlyName = {
    {0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 14
};
static const PROPERTYKEY kPkeyDeviceDesc = {
    {0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 2
};
struct IPolicyConfig : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, BOOL, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, BOOL, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, const PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR, ERole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, BOOL) = 0;
};
struct IAudioPolicyConfigFactory : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetPersistedDefaultAudioEndpoint(
        UINT32 processId, INT flow, INT role, void* hstringDeviceId) = 0;
};

// ---------------------------------------------------------------------------
// Globals
// ---------------------------------------------------------------------------
struct Hotkey {
    DWORD mods = HK_RCTRL;
    WORD  code = DEFAULT_SCAN; // low byte = scan code, 0x100 = extended
};

static HINSTANCE g_hInst = nullptr;
static HANDLE    g_mutex = nullptr;
static HWND      g_settings = nullptr;
static HWND      g_toast = nullptr;
static HICON     g_icon = nullptr;
static HICON     g_iconSmall = nullptr;
static HHOOK     g_hook = nullptr;
static NOTIFYICONDATAW g_nid = {};
static bool      g_trayAdded = false;
static double    g_scale = 1.0;

static HFONT     g_fontTitle = nullptr;
static HFONT     g_fontBody = nullptr;
static HFONT     g_fontBold = nullptr;
static HFONT     g_fontSmall = nullptr;
static HBRUSH    g_brushBg = nullptr;

static IMMDeviceEnumerator*        g_enum = nullptr;
static IPolicyConfig*              g_policy = nullptr;
static IAudioPolicyConfigFactory*  g_policyFactory = nullptr;
typedef HRESULT (WINAPI *PFN_RoGetActivationFactory)(void*, REFIID, void**);
typedef HRESULT (WINAPI *PFN_WindowsCreateString)(PCWSTR, UINT32, void**);
typedef HRESULT (WINAPI *PFN_WindowsDeleteString)(void*);

static Hotkey      g_hotkey;
static WStr        g_currentDevice;
static WStr        g_currentDeviceId;
static bool        g_capture = false;
static int         g_hoverId = 0;
static int         g_pressedId = 0;
static WStr        g_captureError;

static bool        g_useDeviceFilter = false;
static bool        g_devicesExpanded = true;
static WStr        g_selectedDevices[MAX_DEV];
static int         g_selectedCount = 0;
static int         g_sep3Y = 344;
struct VisibleDevice { WStr id; WStr name; };
static VisibleDevice g_visible[MAX_DEV];
static int           g_visibleCount = 0;

enum ToastPhase { TP_HIDDEN, TP_FADEIN, TP_HOLD, TP_FADEOUT };
static ToastPhase  g_toastPhase = TP_HIDDEN;
static ULONGLONG   g_toastStart = 0;
static int         g_toastAlpha = 0;
static WStr        g_toastText;

static int S(int px) { return (int)(px * g_scale + 0.5); }

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
static void SetTrayTip(const wchar_t* device) {
    WStr tip(L"AudioSwitch");
    if (device && device[0]) {
        tip.cat(L"\nOutput: ");
        size_t room = 127 - tip.len();
        size_t dl = wcslen(device);
        if (dl >= room) {
            wcsncpy_s(tip.b + tip.len(), room, device, room - 2);
            tip.cat(L"\u2026");
        } else {
            tip.cat(device);
        }
    }
    wcscpy_s(g_nid.szTip, tip.c_str());
    if (g_trayAdded) Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

static void Balloon(const wchar_t* text, DWORD flags = NIIF_WARNING) {
    if (!g_trayAdded) return;
    NOTIFYICONDATAW n = g_nid;
    n.uFlags = NIF_INFO;
    n.dwInfoFlags = flags | NIIF_NOSOUND;
    n.uTimeout = 4000;
    wcscpy_s(n.szInfoTitle, L"AudioSwitch");
    wcsncpy_s(n.szInfo, text, _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

static void EnableDpiAwareness() {
    HMODULE u = GetModuleHandleW(L"user32.dll");
    if (u) {
        typedef BOOL (WINAPI *PFN)(DPI_AWARENESS_CONTEXT);
        PFN f = (PFN)(void*)GetProcAddress(u, "SetProcessDpiAwarenessContext");
        if (f && f(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) return;
    }
    SetProcessDPIAware();
}

static void ApplyDarkTitlebar(HWND hwnd) {
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark)); // IMMERSIVE_DARK_MODE
    COLORREF cap = C_BG, txt = C_TEXT;
    DwmSetWindowAttribute(hwnd, 35, &cap, sizeof(cap));   // CAPTION_COLOR (Win11)
    DwmSetWindowAttribute(hwnd, 36, &txt, sizeof(txt));   // TEXT_COLOR (Win11)
}

static HFONT MakeFont(int pixelHeight, int weight, const wchar_t* face) {
    return CreateFontW(-S(pixelHeight), 0, 0, 0, weight, 0, 0, 0,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
}

// ---------------------------------------------------------------------------
// Config (config.json next to the .exe)
// ---------------------------------------------------------------------------
static void LegacyConfigPath(WStr& out) {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    wchar_t* slash = wcsrchr(exe, L'\\');
    wchar_t* alt = wcsrchr(exe, L'/');
    if (alt && (!slash || alt > slash)) slash = alt;
    if (slash) *(slash + 1) = 0; else exe[0] = 0;
    out.set(exe);
    out.cat(L"config.json");
}

// Per-user, always writable even when installed under Program Files (x86).
static void ConfigPath(WStr& out) {
    wchar_t appdata[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr,
                                   SHGFP_TYPE_CURRENT, appdata))) {
        out.set(appdata);
        out.cat(L"\\AudioSwitch");
        CreateDirectoryW(out.c_str(), nullptr);
        out.cat(L"\\config.json");
    } else {
        LegacyConfigPath(out);
    }
}

static void AddJsonWstr(AStr& out, const wchar_t* w) {
    out.add("\"");
    for (const wchar_t* p = w; *p; ++p) {
        if (*p == L'\\') out.add("\\\\");
        else if (*p == L'\"') out.add("\\\"");
        else if (*p < 128) { char c = (char)*p; out.add(&c, 1); }
    }
    out.add("\"");
}

static bool SaveConfig() {
    WStr path;
    ConfigPath(path);
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) return false;
    AStr mods;
    const DWORD names[] = {HK_LCTRL, HK_RCTRL, HK_ALT, HK_SHIFT, HK_WIN};
    const char*  strs[]  = {"ctrl", "rctrl", "alt", "shift", "win"};
    for (int i = 0; i < 5; ++i) {
        if (g_hotkey.mods & names[i]) {
            if (mods.n > 0) mods.add(", ");
            mods.add("\"");
            mods.add(strs[i]);
            mods.add("\"");
        }
    }
    AStr devices;
    if (g_useDeviceFilter) {
        for (int i = 0; i < g_selectedCount; ++i) {
            if (i > 0) devices.add(", ");
            AddJsonWstr(devices, g_selectedDevices[i].c_str());
        }
    }
    AStr json;
    json.add("{\n  \"modifiers\": [");
    json.add(mods.b, mods.n);
    json.add("],\n  \"scanCode\": ");
    unsigned sc = (unsigned)(g_hotkey.code & 0xFF);
    char num[16]; int nd = 0;
    if (sc == 0) num[nd++] = '0';
    while (sc > 0 && nd < 15) { num[nd++] = (char)('0' + sc % 10); sc /= 10; }
    for (int i = nd - 1; i >= 0; --i) { char c = num[i]; json.add(&c, 1); }
    json.add(",\n  \"extended\": ");   json.add((g_hotkey.code & 0x100) ? "true" : "false");
    json.add(",\n  \"useDeviceFilter\": "); json.add(g_useDeviceFilter ? "true" : "false");
    json.add(",\n  \"devicesExpanded\": "); json.add(g_devicesExpanded ? "true" : "false");
    json.add(",\n  \"devices\": [");
    json.add(devices.b, devices.n);
    json.add("]\n}\n");
    size_t written = std::fwrite(json.b, 1, json.n, f);
    bool ok = (written == json.n);
    std::fclose(f);
    if (!ok) Balloon(L"Could not save settings. Check %APPDATA%\\AudioSwitch permissions.", NIIF_ERROR);
    return ok;
}

static bool ReadConfigFrom(const wchar_t* path, AStr& out) {
    FILE* f = _wfopen(path, L"rb");
    if (!f) return false;
    char buf[1024];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out.add(buf, n);
    std::fclose(f);
    return out.n > 0;
}

static void LoadConfig() {
    g_hotkey.mods = HK_RCTRL;
    g_hotkey.code = DEFAULT_SCAN;
    g_useDeviceFilter = false;
    g_devicesExpanded = true;
    g_selectedCount = 0;
    AStr text;
    WStr path;
    ConfigPath(path);
    bool migrated = false;
    if (!ReadConfigFrom(path.c_str(), text)) {
        WStr legacy;
        LegacyConfigPath(legacy);
        if (ReadConfigFrom(legacy.c_str(), text)) migrated = true;
    }
    if (text.n == 0) {
        SaveConfig();
        return;
    }
    AStr low = text;
    low.lower();
    bool warn = false;
    const size_t NPOS = (size_t)-1;
    size_t mpos = low.find("\"modifiers\"");
    if (mpos != NPOS) {
        size_t lb = text.findChar('[', mpos);
        size_t rb = lb == NPOS ? NPOS : text.findChar(']', lb);
        if (lb != NPOS && rb != NPOS) {
            DWORD parsed = 0;
            bool sawToken = false;
            for (size_t i = lb + 1; i < rb;) {
                size_t q1 = low.findChar('"', i);
                if (q1 == NPOS || q1 >= rb) break;
                size_t q2 = low.findChar('"', q1 + 1);
                if (q2 == NPOS || q2 > rb) break;
                size_t vlen = q2 - q1 - 1;
                sawToken = true;
                auto eq = [&](const char* s) { return vlen == strlen(s) && memcmp(low.b + q1 + 1, s, vlen) == 0; };
                if      (eq("ctrl") || eq("lctrl")) parsed |= HK_LCTRL;
                else if (eq("rctrl"))                parsed |= HK_RCTRL;
                else if (eq("alt"))                  parsed |= HK_ALT;
                else if (eq("shift"))                parsed |= HK_SHIFT;
                else if (eq("win"))                  parsed |= HK_WIN;
                else warn = true;
                i = q2 + 1;
            }
            if (sawToken && parsed != 0) g_hotkey.mods = parsed;
            else warn = true;
        } else warn = true;
    } else warn = true;

    size_t spos = low.find("\"scancode\"");
    if (spos != NPOS) {
        size_t colon = text.findChar(':', spos);
        if (colon != NPOS) {
            long v = std::strtol(text.b + colon + 1, nullptr, 10);
            if (v >= 1 && v <= 0x7F) g_hotkey.code = (WORD)v;
            else warn = true;
        }
    } else warn = true;

    size_t epos = low.find("\"extended\"");
    if (epos != NPOS) {
        size_t colon = low.findChar(':', epos);
        if (colon != NPOS) {
            size_t t = low.find("true", colon);
            size_t f = low.find("false", colon);
            if (t != NPOS && (f == NPOS || t < f))
                g_hotkey.code |= 0x100;
        }
    }
    size_t upos = low.find("\"usedevicefilter\"");
    if (upos != NPOS) {
        size_t colon = text.findChar(':', upos);
        if (colon != NPOS) {
            size_t t = low.find("true", colon);
            size_t f = low.find("false", colon);
            if (t != NPOS && (f == NPOS || t < f)) g_useDeviceFilter = true;
            else if (f != NPOS && (t == NPOS || f < t)) g_useDeviceFilter = false;
        }
    }
    size_t xpos = low.find("\"devicesexpanded\"");
    if (xpos != NPOS) {
        size_t colon = low.findChar(':', xpos);
        if (colon != NPOS) {
            size_t t = low.find("true", colon);
            size_t f = low.find("false", colon);
            if (f != NPOS && (t == NPOS || f < t)) g_devicesExpanded = false;
        }
    }
    size_t dpos = low.find("\"devices\"");
    if (dpos != NPOS) {
        size_t lb = text.findChar('[', dpos);
        size_t rb = lb == NPOS ? NPOS : text.findChar(']', lb);
        if (lb != NPOS && rb != NPOS) {
            for (size_t i = lb + 1; i < rb;) {
                size_t q1 = text.findChar('"', i);
                if (q1 == NPOS || q1 >= rb) break;
                size_t q2 = q1 + 1;
                WStr id;
                int n = 0;
                while (q2 < rb && text.b[q2] != '"') {
                    wchar_t ch = (wchar_t)(unsigned char)text.b[q2];
                    if (ch == L'\\' && q2 + 1 < rb) {
                        ch = (wchar_t)(unsigned char)text.b[++q2];
                    }
                    if (n < (int)WStr::CAP) id.b[n++] = ch;
                    ++q2;
                }
                id.b[n] = 0;
                if (n > 0 && g_selectedCount < MAX_DEV) g_selectedDevices[g_selectedCount++] = id;
                i = (q2 < rb) ? q2 + 1 : rb;
            }
        }
    }
    if (warn || migrated) SaveConfig(); // normalize bad fields or persist migrated config
    if (warn) Balloon(L"config.json had invalid values; defaults were restored.", NIIF_WARNING);
}

// ---------------------------------------------------------------------------
// Hotkey formatting (US physical key labels — English UI on any layout)
// ---------------------------------------------------------------------------
static const wchar_t* KeyName(WORD code) {
    static const wchar_t* names[0x60] = {
        /* 0x00 */ nullptr, L"Esc", L"1", L"2", L"3", L"4", L"5", L"6", L"7", L"8", L"9", L"0", L"-", L"=", L"Bksp", L"Tab",
        /* 0x10 */ L"Q", L"W", L"E", L"R", L"T", L"Y", L"U", L"I", L"O", L"P", L"[", L"]", L"Enter", L"Ctrl", L"A", L"S",
        /* 0x20 */ L"D", L"F", L"G", L"H", L"J", L"K", L"L", L";", L"'", L"`", L"Shift", L"\\", L"Z", L"X", L"C", L"V",
        /* 0x30 */ L"B", L"N", L"M", L",", L".", L"/", L"Shift", L"*", L"Alt", L"Space", L"Caps", L"F1", L"F2", L"F3", L"F4", L"F5",
        /* 0x40 */ L"F6", L"F7", L"F8", L"F9", L"F10", L"Num", L"Scroll", L"Num7", L"Num8", L"Num9", L"Num-", L"Num4", L"Num5", L"Num6", L"Num+", L"Num1",
        /* 0x50 */ L"Num2", L"Num3", L"Num0", L"Num.", L"", L"", L"\\", L"F11", L"F12"
    };
    bool ext = (code & 0x100) != 0;
    BYTE scan = (BYTE)(code & 0xFF);
    if (ext) {
        switch (scan) {
            case 0x1C: return L"NumEnter";
            case 0x1D: return L"RCtrl";
            case 0x35: return L"Num/";
            case 0x37: return L"PrtSc";
            case 0x38: return L"RAlt";
            case 0x47: return L"Home";
            case 0x48: return L"Up";
            case 0x49: return L"PgUp";
            case 0x4B: return L"Left";
            case 0x4D: return L"Right";
            case 0x4F: return L"End";
            case 0x50: return L"Down";
            case 0x51: return L"PgDn";
            case 0x52: return L"Insert";
            case 0x53: return L"Delete";
            case 0x5B: return L"LWin";
            case 0x5C: return L"RWin";
            default: return L"Key";
        }
    }
    if (scan < 0x60 && names[scan]) return names[scan];
    return L"Key";
}

static WStr FormatHotkey(const Hotkey& h) {
    WStr s;
    if (h.code == 0) { s.set(L"Unassigned"); return s; }
    if (h.mods & HK_LCTRL) s.cat(L"Ctrl + ");
    if (h.mods & HK_RCTRL) s.cat(L"RCtrl + ");
    if (h.mods & HK_ALT)   s.cat(L"Alt + ");
    if (h.mods & HK_SHIFT) s.cat(L"Shift + ");
    if (h.mods & HK_WIN)   s.cat(L"Win + ");
    s.cat(KeyName(h.code));
    return s;
}

static DWORD CurrentMods() {
    DWORD m = 0;
    if (GetAsyncKeyState(VK_LCONTROL) & 0x8000) m |= HK_LCTRL;
    if (GetAsyncKeyState(VK_RCONTROL) & 0x8000) m |= HK_RCTRL;
    if ((GetAsyncKeyState(VK_LMENU)    & 0x8000) || (GetAsyncKeyState(VK_RMENU)    & 0x8000)) m |= HK_ALT;
    if ((GetAsyncKeyState(VK_LSHIFT)   & 0x8000) || (GetAsyncKeyState(VK_RSHIFT)   & 0x8000)) m |= HK_SHIFT;
    if ((GetAsyncKeyState(VK_LWIN)     & 0x8000) || (GetAsyncKeyState(VK_RWIN)     & 0x8000)) m |= HK_WIN;
    return m;
}

static bool IsModifierVk(int vk) {
    return vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU ||
           vk == VK_LWIN || vk == VK_RWIN || vk == VK_LCONTROL || vk == VK_RCONTROL ||
           vk == VK_LSHIFT || vk == VK_RSHIFT || vk == VK_LMENU || vk == VK_RMENU;
}

// ---------------------------------------------------------------------------
// Core Audio
// ---------------------------------------------------------------------------
static void ReleaseAudio() {
    if (g_policyFactory) { g_policyFactory->Release(); g_policyFactory = nullptr; }
    if (g_policy) { g_policy->Release(); g_policy = nullptr; }
    if (g_enum)   { g_enum->Release();   g_enum = nullptr; }
}

static bool InitAudio() {
    ReleaseAudio();
    HRESULT hr = CoCreateInstance(kClsidMMDeviceEnumerator, nullptr, CLSCTX_ALL,
                                  kIidMMDeviceEnumerator, (void**)&g_enum);
    if (FAILED(hr)) return false;
    hr = CoCreateInstance(CLSID_PolicyConfigClient, nullptr, CLSCTX_ALL,
                          IID_IPolicyConfig, (void**)&g_policy);
    if (SUCCEEDED(hr)) return true;
    // Fallback: WinRT internal audio policy factory on newer Windows 11 builds.
    HMODULE combase = LoadLibraryW(L"combase.dll");
    if (combase) {
        PFN_RoGetActivationFactory ro = (PFN_RoGetActivationFactory)(void*)
            GetProcAddress(combase, "RoGetActivationFactory");
        if (ro) {
            void* name = nullptr;
            PFN_WindowsCreateString mk = (PFN_WindowsCreateString)(void*)
                GetProcAddress(combase, "WindowsCreateString");
            if (mk && SUCCEEDED(mk(L"Windows.Media.Internal.AudioPolicyConfig", 40, &name))) {
                void* factory = nullptr;
                hr = ro(name, IID_IAudioPolicyConfigFactory, &factory);
                if (SUCCEEDED(hr) && factory) {
                    g_policyFactory = (IAudioPolicyConfigFactory*)factory;
                }
                PFN_WindowsDeleteString del = (PFN_WindowsDeleteString)(void*)
                    GetProcAddress(combase, "WindowsDeleteString");
                if (del && name) del(name);
            }
        }
    }
    return g_policy != nullptr || g_policyFactory != nullptr;
}

// Build the WinRT-style device ID required by SetPersistedDefaultAudioEndpoint.
static void MakeWinRtDeviceId(const wchar_t* endpointId, WStr& out) {
    static const wchar_t* kPrefix = L"\\\\?\\SWD#MMDEVAPI#";
    static const wchar_t* kSuffix = L"#{e6327cad-dcec-4949-ae8a-991e976a79d2}";
    const wchar_t* core = endpointId;
    size_t plen = wcslen(kPrefix);
    if (wcsncmp(core, kPrefix, plen) == 0) core += plen;
    WStr tmp(core);
    size_t slen = wcslen(kSuffix);
    size_t tlen = tmp.len();
    if (tlen >= slen && _wcsicmp(tmp.b + tlen - slen, kSuffix) == 0)
        tmp.b[tlen - slen] = 0;
    out.set(kPrefix);
    out.cat(tmp.b);
    out.cat(kSuffix);
}

static HRESULT ApplyDefaultOutput(const wchar_t* endpointId) {
    if (g_policy) {
        HRESULT hr = g_policy->SetDefaultEndpoint(endpointId, eConsole);
        if (FAILED(hr)) return hr;
        g_policy->SetDefaultEndpoint(endpointId, eMultimedia);
        g_policy->SetDefaultEndpoint(endpointId, eCommunications);
        return S_OK;
    }
    if (g_policyFactory) {
        HMODULE combase = GetModuleHandleW(L"combase.dll");
        if (!combase) return E_FAIL;
        PFN_WindowsCreateString mk = (PFN_WindowsCreateString)(void*)
            GetProcAddress(combase, "WindowsCreateString");
        PFN_WindowsDeleteString del = (PFN_WindowsDeleteString)(void*)
            GetProcAddress(combase, "WindowsDeleteString");
        if (!mk || !del) return E_FAIL;
        WStr wrId;
        MakeWinRtDeviceId(endpointId, wrId);
        void* hs = nullptr;
        HRESULT hr = mk(wrId.c_str(), (UINT32)wrId.len(), &hs);
        if (FAILED(hr)) return hr;
        const ERole roles[] = {eConsole, eMultimedia, eCommunications};
        hr = g_policyFactory->SetPersistedDefaultAudioEndpoint(0, eRender, roles[0], hs);
        for (int i = 1; i < 3 && SUCCEEDED(hr); ++i)
            g_policyFactory->SetPersistedDefaultAudioEndpoint(0, eRender, roles[i], hs);
        del(hs);
        return hr;
    }
    return E_FAIL;
}

static WStr DeviceName(IMMDevice* dev) {
    WStr name;
    IPropertyStore* ps = nullptr;
    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &ps)) && ps) {
        PROPVARIANT pv;
        PropVariantInit(&pv);
        if (SUCCEEDED(ps->GetValue(kPkeyFriendlyName, &pv))) {
            if (pv.vt == VT_LPWSTR && pv.pwszVal) name = pv.pwszVal;
            PropVariantClear(&pv);
        }
        ps->Release();
    }
    if (name.empty()) {
        IPropertyStore* ps2 = nullptr;
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &ps2)) && ps2) {
            PROPVARIANT pv;
            PropVariantInit(&pv);
            if (SUCCEEDED(ps2->GetValue(kPkeyDeviceDesc, &pv))) {
                if (pv.vt == VT_LPWSTR && pv.pwszVal) name = pv.pwszVal;
                PropVariantClear(&pv);
            }
            ps2->Release();
        }
    }
    if (name.empty()) name = L"Audio output";
    return name;
}

static WStr DefaultOutputId(WStr* nameOut = nullptr) {
    WStr id;
    if (!g_enum) return id;
    IMMDevice* dev = nullptr;
    if (SUCCEEDED(g_enum->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) && dev) {
        LPWSTR wid = nullptr;
        if (SUCCEEDED(dev->GetId(&wid)) && wid) { id = wid; CoTaskMemFree(wid); }
        if (nameOut) *nameOut = DeviceName(dev);
        dev->Release();
    }
    return id;
}

struct OutDevice { WStr id; WStr name; };
struct DeviceList { OutDevice items[MAX_DEV]; int count = 0; };

static DeviceList ActiveOutputs() {
    DeviceList list;
    if (!g_enum) return list;
    IMMDeviceCollection* coll = nullptr;
    if (FAILED(g_enum->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &coll)) || !coll)
        return list;
    UINT count = 0;
    if (SUCCEEDED(coll->GetCount(&count))) {
        for (UINT i = 0; i < count && list.count < MAX_DEV; ++i) {
            IMMDevice* dev = nullptr;
            if (SUCCEEDED(coll->Item(i, &dev)) && dev) {
                DWORD state = 0;
                if (SUCCEEDED(dev->GetState(&state)) && state == DEVICE_STATE_ACTIVE) {
                    LPWSTR wid = nullptr;
                    if (SUCCEEDED(dev->GetId(&wid)) && wid) {
                        OutDevice& d = list.items[list.count++];
                        d.id = wid;
                        d.name = DeviceName(dev);
                        CoTaskMemFree(wid);
                    }
                }
                dev->Release();
            }
        }
    }
    coll->Release();
    return list;
}

// ---------------------------------------------------------------------------
// Device pool
// ---------------------------------------------------------------------------
static void RebuildDeviceRows();

static bool DeviceInPool(const wchar_t* id) {
    if (!g_useDeviceFilter) return true;
    for (int i = 0; i < g_selectedCount; ++i)
        if (wcscmp(g_selectedDevices[i].c_str(), id) == 0) return true;
    return false;
}

static void SetDeviceInPool(const wchar_t* id, bool add) {
    if (!g_useDeviceFilter) {
        // Materialize all active outputs as an explicit pool on first change.
        DeviceList all = ActiveOutputs();
        g_selectedCount = 0;
        for (int i = 0; i < all.count && g_selectedCount < MAX_DEV; ++i)
            g_selectedDevices[g_selectedCount++] = all.items[i].id;
        g_useDeviceFilter = true;
    }
    int found = -1;
    for (int i = 0; i < g_selectedCount; ++i)
        if (wcscmp(g_selectedDevices[i].c_str(), id) == 0) { found = i; break; }
    if (add && found < 0 && g_selectedCount < MAX_DEV) {
        g_selectedDevices[g_selectedCount++] = id;
    } else if (!add && found >= 0) {
        for (int i = found; i + 1 < g_selectedCount; ++i)
            g_selectedDevices[i] = g_selectedDevices[i + 1];
        --g_selectedCount;
    }
    SaveConfig();
    if (g_settings) {
        for (int i = 0; i < g_visibleCount; ++i) {
            HWND row = GetDlgItem(g_settings, IDC_DEV_ROW_BASE + i);
            if (row) InvalidateRect(row, nullptr, FALSE);
        }
        HWND toggle = GetDlgItem(g_settings, IDC_DEV_TOGGLE);
        if (toggle) InvalidateRect(toggle, nullptr, FALSE);
    }
}

// ---------------------------------------------------------------------------
// Toast (top-left, single reusable window, time-based fade)
// ---------------------------------------------------------------------------
static void ApplyToastAlpha(int alpha) {
    if (g_toast) SetLayeredWindowAttributes(g_toast, 0, (BYTE)alpha, LWA_ALPHA);
}

static void ShowToast(const wchar_t* device) {
    if (!device || !device[0]) return;
    g_toastText = device;
    ULONGLONG now = GetTickCount64();
    if (g_toastPhase == TP_HIDDEN) {
        g_toastAlpha = 0;
        g_toastPhase = TP_FADEIN;
        g_toastStart = now;
        ShowWindow(g_toast, SW_SHOWNA);
        SetTimer(g_toast, 1, TICK_MS, nullptr);
        ApplyToastAlpha(0);
    } else if (g_toastPhase == TP_FADEOUT) {
        // Smoothly recover from partial fade without a jump.
        ULONGLONG back = (ULONGLONG)((g_toastAlpha * FADE_IN_MS) / 255);
        g_toastPhase = TP_FADEIN;
        g_toastStart = now > back ? now - back : 0;
    } else if (g_toastPhase == TP_HOLD) {
        // Already opaque: extend the hold from now.
        g_toastStart = now;
    }
    // TP_FADEIN: keep fading in smoothly, just update text.
    InvalidateRect(g_toast, nullptr, FALSE);
}

static void TickToast() {
    if (g_toastPhase == TP_HIDDEN) return;
    ULONGLONG now = GetTickCount64();
    ULONGLONG el = now - g_toastStart;
    int oldAlpha = g_toastAlpha;
    if (g_toastPhase == TP_FADEIN) {
        if (el >= FADE_IN_MS) {
            g_toastAlpha = 255;
            g_toastPhase = TP_HOLD;
            g_toastStart = now;
        } else {
            g_toastAlpha = (int)((el * 255) / FADE_IN_MS);
        }
    } else if (g_toastPhase == TP_HOLD) {
        g_toastAlpha = 255;
        if (el >= HOLD_MS) { g_toastPhase = TP_FADEOUT; g_toastStart = now; }
    } else if (g_toastPhase == TP_FADEOUT) {
        if (el >= FADE_OUT_MS) {
            g_toastAlpha = 0;
            g_toastPhase = TP_HIDDEN;
            ShowWindow(g_toast, SW_HIDE);
            KillTimer(g_toast, 1);
            ApplyToastAlpha(0);
            return;
        }
        g_toastAlpha = 255 - (int)((el * 255) / FADE_OUT_MS);
    }
    if (g_toastAlpha != oldAlpha) ApplyToastAlpha(g_toastAlpha);
    InvalidateRect(g_toast, nullptr, FALSE);
}

static void DrawRounded(HDC dc, RECT r, int rad, COLORREF fill, COLORREF border) {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HBRUSH oldBr = (HBRUSH)SelectObject(dc, br);
    HPEN oldPen = (HPEN)SelectObject(dc, pen);
    RoundRect(dc, r.left, r.top, r.right - 1, r.bottom - 1, rad * 2, rad * 2);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBr);
    DeleteObject(pen);
    DeleteObject(br);
}

static void PaintToast(HDC dc) {
    RECT rc;
    GetClientRect(g_toast, &rc);
    int w = rc.right, h = rc.bottom;

    // Off-screen buffer for flicker-free rapid updates
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, w, h);
    HGDIOBJ old = SelectObject(mem, bmp);
    HBRUSH bg = CreateSolidBrush(C_BG);
    FillRect(mem, &rc, bg);
    DeleteObject(bg);

    RECT card = {0, 0, w, h};
    DrawRounded(mem, card, S(10), C_CARD, C_BORDER);

    // Speaker icon in a small monochrome rounded badge
    int bx = S(16), by = S(18), bs = S(44);
    RECT badge = {bx, by, bx + bs, by + bs};
    DrawRounded(mem, badge, S(8), RGB(44, 47, 52), C_BORDER);
    // speaker body
    HBRUSH light = CreateSolidBrush(C_TEXT);
    RECT spk = {bx + S(11), by + S(18), bx + S(17), by + S(27)};
    FillRect(mem, &spk, light);
    POINT cone[4] = {
        {bx + S(15), by + S(17)},
        {bx + S(23), by + S(11)},
        {bx + S(23), by + S(34)},
        {bx + S(15), by + S(28)}
    };
    Polygon(mem, cone, 4);
    DeleteObject(light);
    HPEN wave = CreatePen(PS_SOLID, S(2), C_MUTED);
    HPEN oldPen = (HPEN)SelectObject(mem, wave);
    POINT w1[3] = {{bx + S(27), by + S(17)}, {bx + S(30), by + S(22)}, {bx + S(27), by + S(27)}};
    POINT w2[3] = {{bx + S(31), by + S(13)}, {bx + S(36), by + S(22)}, {bx + S(31), by + S(31)}};
    Polyline(mem, w1, 3);
    Polyline(mem, w2, 3);
    SelectObject(mem, oldPen);
    DeleteObject(wave);

    int tx = bx + bs + S(14);
    int tw = w - tx - S(16);
    RECT rTitle = {tx, S(16), tx + tw, S(36)};
    RECT rName  = {tx, S(37), tx + tw, S(66)};
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, C_MUTED);
    SelectObject(mem, g_fontSmall);
    DrawTextW(mem, L"Audio Output", -1, &rTitle, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    SetTextColor(mem, C_TEXT);
    SelectObject(mem, g_fontBold);
    DrawTextW(mem, g_toastText.c_str(), -1, &rName, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

    BitBlt(dc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}

static LRESULT CALLBACK ToastProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            PaintToast(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND: return TRUE;
        case WM_TIMER:
            if (wp == 1) TickToast();
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------------------
// Settings window (owner-drawn dark controls)
// ---------------------------------------------------------------------------
static void DrawButton(HDC dc, int id, RECT r, const wchar_t* text, HFONT font,
                       COLORREF textColor, bool activeAccent, bool pressed, bool hover) {
    COLORREF fill = C_CARD;
    COLORREF border = C_BORDER;
    if (id == IDC_EXIT) {
        fill = hover ? RGB(70, 36, 38) : RGB(52, 32, 34);
        border = hover ? C_DANGER : RGB(96, 48, 50);
        textColor = hover ? C_DANGER : RGB(178, 102, 102);
    } else if (activeAccent) {
        fill = RGB(34, 52, 66); border = C_ACCENT;
    } else if (pressed) {
        fill = RGB(52, 56, 64);
    } else if (hover) {
        fill = C_CARD_H; border = RGB(80, 88, 100);
    }
    if (pressed && id != IDC_EXIT) { r.top += 1; r.left += 1; }
    DrawRounded(dc, r, S(6), fill, border);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, textColor);
    SelectObject(dc, font);
    UINT flags = DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS;
    if (id == IDC_HOTKEY) {
        flags = DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS;
        r.left += S(12);
        r.right -= S(12);
    } else if (id == IDC_DEV_TOGGLE) {
        int inPool = g_useDeviceFilter ? g_selectedCount : g_visibleCount;
        WStr label(L"Output devices (");
        wchar_t num[16];
        if (inPool == 0) { num[0] = L'0'; num[1] = 0; }
        else {
            wchar_t rev[16]; int nd = 0;
            while (inPool > 0 && nd < 15) { rev[nd++] = (wchar_t)(L'0' + inPool % 10); inPool /= 10; }
            for (int i = 0; i < nd; ++i) num[i] = rev[nd - 1 - i];
            num[nd] = 0;
        }
        label.cat(num);
        label.cat(L")");
        SetTextColor(dc, C_TEXT);
        RECT lr = {r.left + S(12), r.top, r.right - S(40), r.bottom};
        DrawTextW(dc, label.c_str(), -1, &lr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        SetTextColor(dc, C_MUTED);
        SelectObject(dc, g_fontBold);
        RECT cr = {r.right - S(36), r.top, r.right - S(10), r.bottom};
        DrawTextW(dc, g_devicesExpanded ? L"\u25B2" : L"\u25BC", -1, &cr,
                  DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        return;
    }
    DrawTextW(dc, text, -1, &r, flags);
    if (id == IDC_HOTKEY && !g_capture && g_captureError.empty()) {
        SetTextColor(dc, C_MUTED);
        SelectObject(dc, g_fontSmall);
        RECT hint = {r.right - S(100), r.top, r.right, r.bottom};
        DrawTextW(dc, L"Click to change", -1, &hint, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
    }
}

static void DrawDeviceRow(HDC dc, RECT r, int index, bool hover) {
    if (index < 0 || index >= g_visibleCount) return;
    bool inPool = DeviceInPool(g_visible[index].id.c_str());
    bool isDefault = !g_currentDeviceId.empty() &&
                     wcscmp(g_visible[index].id.c_str(), g_currentDeviceId.c_str()) == 0;
    DrawRounded(dc, r, S(6), hover ? C_CARD_H : C_CARD, hover ? RGB(80, 88, 100) : C_BORDER);
    int h = r.bottom - r.top;
    int b = S(20);
    int by = r.top + (h - b) / 2;
    RECT badge = {r.left + S(8), by, r.left + S(8) + b, by + b};
    DrawRounded(dc, badge, S(5), inPool ? RGB(34, 58, 72) : RGB(30, 33, 38),
                inPool ? C_ACCENT : C_BORDER);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, inPool ? C_ACCENT : C_MUTED);
    SelectObject(dc, g_fontBold);
    DrawTextW(dc, inPool ? L"\u2713" : L"+", -1, &badge,
              DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    RECT name = {r.left + S(36), r.top, r.right - S(22), r.bottom};
    SetTextColor(dc, C_TEXT);
    SelectObject(dc, g_fontBody);
    DrawTextW(dc, g_visible[index].name.c_str(), -1, &name,
              DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    if (isDefault) {
        int mid = r.top + h / 2;
        HBRUSH br = CreateSolidBrush(C_ACCENT);
        HBRUSH old = (HBRUSH)SelectObject(dc, br);
        Ellipse(dc, r.right - S(16), mid - S(3), r.right - S(10), mid + S(3));
        SelectObject(dc, old);
        DeleteObject(br);
    }
}

static void RefreshCurrentDevice() {
    WStr name;
    WStr id = DefaultOutputId(&name);
    g_currentDevice = name;
    g_currentDeviceId = id;
    SetTrayTip(g_currentDevice.c_str());
}

static void RebuildDeviceRows() {
    if (!g_settings) return;
    for (int i = 0; i < g_visibleCount; ++i) {
        HWND c = GetDlgItem(g_settings, IDC_DEV_ROW_BASE + i);
        if (c) DestroyWindow(c);
    }
    g_visibleCount = 0;
    DeviceList all = ActiveOutputs();
    for (int i = 0; i < all.count && i < MAX_DEV; ++i) {
        g_visible[i].id = all.items[i].id;
        g_visible[i].name = all.items[i].name;
        ++g_visibleCount;
    }
    if (g_devicesExpanded) {
        for (int i = 0; i < g_visibleCount; ++i) {
            CreateWindowExW(0, L"BUTTON", L"",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                S(22), S(254 + i * 28), S(336), S(26),
                g_settings, (HMENU)(INT_PTR)(IDC_DEV_ROW_BASE + i), g_hInst, nullptr);
        }
    }
    int rows = g_devicesExpanded ? g_visibleCount : 0;
    g_sep3Y = 254 + rows * 28 + 6;
    int btnY = g_sep3Y + 18;
    int winH = btnY + 44;
    auto move = [&](int id, int x, int y, int w, int h) {
        HWND c = GetDlgItem(g_settings, id);
        if (c) SetWindowPos(c, nullptr, S(x), S(y), S(w), S(h), SWP_NOZORDER);
    };
    move(IDC_CLOSE, 286, btnY, 72, 30);
    move(IDC_EXIT, 22, btnY + 3, 52, 24);
    RECT adj = {0, 0, S(380), S(winH)};
    AdjustWindowRectEx(&adj, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, 0);
    SetWindowPos(g_settings, nullptr, 0, 0, adj.right - adj.left,
                 adj.bottom - adj.top, SWP_NOMOVE | SWP_NOZORDER);
    InvalidateRect(g_settings, nullptr, FALSE);
}

static LRESULT CALLBACK SettingsProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND: {
            HDC dc = (HDC)wp;
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect(dc, &rc, g_brushBg);
            return TRUE;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            HPEN pen = CreatePen(PS_SOLID, 1, C_BORDER);
            HPEN old = (HPEN)SelectObject(dc, pen);
            int ys[3] = {S(61), S(208), S(g_sep3Y)};
            for (int i = 0; i < 3; ++i) {
                MoveToEx(dc, S(22), ys[i], nullptr);
                LineTo(dc, S(358), ys[i]);
            }
            SelectObject(dc, old);
            DeleteObject(pen);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_CREATE: {
            g_settings = hwnd;
            ApplyDarkTitlebar(hwnd);
            g_fontTitle = MakeFont(20, 700, L"Segoe UI");
            g_fontBody  = MakeFont(13, 400, L"Segoe UI");
            g_fontBold  = MakeFont(14, 600, L"Segoe UI");
            g_fontSmall = MakeFont(11, 400, L"Segoe UI");
            g_brushBg   = CreateSolidBrush(C_BG);

            auto addText = [&](int id, const wchar_t* txt, int x, int y, int w, int h,
                               HFONT font, DWORD style = SS_LEFT) {
                HWND c = CreateWindowExW(0, L"STATIC", txt,
                    WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h),
                    hwnd, (HMENU)(INT_PTR)id, g_hInst, nullptr);
                SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
                return c;
            };
            auto addBtn = [&](int id, const wchar_t* txt, int x, int y, int w, int h) {
                return CreateWindowExW(0, L"BUTTON", txt,
                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                    S(x), S(y), S(w), S(h),
                    hwnd, (HMENU)(INT_PTR)id, g_hInst, nullptr);
            };

            addText(IDC_TITLE, L"AudioSwitch", 22, 18, 300, 32, g_fontTitle);
            addText(IDC_HK_LBL, L"Switch hotkey", 22, 74, 300, 20, g_fontBody);
            addBtn(IDC_HOTKEY, L"", 22, 100, 336, 40);
            addText(IDC_HINT, L"Default: RCtrl + ' (apostrophe key).",
                    22, 148, 336, 18, g_fontSmall);
            addBtn(IDC_CLEAR, L"Clear", 22, 174, 76, 28);
            addBtn(IDC_DEFAULT, L"Default", 106, 174, 76, 28);
            addBtn(IDC_DEV_TOGGLE, L"", 22, 218, 336, 30);
            addBtn(IDC_CLOSE, L"Close", 286, 358, 72, 30);
            HWND exitBtn = addBtn(IDC_EXIT, L"Exit", 22, 361, 52, 24);
            SendMessageW(exitBtn, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
            RebuildDeviceRows();
            return 0;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC dc = (HDC)wp;
            int id = GetDlgCtrlID((HWND)lp);
            SetBkMode(dc, TRANSPARENT);
            if (id == IDC_HINT) SetTextColor(dc, C_MUTED);
            else SetTextColor(dc, C_TEXT);
            return (LRESULT)g_brushBg;
        }
        case WM_DRAWITEM: {
            DRAWITEMSTRUCT* dis = (DRAWITEMSTRUCT*)lp;
            int id = (int)dis->CtlID;
            if (id >= IDC_DEV_ROW_BASE && id < IDC_DEV_ROW_BASE + MAX_DEV) {
                DrawDeviceRow(dis->hDC, dis->rcItem, id - IDC_DEV_ROW_BASE,
                              g_hoverId == id);
                return TRUE;
            }
            WStr txt;
            HFONT font = g_fontBody;
            COLORREF color = C_TEXT;
            bool accent = false, pressed = (g_pressedId == id), hover = (g_hoverId == id);
            switch (id) {
                case IDC_HOTKEY:
                    if (g_capture) { txt = g_captureError.empty() ? L"Press keys\u2026 (Esc to cancel)" : g_captureError.c_str(); accent = true; color = g_captureError.empty() ? C_ACCENT : C_DANGER; }
                    else txt = FormatHotkey(g_hotkey);
                    font = g_fontBold;
                    break;
                case IDC_CLEAR:  txt = L"Clear";   break;
                case IDC_DEFAULT:txt = L"Default"; break;
                case IDC_CLOSE:  txt = L"Close";   accent = true; break;
                case IDC_EXIT:   txt = L"Exit";    break;
                default: return TRUE;
            }
            DrawButton(dis->hDC, id, dis->rcItem, txt.c_str(), font, color, accent, pressed, hover);
            return TRUE;
        }
        case WM_MOUSEMOVE: {
            POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            HWND child = ChildWindowFromPoint(hwnd, pt);
            int id = child ? GetDlgCtrlID(child) : 0;
            if (id != g_hoverId) {
                g_hoverId = id;
                InvalidateRect(hwnd, nullptr, FALSE);
                TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            HWND child = ChildWindowFromPoint(hwnd, pt);
            int id = child ? GetDlgCtrlID(child) : 0;
            if (id && id != IDC_HOTKEY) {
                g_pressedId = id;
                InvalidateRect(child, nullptr, FALSE);
            }
            break;
        }
        case WM_LBUTTONUP:
            if (g_pressedId) {
                HWND child = GetDlgItem(hwnd, g_pressedId);
                int id = g_pressedId;
                g_pressedId = 0;
                if (child) InvalidateRect(child, nullptr, FALSE);
                (void)id;
            }
            break;
        case WM_MOUSELEAVE:
            if (g_hoverId != 0) { g_hoverId = 0; InvalidateRect(hwnd, nullptr, FALSE); }
            return 0;
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            if (!g_capture) break;
            int vk = (int)wp;
            if (vk == VK_ESCAPE) {
                g_capture = false;
                g_captureError.clear();
                InvalidateRect(GetDlgItem(hwnd, IDC_HOTKEY), nullptr, FALSE);
                return 0;
            }
            if (IsModifierVk(vk)) return 0;
            DWORD mods = CurrentMods();
            if (mods == 0) {
                g_captureError = L"Hold Ctrl, Alt, Shift or Win";
                InvalidateRect(GetDlgItem(hwnd, IDC_HOTKEY), nullptr, FALSE);
                return 0;
            }
            WORD code = (WORD)(((lp >> 16) & 0xFF) & 0xFF);
            if (lp & (1ULL << 24)) code |= 0x100;
            if (code == 0) return 0;
            g_hotkey.mods = mods;
            g_hotkey.code = code;
            g_capture = false;
            g_captureError.clear();
            SaveConfig();
            InvalidateRect(GetDlgItem(hwnd, IDC_HOTKEY), nullptr, FALSE);
            return 0;
        }
        case WM_COMMAND: {
            int id = LOWORD(wp);
            switch (id) {
                case IDC_HOTKEY:
                    g_capture = !g_capture;
                    g_captureError.clear();
                    InvalidateRect(GetDlgItem(hwnd, IDC_HOTKEY), nullptr, FALSE);
                    SetFocus(hwnd);
                    return 0;
                case IDC_CLEAR:
                    g_capture = false;
                    g_captureError.clear();
                    g_hotkey.code = 0;
                    SaveConfig();
                    InvalidateRect(GetDlgItem(hwnd, IDC_HOTKEY), nullptr, FALSE);
                    return 0;
                case IDC_DEFAULT:
                    g_capture = false;
                    g_captureError.clear();
                    g_hotkey.mods = HK_RCTRL;
                    g_hotkey.code = DEFAULT_SCAN;
                    SaveConfig();
                    InvalidateRect(GetDlgItem(hwnd, IDC_HOTKEY), nullptr, FALSE);
                    return 0;
                case IDC_DEV_TOGGLE:
                    g_devicesExpanded = !g_devicesExpanded;
                    SaveConfig();
                    RebuildDeviceRows();
                    return 0;
                case IDC_CLOSE:
                    g_capture = false;
                    ShowWindow(hwnd, SW_HIDE);
                    return 0;
                case IDC_EXIT:
                    PostQuitMessage(0);
                    return 0;
            }
            if (id >= IDC_DEV_ROW_BASE && id < IDC_DEV_ROW_BASE + MAX_DEV) {
                int idx = id - IDC_DEV_ROW_BASE;
                if (idx < g_visibleCount) {
                    bool inPool = DeviceInPool(g_visible[idx].id.c_str());
                    SetDeviceInPool(g_visible[idx].id.c_str(), !inPool);
                }
                return 0;
            }
            return 0;
        }
        case WM_TRAYICON: {
            if (lp == WM_RBUTTONUP || lp == WM_LBUTTONUP) {
                HMENU menu = CreatePopupMenu();
                AppendMenuW(menu, MF_STRING, ID_SETTINGS, L"Settings");
                AppendMenuW(menu, MF_STRING, ID_RESTART,  L"Restart");
                AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(menu, MF_STRING, ID_EXIT,     L"Exit");
                POINT pt;
                GetCursorPos(&pt);
                SetForegroundWindow(hwnd);
                TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_LEFTALIGN,
                                 pt.x, pt.y, hwnd, nullptr);
                PostMessageW(hwnd, WM_NULL, 0, 0);
                DestroyMenu(menu);
                return 0;
            }
            if (lp == WM_LBUTTONDBLCLK) {
                ShowWindow(hwnd, SW_SHOW);
                SetForegroundWindow(hwnd);
                return 0;
            }
            return 0;
        }
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

#include "icon.h"

// ---------------------------------------------------------------------------
// Hotkey hook & device switching
// ---------------------------------------------------------------------------
static void SwitchOutput();

static bool HotkeyMatches(WORD code, DWORD mods) {
    if (g_hotkey.code == 0 || g_capture) return false;
    return code == g_hotkey.code && mods == g_hotkey.mods;
}

static LRESULT CALLBACK KeyboardProc(int nCode, WPARAM wp, LPARAM lp) {
    if (nCode >= 0 && (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN)) {
        KBDLLHOOKSTRUCT* kb = (KBDLLHOOKSTRUCT*)lp;
        if (!(kb->flags & (LLKHF_UP | LLKHF_REPEATED))) {
            WORD code = (WORD)((kb->scanCode & 0xFF) | ((kb->flags & LLKHF_EXTENDED) ? 0x100 : 0));
            DWORD mods = CurrentMods();
            if (HotkeyMatches(code, mods)) {
                SwitchOutput();
                return 1;
            }
        }
    }
    return CallNextHookEx(g_hook, nCode, wp, lp);
}

static void SwitchOutput() {
    DeviceList all = ActiveOutputs();
    OutDevice pool[32];
    int count = 0;
    for (int i = 0; i < all.count && count < MAX_DEV; ++i) {
        if (DeviceInPool(all.items[i].id.c_str())) pool[count++] = all.items[i];
    }
    if (count == 0) {
        Balloon(g_useDeviceFilter
                ? L"No selected output devices are active."
                : L"No active audio output devices found.", NIIF_WARNING);
        return;
    }
    WStr current = DefaultOutputId();
    int idx = count;
    for (int i = 0; i < count; ++i) {
        if (wcscmp(pool[i].id.c_str(), current.c_str()) == 0) { idx = i; break; }
    }
    int next = (idx + 1) % count;
    if (!g_policy && !g_policyFactory) {
        Balloon(L"Audio service is unavailable. Try Restart.", NIIF_ERROR);
        return;
    }
    const wchar_t* id = pool[next].id.c_str();
    HRESULT hr = ApplyDefaultOutput(id);
    if (SUCCEEDED(hr)) {
        g_currentDevice = pool[next].name;
        g_currentDeviceId = pool[next].id;
        SetTrayTip(g_currentDevice.c_str());
        ShowToast(g_currentDevice.c_str());
    } else {
        Balloon(L"Could not switch the default output device.", NIIF_ERROR);
    }
}

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------
static void Cleanup() {
    if (g_hook) { UnhookWindowsHookEx(g_hook); g_hook = nullptr; }
    if (g_trayAdded) { Shell_NotifyIconW(NIM_DELETE, &g_nid); g_trayAdded = false; }
    if (g_toast) { KillTimer(g_toast, 1); DestroyWindow(g_toast); g_toast = nullptr; }
    if (g_settings) { DestroyWindow(g_settings); g_settings = nullptr; }
    ReleaseAudio();
    if (g_icon) { DestroyIcon(g_icon); g_icon = nullptr; }
    if (g_iconSmall) { DestroyIcon(g_iconSmall); g_iconSmall = nullptr; }
    if (g_fontTitle) DeleteObject(g_fontTitle);
    if (g_fontBody)  DeleteObject(g_fontBody);
    if (g_fontBold)  DeleteObject(g_fontBold);
    if (g_fontSmall) DeleteObject(g_fontSmall);
    if (g_brushBg)   DeleteObject(g_brushBg);
    if (g_mutex) { CloseHandle(g_mutex); g_mutex = nullptr; }
}

static void DoRestart() {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (g_hook) { UnhookWindowsHookEx(g_hook); g_hook = nullptr; }
    if (g_trayAdded) { Shell_NotifyIconW(NIM_DELETE, &g_nid); g_trayAdded = false; }
    if (g_mutex) { CloseHandle(g_mutex); g_mutex = nullptr; }
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(nullptr, exe, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        PostQuitMessage(0);
    } else {
        g_mutex = CreateMutexW(nullptr, TRUE, kMutexName);
        Shell_NotifyIconW(NIM_ADD, &g_nid);
        g_trayAdded = true;
        g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardProc, g_hInst, 0);
        Balloon(L"Restart failed; continuing with current instance.", NIIF_WARNING);
    }
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    EnableDpiAwareness();
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        typedef UINT (WINAPI *PFN)();
        PFN f = (PFN)(void*)GetProcAddress(user32, "GetDpiForSystem");
        if (f) { UINT d = f(); if (d >= 96 && d <= 480) g_scale = (double)d / 96.0; }
    }

    g_mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (g_mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(kSettingsClass, nullptr);
        if (other) { ShowWindow(other, SW_SHOW); SetForegroundWindow(other); }
        CloseHandle(g_mutex);
        return 0;
    }

    g_hInst = hInst;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    g_icon = IconSvg::RenderIcon(32);
    g_iconSmall = IconSvg::RenderIcon(16);

    WNDCLASSW wcS = {};
    wcS.lpfnWndProc = SettingsProc;
    wcS.hInstance = hInst;
    wcS.lpszClassName = kSettingsClass;
    wcS.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wcS.hIcon = g_icon;
    wcS.hbrBackground = nullptr; // WM_ERASEBKGND fills C_BG
    RegisterClassW(&wcS);

    WNDCLASSW wcT = {};
    wcT.lpfnWndProc = ToastProc;
    wcT.hInstance = hInst;
    wcT.lpszClassName = kToastClass;
    wcT.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&wcT);

    g_settings = CreateWindowExW(0, kSettingsClass, L"AudioSwitch",
                                 WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                                 CW_USEDEFAULT, CW_USEDEFAULT, S(380), S(364),
                                 nullptr, nullptr, hInst, nullptr);
    if (g_settings) {
        SendMessageW(g_settings, WM_SETICON, ICON_BIG, (LPARAM)g_icon);
        SendMessageW(g_settings, WM_SETICON, ICON_SMALL, (LPARAM)g_iconSmall);
    }
    // Center settings window on primary monitor
    if (g_settings) {
        MONITORINFO mi; memset(&mi, 0, sizeof(mi)); mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromWindow(g_settings, MONITOR_DEFAULTTOPRIMARY), &mi);
        RECT wr; GetWindowRect(g_settings, &wr);
        int w = wr.right - wr.left, h = wr.bottom - wr.top;
        int x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - w) / 2;
        int y = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - h) / 2;
        SetWindowPos(g_settings, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    }

    // Toast window: top-left of primary work area
    MONITORINFO mi; memset(&mi, 0, sizeof(mi)); mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(nullptr, MONITOR_DEFAULTTOPRIMARY), &mi);
    int tw = S(340), th = S(84);
    int tx = mi.rcWork.left + S(16), ty = mi.rcWork.top + S(16);
    g_toast = CreateWindowExW(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_NOACTIVATE |
                              WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT,
                              kToastClass, L"", WS_POPUP, tx, ty, tw, th,
                              nullptr, nullptr, hInst, nullptr);
    if (g_toast) {
        HRGN rgn = CreateRoundRectRgn(0, 0, tw + 1, th + 1, S(20), S(20));
        SetWindowRgn(g_toast, rgn, TRUE);
        SetLayeredWindowAttributes(g_toast, 0, 0, LWA_ALPHA);
    }

    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_settings;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = g_icon;
    if (g_settings && g_icon && Shell_NotifyIconW(NIM_ADD, &g_nid)) g_trayAdded = true;

    LoadConfig();
    InitAudio();
    RefreshCurrentDevice();
    RebuildDeviceRows();

    g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardProc, hInst, 0);
    if (!g_hook) Balloon(L"Could not install the keyboard hook.", NIIF_ERROR);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_COMMAND && msg.hwnd == g_settings &&
            LOWORD(msg.wParam) == ID_SETTINGS) {
            ShowWindow(g_settings, SW_SHOW);
            SetForegroundWindow(g_settings);
            continue;
        }
        if (msg.message == WM_COMMAND && msg.hwnd == g_settings &&
            LOWORD(msg.wParam) == ID_RESTART) {
            DoRestart();
            continue;
        }
        if (msg.message == WM_COMMAND && msg.hwnd == g_settings &&
            LOWORD(msg.wParam) == ID_EXIT) {
            PostQuitMessage(0);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    Cleanup();
    CoUninitialize();
    return 0;
}
