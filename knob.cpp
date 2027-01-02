// Knob - a tiny tray flyout for Windows 10/11 (design B: Sound | Apps | Display; Solid / Glass styles)
//  * Sound:   pick any number of outputs (audio is mirrored to all of them), input device, per-device volume/mute
//  * Apps:    master volume (moves every selected output) + per-app volume with live "playing" state
//  * Display: brightness, contrast (DDC/CI), orientation per display; laptop panel via WMI; identify displays
// Pure Win32 + GDI+, no runtime, no dependencies.

#define _WIN32_WINNT 0x0A00
#define WINVER 0x0A00
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define NOMINMAX
#include <winsock2.h>
#include <ws2bth.h>
#include <windows.h>
#include <csignal>
#include <exception>
#include <windowsx.h>
#include <objbase.h>
#include <shellapi.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shellscalingapi.h>
#include <dwmapi.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <devicetopology.h>
#include <physicalmonitorenumerationapi.h>
#include <highlevelmonitorconfigurationapi.h>
#include <lowlevelmonitorconfigurationapi.h>
#include <wbemidl.h>
#include <winhttp.h>
#include <cfgmgr32.h>
#include <shcore.h>
#include <roapi.h>
#include <winstring.h>
#include <d2d1.h>
#include <d2d1_1.h>
#include <d2d1effects.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <algorithm>
#include <cstdarg>
#include <mmsystem.h>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <ctime>
#include <map>
#include <functional>
#include <set>
#include <string>
#include <vector>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
using namespace Gdiplus;

#define APP_NAME    L"Knob"
#define APP_VERSION L"1.44.239"
#define UPDATE_REPO L"mr012/knob"   // GitHub repo whose latest release is checked for updates   // compared when a newer exe replaces a running one

static void PopRaise();   // the flyout takes the top of the stack again, above the panel and Settings too
// ---------------------------------------------------------------- globals
enum { WM_APP_TRAY = WM_APP + 1, WM_APP_AUDIOCHANGED, WM_APP_MONITORS, WM_APP_SHOW, WM_APP_VOLCHANGED, WM_APP_VERSION, WM_APP_QUIT, WM_APP_UPDINFO, WM_APP_CALDONE, WM_APP_FOCUSPANEL, WM_APP_MEDIA, WM_APP_ROUTERSFREE, WM_APP_BRIKEY, WM_APP_TRAYWHEEL, WM_APP_FLYKEY,
       WM_APP_STARTEDIT = WM_APP + 20, WM_APP_DDCTRY = WM_APP + 21,   // a shortcut box to edit; a display-control try finished
       WM_APP_CALCHIRP = WM_APP + 33, WM_APP_CALHEARD = WM_APP + 34,   // Auto sync: which speaker is chirping; what one measured
       WM_APP_DDCREPORT = WM_APP + 40, WM_APP_OSDSHOWN = WM_APP + 42, WM_APP_BTDONE = WM_APP + 43, WM_APP_BUDS = WM_APP + 44, WM_APP_RM = WM_APP + 45 };   // ...; news from a pair of earbuds Knob talks to   // ...; a Bluetooth connect or disconnect request went out   // the display report is written; Windows tried to show its (parked) bar
enum { TIMER_REFRESH = 1, TIMER_AUDIODEBOUNCE = 2, TIMER_ANIM = 3, TIMER_IDENT = 4, TIMER_SPIN = 5, TIMER_UPDCHECK = 7, TIMER_TRAYPIN = 8, TIMER_CALRETRY = 9, TIMER_SCREENOFF = 10, TIMER_DELAYAPPLY = 15, TIMER_TRIM = 16, TIMER_FOCUSWATCH = 17, TIMER_OFFAT = 18, TIMER_POPKEY = 19, TIMER_LOCKKEY = 20, TIMER_DDCRECHECK = 21, TIMER_VOLKEY = 22, TIMER_WAKEAGAIN = 23, TIMER_BATT = 24, TIMER_LVLANIM = 25, TIMER_VCANIM = 26, TIMER_PANELIN = 27, TIMER_OSDPARK = 28, TIMER_VOLREST = 29, TIMER_BRIWAIT = 30, TIMER_BRIEND = 31, TIMER_MEDIAFLIP = 40, TIMER_BTCONN = 41, TIMER_BUDSQ = 42 };
enum Tab { T_SOUND = 0, T_APPS = 1, T_DISPLAY = 2 };

static HINSTANCE g_inst;
static HWND g_hwnd;
static UINT WM_TASKBARCREATED;
static NOTIFYICONDATAW g_nid;
static HICON g_trayIcon;
static int g_micInd = 3; static bool g_micMutedNow = false;   // "Mic muted" shows on: 1 the tray icon, 2 the screen, 3 both, 0 nowhere; the default mic is muted
static bool g_visible = false;
static HWND g_clockPrev;   // the full-screen preview of the clock screen
static HWND g_set;   // Settings window (declared early: the panel checks it)
static bool g_pairHidden = false;   // panel tucked away because Settings went behind other windows
static DWORD g_hideTick = 0, g_shownTick = 0; static bool g_hadFocus = false, g_focusRetried = false;   // the panel on its own: closes as soon as it loses focus
static std::wstring g_iniPath;
static int g_trayPinned = -1;   // tray icon on the taskbar: -1 unknown, 0 hidden, 1 shown
static bool g_trayGuidOk = true;
static const GUID KNOB_TRAY_GUID = {0x5b3c1e7a, 0x2f4d, 0x4c8e, {0x9a, 0x61, 0x3d, 0x0b, 0x7e, 0x24, 0xc5, 0x91}};
static bool g_keepAwake = false;
static int g_tab = T_SOUND;
static int g_style = 1;      // 0 = Solid, 1 = Glass
static int g_accentId = 0;   // 0 = Windows accent, 1 = custom (g_accentHue / g_accentSat)
static int g_accentHue = 25, g_accentSat = 85;
static float g_scroll[4] = {0, 0, 0, 0};   // per tab + shortcuts page
static int SI();

// global shortcuts
// a short, fixed list of actions (no macros). None has keys until the user picks some.
// The list in Settings is in this order; "Switch to", "Switch input" and "Apply profile" name a speaker, a screen's input or a profile and can be added more than once.
enum HkAction { HK_OPEN, HK_TABSOUND, HK_TABAPPS, HK_TABDISPLAY, HK_SWITCHTO, HK_NEXTOUT, HK_VOLUP, HK_VOLDOWN, HK_MUTE, HK_MIC, HK_APPMUTE,
                HK_BRIUP, HK_BRIDOWN, HK_INPUT, HK_APPLYPROF, HK_SCREENOFF, HK_SYNC, HK_PARTY,
                HK_MEDIASHOW, HK_PLAYPAUSE, HK_NEXTSONG, HK_PREVSONG, HK_ENERGY, HK_COUNT };
struct HotKey { UINT mods; UINT vk; bool ok; };
struct Shortcut { int act; std::wstring param; HotKey k; };
static std::vector<Shortcut> g_sc;   // one row each in Settings; nothing is set until the user adds it
static const wchar_t* HK_NAMES[HK_COUNT] = {L"Open or close Knob", L"Open on Sound", L"Open on Apps", L"Open on Display", L"Switch to", L"Next speaker",
    L"Volume up", L"Volume down", L"Mute or unmute", L"Mute microphone", L"Mute the app in front", L"Brightness up", L"Brightness down",
    L"Switch input", L"Apply profile", L"Turn off displays", L"Run Auto sync", L"Show party screen",
    L"Show or hide media flyout", L"Play or pause", L"Next song", L"Previous song", L"Energy saver on or off"};
static const wchar_t* HK_KEYS[HK_COUNT] = {L"open", L"tabsound", L"tabapps", L"tabdisplay", L"switchto", L"nextout", L"volup", L"voldown", L"mute", L"mic",
    L"appmute", L"briup", L"bridown", L"input", L"applyprof", L"screenoff", L"sync", L"party",
    L"mediashow", L"playpause", L"nextsong", L"prevsong", L"energy"};
static int HkParamKind(int a) { return a == HK_SWITCHTO ? 1 : a == HK_APPLYPROF ? 2 : a == HK_INPUT ? 3 : 0; }   // 1 a speaker, 2 a profile, 3 a monitor and one of its inputs ("name|code")
static bool g_noSave = false, g_restartAfterExit = false;
static int g_themeMode = 0;          // 0 follow Windows, 1 light, 2 dark
static int g_openOn = 0;             // where the panel opens: 0 main display (like Windows' own flyouts), 1 the screen with the mouse
static std::wstring g_callDev;       // output for calls (empty = same as main)
static std::wstring g_prefOut, g_prefOutName;   // the preferred speaker: played on whenever it's connected, unless you pick another yourself (name: to show it while it's away)
static bool g_autoSwitch = true;     // switch to headphones when they connect
static std::wstring g_autoPrev, g_autoTarget;   // output to go back to when they disconnect
static std::set<std::wstring> g_autoPrevMirror;  // speakers that played together before the headphones took over
static std::set<std::wstring> g_prevOutIds; static bool g_prevOutKnown = false;
// update check (GitHub releases)
enum { UPD_NONE, UPD_AVAILABLE, UPD_DOWNLOADING, UPD_FAILED };
static int g_updState = UPD_NONE;
static std::wstring g_updVersion, g_updUrl, g_updStatus = L"";
static bool g_updChecking = false;   // the footer was clicked and the answer from GitHub hasn't come yet: "Checking…" shows where the version is
static volatile LONG g_updBusy = 0;
static Gdiplus::RectF g_verRect, g_verClick;   // g_verClick: the name and version in the footer, a button to the About page
static int g_capture = -1;      // shortcut row waiting for a key combo
static int g_step = 5;          // volume step for shortcuts (%)

// display profiles: name -> per-monitor brightness/contrast
struct Profile { std::wstring name; std::map<std::wstring, std::pair<int, int>> v; };
static std::vector<Profile> g_prof;   // user-named display profiles (max 8)
static const int MAX_PROFILES = 8;
enum { ST_OK, ST_CHECKING, ST_NO_ANSWER, ST_GARBLED, ST_DRIVER_REFUSED, ST_NO_HANDLE, ST_SENDONLY };   // why a monitor's brightness can or can't be controlled
static std::set<std::wstring> g_ddcWorked;   // monitor names whose brightness could be read at least once
static std::set<std::wstring> g_sendOnly;    // "name|adapter|target" the user confirmed takes brightness commands although it can't be read
static bool g_ddcDirty = false;              // the worker added to g_ddcWorked: save on the UI thread
static CRITICAL_SECTION g_bcs;               // guards the display worker's request flags and the two sets above
static std::map<std::wstring, std::pair<int, int>> g_lastMon;       // monitor name -> last brightness / contrast
static std::map<std::wstring, int> g_delay;                         // output id -> sync delay (ms)
static bool g_restoreAllNext = false;                               // after resume: treat every monitor as reconnected
static int g_newSeen = 0;   // "NEW" tags in Settings: a bit per setting, cleared once you've used it
// Turn off displays, the clock on the black screen, Party screen, refresh rate on battery
static const int OFF_MIN[7] = {0, 5, 10, 15, 30, 60, 120};
static int g_offDelay = 0;              // Turn off displays: 0 right away, else after OFF_MIN[g_offDelay] minutes
// the clock on the black screen: its look, a picture, and what's playing
static int g_ckWt = 0, g_ckStack = 0, g_ckItal = 0; static std::wstring g_ckFont = L"Segoe UI Variable";   // the clock: weight 0 extra thin 1 thin 2 light 3 regular 4 bold 5 extra bold; stacked; italic; font
static int g_ckStyle = 0, g_ckSize = 50, g_ckBright = 0, g_ckColour = 0, g_ckHour = 0, g_picDim = 31;   // style 0 light 1 bold 2 small 3 stacked; size 0..2; brightness 0..2; colour grey/warm/cool/accent; hours system/12/24; picture dimming
static bool g_crashLog = true;   // a log of crashes on this PC (nothing is sent anywhere)
static bool g_diagLog = false, g_logArg = false;   // the detailed log: Settings › About, or Knob started with --log (or KnobDebug attached)
static void ReportProblem();
static int g_npPos = 7;   // where "what's playing" sits: the same grid as the clock, 9 = moves around
static int g_pvEdit = 0, g_pvPipCrop = 0; static float g_pipFX = 50, g_pipFY = 20;   // g_pvEdit: 0 not editing, 1 the background, 2 the PiP (in the full-screen preview); the free PiP's centre in % of the screen; Move or Crop
static bool g_pvDragging = false; static POINT g_pvDragLast = {0, 0};
static bool PvGesturing();   // a picture is moving or zooming on the preview right now
static Gdiplus::RectF g_scPipRc; static float g_scPw[2] = {1, 1}, g_scPh[2] = {1, 1};   // what the preview scene last drew, so dragging can be turned into a move
static float g_picZ[2] = {100, 100}, g_picX[2] = {0, 0}, g_picY[2] = {0, 0}; static int g_pipRound = 20;   // (decimals, so a pinch or a slow wheel moves them smoothly)
   // the frame of each picture: zoom in %, how far it is moved (-100..100 of what is hidden), and the PiP's corner roundness in % of its side (50 = a circle)
static int g_pipPos = 0;   // where the PiP picture sits against the clock: above, left of it, right of it (always stuck to the clock)
static int g_ckPos = 0, g_ckDrift = 0;   // where the clock sits (a 3 x 3 grid, 0 = centre) and how far it wanders each minute (off, a little, more)
static bool g_ckDate = true, g_ckNow = false, g_picFull = false, g_picSmall = false;
static std::wstring g_devPic[2];   // your own picture of the earbuds, and of the speaker, for their window
static std::wstring g_picFile, g_picFile2;   // the full-screen picture and the small one are separate files
static bool g_offClock = false;         // the time and date in dim grey on the black screen
static bool g_offFull = false;          // also tell monitors to power their screen down (DDC/CI), so an LCD's backlight goes dark too
static std::wstring g_clockScr;         // which screen shows it: "" the main screen, "*" every screen, else a screen's name
static std::wstring g_partyScr;         // Party screen: "" the main screen, else a screen's name
static int g_partyLook = 0;             // 0 glow waves, 1 aurora, 2 light line, 3 trails
static int g_partyClose = 0;            // 0 any key or mouse move ends it, 1 only Esc
static int g_npSize = 0, g_partyNpSize = 1;   // what's playing: Small, Medium, Large (the black screen's, the Party screen's)
static int g_partyNp = 7;   // where the Party screen's what's playing sits (the clock's grid: 0 centre, 1 top, 2 bottom, 3 left, 4 right, 5-8 corners)
static bool g_partyInfo = true;         // the cover, title and artist small in a corner
static bool g_partyCover = true, g_palParty = false;   // Party: the looks in the cover's colours (off: Knob's accent and its neighbours); g_palParty: a Party frame is being drawn
static bool g_rateBat = false;          // the laptop screen drops to 60 Hz on battery and goes back to its highest on power
// flyouts (Settings › Flyouts): off until you switch them on, so they never double up with another flyout app
static bool g_popMedia = false, g_popNext = false, g_popLock = false;
static bool g_osdReplace = false;   // Windows' own volume / brightness bar is hidden while it shows; Knob's cards show instead
static const bool g_ckShift = true;   // pixel shift: everything on the black screen creeps a few pixels over the hour, even at a fixed position
static int g_ckCustom = 0x00FF8C3C;   // the picked clock colour (0xBBGGRR), used when the colour is 8
static const int CK_N = 5, CK_ORDER[5] = {0, 1, 2, 3, 8};   // swatches left to right: three plain colours, the Windows accent, then the colour picker
static int g_fStayMs = 2000, g_fAnimMs = 300, g_lkStayMs = 2000;
static bool g_fXfOn = true; static int g_fXfMs = 300;   // a flyout that's up changing to another: resize and fade (its own switch and time)
   // g_lkStayMs: how long the lock-key flyout stays, apart from the others;   // how long flyouts stay (0 = media stays until you close it) and how long they take to slide in (0 = no motion)
static int g_esPrev = -1;   // energy saver turned on by Knob's shortcut: the "turn on at" level it borrowed, to put back (-1: nothing borrowed)
static int g_fPill = 0;   // the small flyouts (toggles, speaker, volume and brightness): 0 cards, 1 pills
static int g_fPos = 0, g_fScreen = 0, g_fLayout = 1, g_fGlow = 1, g_lkKeys = 31;   // g_lkKeys: Caps 1, Num 2, Scroll 4, Insert 8, Mic 16
static bool g_fCentre = true, g_fPlayer = true;

static void ScreenOffNow(); static void PartyStart();
static bool IsClockScreen(const RECT& rc); static void PaintClock(HWND h, HDC dc);
static int g_dpi = 96;
static float g_scale = 1.f;
static inline float S(float v) { return v * g_scale; }

// ---------------------------------------------------------------- IPolicyConfig (undocumented; used by every default-device switcher)
static const CLSID CLSID_PolicyConfigClient = {0x870af99c, 0x171d, 0x4f9e, {0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9}};
static const IID IID_IPolicyConfig = {0xf8679f50, 0x850a, 0x41cf, {0x9c, 0x72, 0x43, 0x0f, 0x29, 0x02, 0x90, 0xc8}};
struct IPolicyConfig : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, WAVEFORMATEX*, WAVEFORMATEX*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR, ERole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};

// mingw only forward-declares IAudioMeterInformation
static const IID IID_Meter = {0xC02216F6, 0x8C67, 0x4B5B, {0x9D, 0x00, 0xD0, 0x08, 0xE7, 0x3E, 0x00, 0x64}};
struct Meter : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetPeakValue(float*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMeteringChannelCount(UINT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetChannelsPeakValues(UINT32, float*) = 0;
    virtual HRESULT STDMETHODCALLTYPE QueryHardwareSupport(DWORD*) = 0;
};

static const PROPERTYKEY PK_FriendlyName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
static const PROPERTYKEY PK_DeviceDesc = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 2};
static const PROPERTYKEY PK_IfaceName = {{0x026e516e, 0xb814, 0x414b, {0x83, 0xcd, 0x85, 0x6d, 0x6f, 0xef, 0x48, 0x22}}, 2};
static const PROPERTYKEY PK_HwInstance = {{0xb3f8fa53, 0x0004, 0x438e, {0x90, 0x03, 0x51, 0xa4, 0x6e, 0x13, 0x9b, 0xfc}}, 2};   // "{1}.USB\\VID_..." / "{1}.BTHENUM\\..." / "{1}.HDAUDIO\\..."
static const PROPERTYKEY PK_FormFactor = {{0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}}, 0};

// ---------------------------------------------------------------- models
enum DevKind { DK_SPEAKER, DK_HEADPHONES, DK_MIC, DK_DISPLAY };
enum DevIcon { DI_SPEAKER, DI_LAPTOP, DI_DISPLAY, DI_HEADPHONES, DI_EARBUDS, DI_USB, DI_VIRTUAL, DI_MIC, DI_MOUSE, DI_KEYBOARD, DI_GAMEPAD, DI_PHONE, DI_BTDEV };
struct Endpoint {
    std::wstring id, name, detail;   // name/detail as shown: recognisable name, then how it's connected
    std::wstring rawName, rawIface;  // what Windows calls it
    int kind = DK_SPEAKER, icon = DI_SPEAKER;
    bool bt = false;
    int battery = -1;   // Bluetooth devices that report it, percent
    std::wstring cont;  // Bluetooth devices: the physical device's container id (its music and calls outputs share it)
    unsigned long long btAddr = 0;   // Bluetooth devices: the device's address, from the id of the driver filter its music plays through
    bool isDefault = false;
    IAudioEndpointVolume* vol = nullptr;
    float level = 0;
    BOOL mute = FALSE;
};
struct AppGroup {
    std::wstring key, name, path;
    bool system = false;
    std::vector<DWORD> pids;
    std::wstring outId;   // output this app is sent to (empty = follows the main output)
    std::vector<ISimpleAudioVolume*> vols;
    std::vector<Meter*> meters;
    float level = 1;
    BOOL mute = FALSE;
    float peak = 0;
    bool onMain = false;   // has a session on the main speaker: what Windows' own volume mixer lists
};
struct ProcInfo { std::wstring name; Gdiplus::Bitmap* icon = nullptr; };
struct AppLive { float smooth = 0; DWORD lastActive = 0; };

static IMMDeviceEnumerator* g_enum;
#ifdef KNOB_DEMO   // development builds only (build.sh dev): Knob.exe --demo shows the design's sample devices, apps and screens
static bool g_demo = false;
#else
static constexpr bool g_demo = false;   // official builds: no demo mode, and the compiler leaves all of it out
#endif
static std::wstring g_demoDefault;   // demo: which speaker "Windows" plays on   // --demo: the design's sample devices, apps and screens (for side-by-side checks)
static std::vector<Endpoint> g_out, g_in;
static std::vector<AppGroup> g_apps;
static std::map<std::wstring, ProcInfo> g_procCache;
static std::map<std::wstring, AppLive> g_live;
static std::set<std::wstring> g_mirror;   // extra outputs that play a copy of the default output

struct MonUI { std::wstring name, detail, gdi; int pct = 0, con = 50, orient = 0; bool ok = false, hasCon = false, internal = false, wireless = false; RECT rc{};   // wireless: a Miracast screen
               int cloneOf = -1; LUID adapter{}; UINT32 target = 0; bool hdrOk = false, hdr = false;   // duplicate of another screen; HDR
               std::vector<int> rates; int rate = 0; std::vector<int> inputs; int input = -1;
               bool canRead = false, sendOnly = false, canTry = false, worked = false; int state = ST_NO_HANDLE; DWORD lastErr = 0; std::wstring key; };
struct MonMsg { int gen; bool fromEnum; bool partial = false; std::vector<MonUI> mons; };   // partial: external monitors still being checked
static bool MonTall(const MonUI& m) { return !m.ok && m.state != ST_CHECKING; }   // message row with room for a second line and a link
static std::vector<MonUI> g_mons;
static int g_monGen = -1;
static bool g_monsLoaded = false;

// ---------------------------------------------------------------- helpers
static std::wstring ToLower(std::wstring s) { if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size()); return s; }

static std::wstring ProcPath(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return L"";
    wchar_t buf[1024]; DWORD n = 1024; std::wstring r;
    if (QueryFullProcessImageNameW(h, 0, buf, &n)) r.assign(buf, n);
    CloseHandle(h);
    return r;
}

static std::wstring FileDescription(const std::wstring& path) {
    DWORD dummy = 0, sz = GetFileVersionInfoSizeW(path.c_str(), &dummy);
    if (!sz) return L"";
    std::vector<BYTE> b(sz);
    if (!GetFileVersionInfoW(path.c_str(), 0, sz, b.data())) return L"";
    struct LangCp { WORD l, c; }* tr = nullptr; UINT len = 0;
    if (!VerQueryValueW(b.data(), L"\\VarFileInfo\\Translation", (void**)&tr, &len) || len < sizeof(LangCp)) return L"";
    wchar_t q[80]; swprintf(q, 80, L"\\StringFileInfo\\%04x%04x\\FileDescription", tr[0].l, tr[0].c);
    wchar_t* s = nullptr;
    if (VerQueryValueW(b.data(), q, (void**)&s, &len) && len > 1 && s && *s) return s;
    return L"";
}

static Gdiplus::Bitmap* IconToBitmap(HICON hi) {
    ICONINFO ii = {};
    if (!GetIconInfo(hi, &ii)) return nullptr;
    Gdiplus::Bitmap* out = nullptr;
    BITMAP bm = {};
    if (ii.hbmColor && GetObject(ii.hbmColor, sizeof(bm), &bm)) {
        int w = bm.bmWidth, h = bm.bmHeight;
        std::vector<DWORD> px((size_t)w * h);
        BITMAPINFO bi = {}; bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
        HDC dc = GetDC(nullptr);
        if (GetDIBits(dc, ii.hbmColor, 0, h, px.data(), &bi, DIB_RGB_COLORS)) {
            bool hasAlpha = false;
            for (DWORD p : px) if (p >> 24) { hasAlpha = true; break; }
            if (!hasAlpha && ii.hbmMask) {   // old-style icon: build alpha from the AND mask
                std::vector<DWORD> mk((size_t)w * h);
                if (GetDIBits(dc, ii.hbmMask, 0, h, mk.data(), &bi, DIB_RGB_COLORS))
                    for (size_t i = 0; i < px.size(); i++) px[i] = (px[i] & 0xFFFFFF) | ((mk[i] & 0xFFFFFF) ? 0 : 0xFF000000u);
                else for (auto& p : px) p |= 0xFF000000u;
            }
            out = new Gdiplus::Bitmap(w, h, PixelFormat32bppARGB);
            Gdiplus::BitmapData bd; Gdiplus::Rect r(0, 0, w, h);
            if (out->LockBits(&r, Gdiplus::ImageLockModeWrite, PixelFormat32bppARGB, &bd) == Gdiplus::Ok) {
                for (int y = 0; y < h; y++) memcpy((BYTE*)bd.Scan0 + y * bd.Stride, &px[(size_t)y * w], (size_t)w * 4);
                out->UnlockBits(&bd);
            }
        }
        ReleaseDC(nullptr, dc);
    }
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    return out;
}

static ProcInfo& GetProcInfo(const std::wstring& path) {
    auto it = g_procCache.find(path);
    if (it != g_procCache.end()) return it->second;
    ProcInfo pi;
    pi.name = FileDescription(path);
    if (pi.name.empty()) {
        pi.name = PathFindFileNameW(path.c_str());
        size_t dot = pi.name.rfind(L'.');
        if (dot != std::wstring::npos) pi.name.resize(dot);
    }
    int isz = std::max(64, (int)S(48));   // taken big and shrunk when drawn: a 22 px copy was stretched to 18-24 px and looked soft
    HICON big = nullptr;
    if (SHDefExtractIconW(path.c_str(), 0, 0, &big, nullptr, MAKELONG(isz, isz)) == S_OK && big) { pi.icon = IconToBitmap(big); DestroyIcon(big); }
    return g_procCache[path] = pi;
}
static void DrawAppIcon(Graphics& g, Gdiplus::Bitmap* icn, RectF r) {   // shrink the big icon smoothly, with no halo at its edges
    Gdiplus::ImageAttributes ia; ia.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
    auto im = g.GetInterpolationMode(); auto po = g.GetPixelOffsetMode();
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic); g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.DrawImage(icn, r, 0, 0, (REAL)icn->GetWidth(), (REAL)icn->GetHeight(), Gdiplus::UnitPixel, &ia);
    g.SetInterpolationMode(im); g.SetPixelOffsetMode(po);
}
static void ClearProcCache() {
    for (auto& kv : g_procCache) delete kv.second.icon;
    g_procCache.clear();
}

// ---------------------------------------------------------------- settings
static bool g_logCleaned = false;
static std::wstring DdcFile(const wchar_t* name);
static void LoadSettings() {
    wchar_t p[MAX_PATH] = {};
    SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, p);
    std::wstring dir = std::wstring(p) + L"\\Knob";
    CreateDirectoryW(dir.c_str(), nullptr);
    g_iniPath = dir + L"\\settings.ini";
    std::vector<wchar_t> buf(32768);
    GetPrivateProfileStringW(L"main", L"mirror", L"", buf.data(), (DWORD)buf.size(), g_iniPath.c_str());
    std::wstring s = buf.data(), cur;
    for (wchar_t c : s) { if (c == L'|') { if (!cur.empty()) g_mirror.insert(cur); cur.clear(); } else cur += c; }
    if (!cur.empty()) g_mirror.insert(cur);
    g_keepAwake = GetPrivateProfileIntW(L"main", L"keepawake", 0, g_iniPath.c_str()) != 0;
    g_tab = std::max(0, std::min(2, (int)GetPrivateProfileIntW(L"main", L"tab", 0, g_iniPath.c_str())));
    g_style = std::max(0, std::min(1, (int)GetPrivateProfileIntW(L"main", L"style", 1, g_iniPath.c_str())));
    g_accentHue = (int)GetPrivateProfileIntW(L"main", L"accenthue", 25, g_iniPath.c_str()) % 360;
    g_accentSat = std::max(0, std::min(100, (int)GetPrivateProfileIntW(L"main", L"accentsat", 85, g_iniPath.c_str())));
    g_accentId = GetPrivateProfileIntW(L"main", L"accentmode", 0, g_iniPath.c_str()) ? 1 : 0;
    g_trayPinned = (int)GetPrivateProfileIntW(L"main", L"traypinned", -1, g_iniPath.c_str());
    g_themeMode = std::max(0, std::min(2, (int)GetPrivateProfileIntW(L"main", L"theme", 0, g_iniPath.c_str())));
    g_openOn = std::max(0, std::min(1, (int)GetPrivateProfileIntW(L"main", L"openon", 0, g_iniPath.c_str())));
    g_autoSwitch = GetPrivateProfileIntW(L"main", L"autoswitch", 1, g_iniPath.c_str()) != 0;
    g_newSeen = (int)GetPrivateProfileIntW(L"main", L"newseen", 0, g_iniPath.c_str());
    {
        auto gi = [&](const wchar_t* k, int d, int lo, int hi) { return std::max(lo, std::min(hi, (int)GetPrivateProfileIntW(L"main", k, d, g_iniPath.c_str()))); };
        auto gs = [&](const wchar_t* k) { wchar_t b[256] = {}; GetPrivateProfileStringW(L"main", k, L"", b, 256, g_iniPath.c_str()); return std::wstring(b); };
        g_offDelay = gi(L"offdelay2", 0, 0, 6); g_offClock = gi(L"offclock", 0, 0, 1); g_offFull = gi(L"offfull", 0, 0, 1); g_clockScr = gs(L"clockscr");
        g_ckStyle = gi(L"ckstyle", 0, 0, 3); g_ckSize = gi(L"cksz", 50, 0, 100); if (g_ckStyle == 2) { g_ckStyle = 0; g_ckSize = 0; } g_npPos = gi(L"nppos", 7, 0, 9); g_pipPos = gi(L"pippos", 0, 0, 3); g_pipFX = gi(L"pipfx10", gi(L"pipfx", 50, 0, 100) * 10, 0, 1000) / 10.f; g_pipFY = gi(L"pipfy10", gi(L"pipfy", 20, 0, 100) * 10, 0, 1000) / 10.f; g_pipRound = gi(L"piprnd", 20, 0, 50);
        for (int q = 0; q < 2; q++) { wchar_t kz[16], kx[16], ky[16]; swprintf(kz, 16, L"picz%d", q); swprintf(kx, 16, L"picx%d", q); swprintf(ky, 16, L"picy%d", q); { wchar_t kt[16]; swprintf(kt, 16, L"piczt%d", q); int zt = gi(kt, -1, -1, 4000); g_picZ[q] = zt >= 250 ? zt / 10.f : (float)gi(kz, 100, 25, 400); } { wchar_t mx[16], my[16]; swprintf(mx, 16, L"pxm%d", q); swprintf(my, 16, L"pym%d", q); g_picX[q] = gi(mx, -9999, -9999, 1000); g_picY[q] = gi(my, -9999, -9999, 1000); if (g_picX[q] == -9999) g_picX[q] = gi(kx, 0, -100, 100) * 10; if (g_picY[q] == -9999) g_picY[q] = gi(ky, 0, -100, 100) * 10; } }   // the old "Small" style is Light at the small size
        g_ckBright = gi(L"ckbr", 0, 0, 100); g_ckColour = gi(L"ckcolour", 0, 0, 8); g_ckCustom = gi(L"ckcustom", 0x00FF8C3C, 0, 0xFFFFFF); if (g_ckColour >= 4 && g_ckColour <= 7) { static const int old[4] = {RGB(255, 112, 112), RGB(126, 224, 148), RGB(188, 150, 255), RGB(255, 150, 205)}; g_ckCustom = old[g_ckColour - 4]; g_ckColour = 8; } g_ckHour = gi(L"ckhour", 0, 0, 2); if (g_ckHour == 0) { DWORD it = 0; GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_ITIME | LOCALE_RETURN_NUMBER, (LPWSTR)&it, 2); g_ckHour = it ? 2 : 1; }   // the old "Follow Windows": settle on what Windows uses now
        { int v = gi(L"ckwt", -1, -1, 5); if (v >= 0) { g_ckWt = v; g_ckStack = gi(L"cksk", 0, 0, 1); } else { g_ckWt = g_ckStyle == 1 ? 4 : 0; g_ckStack = g_ckStyle == 3; } g_ckItal = gi(L"ckit", 0, 0, 1); g_ckFont = gs(L"ckfont"); if (g_ckFont.empty()) g_ckFont = L"Segoe UI Variable"; }
        g_diagLog = gi(L"diaglog", 0, 0, 1) != 0; g_ckDate = gi(L"ckdate", 1, 0, 1); g_ckNow = gi(L"cknow", 0, 0, 1); g_picFull = gi(L"picfull", 0, 0, 1); g_picSmall = gi(L"picsmall", 0, 0, 1); g_picDim = gi(L"picbri", 31, 0, 100); g_devPic[0] = gs(L"devpic1"); g_devPic[1] = gs(L"devpic2"); g_picFile = gs(L"picfile"); g_picFile2 = gs(L"picfile2"); if (g_picFile2.empty() && gi(L"picsmall", 0, 0, 1)) g_picFile2 = g_picFile; g_crashLog = gi(L"crashlog", 1, 0, 1); g_ckPos = gi(L"ckpos", 0, 0, 8); g_ckDrift = gi(L"ckdrift", 0, 0, 1);
        g_partyNp = gi(L"partynp", 7, 0, 8); g_npSize = gi(L"npsize", 0, 0, 2); g_partyNpSize = gi(L"partynpsize", 1, 0, 2); g_partyScr = gs(L"partyscr"); { int old2 = gi(L"partylook2", 0, 0, 3); if (old2 == 3) old2 = 0; /* (Ambient is gone) */ g_partyLook = gi(L"partylook3", old2, 0, 3); } g_partyInfo = gi(L"partyinfo", 1, 0, 1); g_partyCover = gi(L"partycover", 1, 0, 1); g_partyClose = gi(L"partyclose", 0, 0, 1); g_rateBat = gi(L"ratebat", 0, 0, 1);   // the old look list had Mirror bars second
        g_popMedia = gi(L"popmedia", 0, 0, 1); g_popNext = gi(L"popnext", 0, 0, 1); g_popLock = gi(L"poplock", 0, 0, 1); g_micInd = gi(L"micind", 3, 0, 3); g_osdReplace = gi(L"osdreplace", 1, 0, 1) != 0;
        if (!gi(L"logclean", 0, 0, 1)) { DeleteFileW(DdcFile(L"knob-log.txt").c_str()); g_logCleaned = true; }   // once: older logs had song titles in them
        g_fPos = gi(L"fpos", 0, 0, 5); g_fScreen = gi(L"fscreen", 0, 0, 2); g_fStayMs = gi(L"fstayms", 2000, 0, 60000); g_fAnimMs = gi(L"fanimms", 300, 0, 2000); g_lkStayMs = gi(L"lkstayms", g_fStayMs ? g_fStayMs : 2000, 100, 60000); g_fXfOn = gi(L"fxfon", 1, 0, 1) != 0; g_fXfMs = gi(L"fxfms", 300, 0, 2000);
        g_fLayout = gi(L"flayout2", gi(L"flayout", 0, 0, 1) ? 5 : 0, 0, 5); if (g_fLayout == 0) g_fLayout = 1;   // Standard is gone (it becomes Big cover); Standard, Big cover, Island, Vinyl, Poster, Slim (the old Compact is Slim)
        g_fPill = gi(L"fpill", 0, 0, 1); g_esPrev = gi(L"esprev", -1, -1, 100);
        { int g2 = gi(L"fglow2", 1, 0, 4); g_fGlow = gi(L"fglow3", g2 == 3 ? 1 : g2 == 4 ? 3 : g2, 0, 5); } g_lkKeys = gi(L"lkkeys2", gi(L"lkkeys", 15, 0, 15) | 16, 0, 31);   // Mic joined the list: on for everyone at first   // the old glow list had Aurora fourth; Edge light is gone too: it becomes Rising glow
        g_fCentre = true; g_fPlayer = true;   // always: the title is centred and the player's name shows (their switches are gone)
    }
    { wchar_t cb[512] = {}; GetPrivateProfileStringW(L"main", L"calldev", L"", cb, 512, g_iniPath.c_str()); g_callDev = cb; }
    { wchar_t cb[512] = {}; GetPrivateProfileStringW(L"main", L"prefout", L"", cb, 512, g_iniPath.c_str()); g_prefOut = cb; GetPrivateProfileStringW(L"main", L"prefoutname", L"", cb, 512, g_iniPath.c_str()); g_prefOutName = cb; }
    {   // sections stored as key=value lists
        auto readSection = [&](const wchar_t* sec, auto fn) {
            std::vector<wchar_t> b(32768);
            DWORD n = GetPrivateProfileSectionW(sec, b.data(), (DWORD)b.size(), g_iniPath.c_str());
            for (wchar_t* p = b.data(); p < b.data() + n && *p; p += wcslen(p) + 1) {
                std::wstring kv = p; size_t eq = kv.rfind(L'=');
                if (eq != std::wstring::npos) fn(kv.substr(0, eq), kv.substr(eq + 1));
            }
        };
        readSection(L"delay", [](const std::wstring& k, const std::wstring& v) { g_delay[k] = _wtoi(v.c_str()); });
        readSection(L"ddcworked", [](const std::wstring& k, const std::wstring&) { g_ddcWorked.insert(k); });
        readSection(L"ddcsendonly", [](const std::wstring& k, const std::wstring&) { g_sendOnly.insert(k); });
        readSection(L"lastdisplay", [](const std::wstring& k, const std::wstring& v) {
            int b = -1, c = -1; if (swscanf(v.c_str(), L"%d,%d", &b, &c) >= 1) g_lastMon[k] = {b, c}; });
        if (!GetPrivateProfileIntW(L"main", L"lastmon0fixed", 0, g_iniPath.c_str())) {   // once: a 0 saved by Turn off displays (before 1.44.38) would put a monitor back dark now that restoring is always on
            for (auto& lm : g_lastMon) if (lm.second.first == 0) lm.second.first = -1;
            WritePrivateProfileStringW(L"main", L"lastmon0fixed", L"1", g_iniPath.c_str());
        }
    }
    if (!GetPrivateProfileIntW(L"main", L"posterbg", 0, g_iniPath.c_str())) {   // once: Poster became the Centered layout with Cover photo as its background, so it looks the same
        if (g_fLayout == 4) g_fGlow = 5;
        if (g_fGlow == 2) g_fGlow = 5;   // Blurred cover and Cover photo are one now
        if (g_fGlow == 4) g_fGlow = 3;   // Sharp wave is now Pulse with the music
        WritePrivateProfileStringW(L"main", L"posterbg", L"1", g_iniPath.c_str());
    }
    g_step = (int)GetPrivateProfileIntW(L"main", L"step", 5, g_iniPath.c_str());
    if (g_step != 2 && g_step != 5 && g_step != 10) g_step = 5;
    g_sc.clear();
    int nsc = (int)GetPrivateProfileIntW(L"shortcuts", L"count", -1, g_iniPath.c_str());
    if (nsc >= 0) {
        for (int i = 0; i < nsc && i < 64; i++) {
            wchar_t b[512];
            if (!GetPrivateProfileStringW(L"shortcuts", (L"s" + std::to_wstring(i)).c_str(), L"", b, 512, g_iniPath.c_str())) continue;
            std::wstring s = b; Shortcut x{-1, L"", {0, 0, false}};
            size_t p1 = s.find(L'|'), p2 = p1 == std::wstring::npos ? p1 : s.find(L'|', p1 + 1), p3 = p2 == std::wstring::npos ? p2 : s.find(L'|', p2 + 1);
            if (p3 == std::wstring::npos) continue;
            std::wstring key = s.substr(0, p1);
            for (int a = 0; a < HK_COUNT; a++) if (key == HK_KEYS[a]) x.act = a;
            if (x.act < 0) continue;
            x.k.mods = (UINT)_wtoi(s.substr(p1 + 1, p2 - p1 - 1).c_str()); x.k.vk = (UINT)_wtoi(s.substr(p2 + 1, p3 - p2 - 1).c_str());
            x.param = s.substr(p3 + 1);
            g_sc.push_back(x);
        }
    }
    int np = (int)GetPrivateProfileIntW(L"profiles", L"count", -1, g_iniPath.c_str());
    if (np < 0) { g_prof = {{L"Day", {}}, {L"Evening", {}}, {L"Night", {}}}; np = 3; }   // first run
    else g_prof.resize(std::min(np, MAX_PROFILES));
    for (int p = 0; p < (int)g_prof.size(); p++) {   // "monitor|brightness|contrast;..."
        wchar_t nm[128];
        if (GetPrivateProfileStringW(L"profiles", (L"name" + std::to_wstring(p)).c_str(), L"", nm, 128, g_iniPath.c_str()) && nm[0]) g_prof[p].name = nm;
        if (g_prof[p].name.empty()) g_prof[p].name = L"Profile " + std::to_wstring(p + 1);
        std::vector<wchar_t> b(8192);
        GetPrivateProfileStringW(L"profiles", (L"p" + std::to_wstring(p)).c_str(), L"", b.data(), (DWORD)b.size(), g_iniPath.c_str());
        std::wstring all = b.data(), item;
        auto take = [&](const std::wstring& it) {
            size_t a = it.rfind(L'|'); if (a == std::wstring::npos) return;
            size_t c = it.rfind(L'|', a - 1); if (c == std::wstring::npos) return;
            g_prof[p].v[it.substr(0, c)] = {_wtoi(it.substr(c + 1, a - c - 1).c_str()), _wtoi(it.substr(a + 1).c_str())};
        };
        for (wchar_t ch : all) { if (ch == L';') { take(item); item.clear(); } else item += ch; }
        if (!item.empty()) take(item);
    }
}
static void SaveSettingsImpl();
static void RunFlagEnd();
static void SaveSettings() { SaveSettingsImpl(); if (g_clockPrev) InvalidateRect(g_clockPrev, nullptr, FALSE); }
// settings.ini in memory, for writing it in one go. Same format and encoding Windows' profile functions use (ANSI, or UTF-16 if the
// file starts with its mark), so the loader reads it unchanged
struct IniDoc {
    struct Ent { std::wstring k, v; bool eq; };
    std::vector<std::pair<std::wstring, std::vector<Ent>>> secs;
    bool utf16 = false;
    std::vector<Ent>& Sec(const std::wstring& n) {
        for (auto& s2 : secs) if (!_wcsicmp(s2.first.c_str(), n.c_str())) return s2.second;
        secs.push_back({n, {}}); return secs.back().second;
    }
    void Load(const std::wstring& path) {
        HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE) return;
        LARGE_INTEGER sz = {}; GetFileSizeEx(f, &sz); std::string raw((size_t)std::min<LONGLONG>(sz.QuadPart, 8 << 20), '\0');
        DWORD rd = 0; if (!raw.empty()) ReadFile(f, &raw[0], (DWORD)raw.size(), &rd, nullptr); CloseHandle(f); raw.resize(rd);
        std::wstring t;
        if (raw.size() >= 2 && (BYTE)raw[0] == 0xFF && (BYTE)raw[1] == 0xFE) { utf16 = true; t.assign((const wchar_t*)(raw.data() + 2), (raw.size() - 2) / 2); }
        else if (!raw.empty()) { int n = MultiByteToWideChar(CP_ACP, 0, raw.data(), (int)raw.size(), nullptr, 0); t.resize(n); MultiByteToWideChar(CP_ACP, 0, raw.data(), (int)raw.size(), &t[0], n); }
        std::vector<Ent>* cur = &Sec(L"");
        size_t a = 0;
        while (a < t.size()) {
            size_t b = t.find(L'\n', a); if (b == std::wstring::npos) b = t.size();
            std::wstring line = t.substr(a, b - a); a = b + 1;
            if (!line.empty() && line.back() == L'\r') line.pop_back();
            size_t s0 = line.find_first_not_of(L" \t"); if (s0 == std::wstring::npos) continue;
            if (line[s0] == L'[') { size_t e = line.find(L']', s0); cur = &Sec(line.substr(s0 + 1, e == std::wstring::npos ? std::wstring::npos : e - s0 - 1)); continue; }
            size_t eq = line.find(L'=');
            if (eq == std::wstring::npos || line[s0] == L';') { cur->push_back({line, L"", false}); continue; }
            std::wstring k = line.substr(0, eq); while (!k.empty() && (k.back() == L' ' || k.back() == L'\t')) k.pop_back(); k.erase(0, k.find_first_not_of(L" \t"));
            cur->push_back({k, line.substr(eq + 1), true});
        }
    }
    void Set(const std::wstring& sec, const std::wstring& k, const std::wstring& v) {
        auto& es = Sec(sec);
        for (auto& e : es) if (e.eq && !_wcsicmp(e.k.c_str(), k.c_str())) { e.v = v; return; }
        es.push_back({k, v, true});
    }
    void SetSection(const std::wstring& sec, const wchar_t* raw) {   // like WritePrivateProfileSectionW: "k=v\0k=v\0\0" replaces the whole section
        auto& es = Sec(sec); es.clear();
        for (const wchar_t* q = raw; q && *q; q += wcslen(q) + 1) {
            std::wstring line = q; size_t eq = line.find(L'=');
            if (eq == std::wstring::npos) es.push_back({line, L"", false}); else es.push_back({line.substr(0, eq), line.substr(eq + 1), true});
        }
    }
    void Save(const std::wstring& path) {
        std::wstring t;
        for (auto& s2 : secs) {
            if (s2.first.empty() && s2.second.empty()) continue;
            if (!s2.first.empty()) t += L"[" + s2.first + L"]\r\n";
            for (auto& e : s2.second) t += e.eq ? e.k + L"=" + e.v + L"\r\n" : e.k + L"\r\n";
        }
        std::string out;
        if (utf16) { out = "\xFF\xFE"; out.append((const char*)t.data(), t.size() * 2); }
        else { int n = WideCharToMultiByte(CP_ACP, 0, t.c_str(), (int)t.size(), nullptr, 0, nullptr, nullptr); out.resize(n); WideCharToMultiByte(CP_ACP, 0, t.c_str(), (int)t.size(), &out[0], n, nullptr, nullptr); }
        std::wstring tmp = path + L".tmp";
        HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return;
        DWORD w = 0; bool ok = WriteFile(f, out.data(), (DWORD)out.size(), &w, nullptr) && w == out.size(); FlushFileBuffers(f); CloseHandle(f);
        if (ok && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) WritePrivateProfileStringW(nullptr, nullptr, nullptr, path.c_str());   // (and Windows forgets any copy it kept)
        else DeleteFileW(tmp.c_str());
    }
};
static void SaveSettingsImpl() {
    if (g_noSave) return;
    // one write: the file as it is (every key, also those written elsewhere) is read into memory, all the changes go there, and the
    // whole file is written once to settings.ini.tmp and put in place; before, each of the ~80 values rewrote the file
    IniDoc ini; ini.Load(g_iniPath);
    auto Wps = [&](const wchar_t* sec, const wchar_t* key, const wchar_t* val, const wchar_t*) { ini.Set(sec, key, val); };
    auto Wpss = [&](const wchar_t* sec, const wchar_t* raw, const wchar_t*) { ini.SetSection(sec, raw); };
    std::wstring s;
    for (auto& id : g_mirror) { if (!s.empty()) s += L'|'; s += id; }
    Wps(L"main", L"mirror", s.c_str(), g_iniPath.c_str());
    Wps(L"main", L"theme", std::to_wstring(g_themeMode).c_str(), g_iniPath.c_str());
    Wps(L"main", L"openon", std::to_wstring(g_openOn).c_str(), g_iniPath.c_str());
    Wps(L"main", L"autoswitch", g_autoSwitch ? L"1" : L"0", g_iniPath.c_str());
    Wps(L"main", L"newseen", std::to_wstring(g_newSeen).c_str(), g_iniPath.c_str());
    {
        auto wi = [&](const wchar_t* k, int v) { Wps(L"main", k, std::to_wstring(v).c_str(), g_iniPath.c_str()); };
        wi(L"offdelay2", g_offDelay); wi(L"offclock", g_offClock); wi(L"offfull", g_offFull); Wps(L"main", L"clockscr", g_clockScr.c_str(), g_iniPath.c_str());
        wi(L"ckstyle", g_ckStyle); wi(L"ckwt", g_ckWt); wi(L"cksk", g_ckStack); wi(L"ckit", g_ckItal); Wps(L"main", L"ckfont", g_ckFont.c_str(), g_iniPath.c_str()); wi(L"cksz", g_ckSize); wi(L"ckbr", g_ckBright); wi(L"ckcolour", g_ckColour); wi(L"ckcustom", g_ckCustom); wi(L"ckhour", g_ckHour); wi(L"ckdate", g_ckDate); wi(L"cknow", g_ckNow);
        wi(L"picfull", g_picFull); wi(L"picsmall", g_picSmall); wi(L"picbri", g_picDim); wi(L"crashlog", g_crashLog); wi(L"diaglog", g_diagLog); wi(L"ckpos", g_ckPos); wi(L"nppos", g_npPos); wi(L"pippos", g_pipPos); wi(L"pipfx", (int)lroundf(g_pipFX)); wi(L"pipfy", (int)lroundf(g_pipFY)); wi(L"pipfx10", (int)lroundf(g_pipFX * 10)); wi(L"pipfy10", (int)lroundf(g_pipFY * 10)); wi(L"piprnd", g_pipRound);
        for (int q = 0; q < 2; q++) { wchar_t kz[16], kx[16], ky[16]; swprintf(kz, 16, L"picz%d", q); swprintf(kx, 16, L"picx%d", q); swprintf(ky, 16, L"picy%d", q); wi(kz, (int)lroundf(g_picZ[q])); { wchar_t kt[16]; swprintf(kt, 16, L"piczt%d", q); wi(kt, (int)lroundf(g_picZ[q] * 10)); } { wchar_t mx[16], my[16]; swprintf(mx, 16, L"pxm%d", q); swprintf(my, 16, L"pym%d", q); wi(mx, (int)lroundf(g_picX[q])); wi(my, (int)lroundf(g_picY[q])); } } wi(L"ckdrift", g_ckDrift); Wps(L"main", L"devpic1", g_devPic[0].c_str(), g_iniPath.c_str()); Wps(L"main", L"devpic2", g_devPic[1].c_str(), g_iniPath.c_str()); Wps(L"main", L"picfile", g_picFile.c_str(), g_iniPath.c_str()); Wps(L"main", L"picfile2", g_picFile2.c_str(), g_iniPath.c_str());
        Wps(L"main", L"partyscr", g_partyScr.c_str(), g_iniPath.c_str()); wi(L"partylook3", g_partyLook); wi(L"partyinfo", g_partyInfo); wi(L"partycover", g_partyCover); wi(L"partynp", g_partyNp); wi(L"npsize", g_npSize); wi(L"partynpsize", g_partyNpSize); wi(L"partyclose", g_partyClose); wi(L"ratebat", g_rateBat);
        wi(L"popmedia", g_popMedia); wi(L"popnext", g_popNext); wi(L"poplock", g_popLock); wi(L"micind", g_micInd); wi(L"osdreplace", g_osdReplace); wi(L"logclean", 1);
        wi(L"fpos", g_fPos); wi(L"fscreen", g_fScreen); wi(L"fstayms", g_fStayMs); wi(L"fanimms", g_fAnimMs); wi(L"lkstayms", g_lkStayMs); wi(L"fxfon", g_fXfOn ? 1 : 0); wi(L"fxfms", g_fXfMs); wi(L"flayout2", g_fLayout); wi(L"fglow3", g_fGlow); wi(L"fpill", g_fPill); wi(L"esprev", g_esPrev); wi(L"lkkeys2", g_lkKeys);
        wi(L"fcentre", g_fCentre); wi(L"fplayer", g_fPlayer);
    }
    Wps(L"main", L"calldev", g_callDev.c_str(), g_iniPath.c_str());
    Wps(L"main", L"prefout", g_prefOut.c_str(), g_iniPath.c_str()); Wps(L"main", L"prefoutname", g_prefOutName.c_str(), g_iniPath.c_str());
    Wps(L"main", L"keepawake", g_keepAwake ? L"1" : L"0", g_iniPath.c_str());
    Wps(L"main", L"tab", std::to_wstring(g_tab).c_str(), g_iniPath.c_str());
    Wps(L"main", L"style", std::to_wstring(g_style).c_str(), g_iniPath.c_str());
    Wps(L"main", L"accentmode", std::to_wstring(g_accentId).c_str(), g_iniPath.c_str());
    Wps(L"main", L"accenthue", std::to_wstring(g_accentHue).c_str(), g_iniPath.c_str());
    Wps(L"main", L"accentsat", std::to_wstring(g_accentSat).c_str(), g_iniPath.c_str());
    {
        std::wstring d, l;
        for (auto& kv : g_delay) if (kv.second != 0) { d += kv.first + L"=" + std::to_wstring(kv.second); d.push_back(0); }
        for (auto& kv : g_lastMon) { l += kv.first + L"=" + std::to_wstring(kv.second.first) + L"," + std::to_wstring(kv.second.second); l.push_back(0); }
        d.push_back(0); l.push_back(0);
        Wpss(L"delay", d.c_str(), g_iniPath.c_str());
        Wpss(L"lastdisplay", l.c_str(), g_iniPath.c_str());
        std::wstring w, so;
        EnterCriticalSection(&g_bcs);
        for (auto& k : g_ddcWorked) { w += k + L"=1"; w.push_back(0); }
        for (auto& k : g_sendOnly) { so += k + L"=1"; so.push_back(0); }
        LeaveCriticalSection(&g_bcs);
        w.push_back(0); so.push_back(0);
        Wpss(L"ddcworked", w.c_str(), g_iniPath.c_str());
        Wpss(L"ddcsendonly", so.c_str(), g_iniPath.c_str());
    }
    Wps(L"main", L"step", std::to_wstring(g_step).c_str(), g_iniPath.c_str());
    Wpss(L"shortcuts", L"\0", g_iniPath.c_str());
    Wps(L"shortcuts", L"count", std::to_wstring(g_sc.size()).c_str(), g_iniPath.c_str());
    for (size_t i = 0; i < g_sc.size(); i++)
        Wps(L"shortcuts", (L"s" + std::to_wstring(i)).c_str(),
            (std::wstring(HK_KEYS[g_sc[i].act]) + L"|" + std::to_wstring(g_sc[i].k.mods) + L"|" + std::to_wstring(g_sc[i].k.vk) + L"|" + g_sc[i].param).c_str(), g_iniPath.c_str());
    Wpss(L"profiles", L"\0", g_iniPath.c_str());   // rewrite the whole section
    Wps(L"profiles", L"count", std::to_wstring(g_prof.size()).c_str(), g_iniPath.c_str());
    for (int p = 0; p < (int)g_prof.size(); p++) {
        Wps(L"profiles", (L"name" + std::to_wstring(p)).c_str(), g_prof[p].name.c_str(), g_iniPath.c_str());
        std::wstring v;
        for (auto& kv : g_prof[p].v) { if (!v.empty()) v += L';'; v += kv.first + L"|" + std::to_wstring(kv.second.first) + L"|" + std::to_wstring(kv.second.second); }
        Wps(L"profiles", (L"p" + std::to_wstring(p)).c_str(), v.c_str(), g_iniPath.c_str());
    }
    ini.Save(g_iniPath);
}

static const wchar_t* RUNKEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static bool StartupEnabled() {
    HKEY k; if (RegOpenKeyExW(HKEY_CURRENT_USER, RUNKEY, 0, KEY_READ, &k)) return false;
    bool r = RegQueryValueExW(k, APP_NAME, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
    RegCloseKey(k); return r;
}
static void SetStartup(bool on, const wchar_t* exePath = nullptr) {
    HKEY k; if (RegCreateKeyExW(HKEY_CURRENT_USER, RUNKEY, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr)) return;
    if (on) {
        wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
        if (exePath) lstrcpynW(exe, exePath, MAX_PATH);
        std::wstring v = L"\"" + std::wstring(exe) + L"\"";
        RegSetValueExW(k, APP_NAME, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    } else RegDeleteValueW(k, APP_NAME);
    RegCloseKey(k);
}
static void ApplyKeepAwake() {
    SetThreadExecutionState(g_keepAwake ? (ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED) : ES_CONTINUOUS);
}

// ---------------------------------------------------------------- audio: devices
class NotifClient final : public IMMNotificationClient {
    LONG m_ref = 1;
    void Post() { if (g_hwnd) PostMessageW(g_hwnd, WM_APP_AUDIOCHANGED, 0, 0); }
public:
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&m_ref); }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = InterlockedDecrement(&m_ref); if (!r) delete this; return r; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** p) override {
        if (riid == IID_IUnknown || riid == __uuidof(IMMNotificationClient)) { *p = this; AddRef(); return S_OK; }
        *p = nullptr; return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { Post(); return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { Post(); return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { Post(); return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow, ERole, LPCWSTR) override { Post(); return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
};
static NotifClient* g_notif;

static volatile LONG g_volPending = 0;
class VolCallback final : public IAudioEndpointVolumeCallback {
    LONG m_ref = 1;
public:
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&m_ref); }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = InterlockedDecrement(&m_ref); if (!r) delete this; return r; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** p) override {
        if (riid == IID_IUnknown || riid == __uuidof(IAudioEndpointVolumeCallback)) { *p = this; AddRef(); return S_OK; }
        *p = nullptr; return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA) override {
        if (!InterlockedExchange(&g_volPending, 1) && g_hwnd) PostMessageW(g_hwnd, WM_APP_VOLCHANGED, 0, 0);   // coalesce bursts
        return S_OK;
    }
};
static VolCallback* g_volCb;

static std::wstring PropStr(IPropertyStore* ps, const PROPERTYKEY& k) {
    PROPVARIANT pv; PropVariantInit(&pv); std::wstring r;
    if (SUCCEEDED(ps->GetValue(k, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) r = pv.pwszVal;
    PropVariantClear(&pv);
    return r;
}

static void FreeEndpoints(std::vector<Endpoint>& v) {
    for (auto& e : v) if (e.vol) { if (g_volCb) e.vol->UnregisterControlChangeNotify(g_volCb); e.vol->Release(); }
    v.clear();
}

// ---- what kind of device is this, and what should we call it?
static bool HasWord(const std::wstring& low, const wchar_t* w) {   // whole-word-ish match
    size_t L = wcslen(w);
    for (size_t p = low.find(w); p != std::wstring::npos; p = low.find(w, p + 1)) {
        bool a = p == 0 || !iswalnum(low[p - 1]), b = p + L >= low.size() || !iswalnum(low[p + L]);
        if (a && b) return true;
    }
    return false;
}
static bool LooksLikeEarbuds(const std::wstring& name) {
    std::wstring l = ToLower(name);
    for (auto w : {L"buds", L"airpods", L"earpods", L"earbuds", L"freebuds", L"pods", L"tws", L"ear"}) if (HasWord(l, w)) return true;
    for (auto w : {L"buds ", L"wf-", L"galaxy buds", L"pixel buds", L"jabra elite", L"nothing ear", L"ear (", L"liberty"}) if (l.find(w) != std::wstring::npos) return true;
    return l.size() > 4 && l.compare(l.size() - 4, 4, L"buds") == 0;
}
static bool IsGenericName(const std::wstring& n) {
    std::wstring l = ToLower(n);
    for (auto w : {L"speakers", L"speaker", L"headphones", L"headphone", L"headset", L"speakers/headphones", L"headset earphone", L"digital output",
                   L"line out", L"spdif out", L"s/pdif", L"microphone", L"microphone array", L"headset microphone", L"line in", L"hands-free", L"stereo mix", L"external microphone"})
        if (l == w) return true;
    return false;
}
static bool IsCodecName(const std::wstring& n) {   // chip / driver names that mean nothing to people
    std::wstring l = ToLower(n);
    for (auto w : {L"realtek", L"high definition audio", L"intel", L"smart sound", L"amd", L"conexant", L"idt", L"cirrus", L"synaptics", L"audio device", L"soundwire", L"sound blaster", L"nvidia", L"microsoft"})
        if (l.find(w) != std::wstring::npos) return true;
    return false;
}
static std::wstring CleanBtName(std::wstring n) {   // "Buds Pro 2 Hands-Free AG Audio" -> "Buds Pro 2"
    for (auto w : {L" Hands-Free AG Audio", L" Hands-Free", L" Stereo", L" Headset", L" Avrcp Transport"}) {
        size_t p = n.find(w); if (p != std::wstring::npos && p > 0) n = n.substr(0, p);
    }
    return n;
}
static bool IsLaptop() {
    static int v = -1;
    if (v < 0) { SYSTEM_POWER_STATUS ps; v = GetSystemPowerStatus(&ps) && ps.BatteryFlag != 128 && ps.BatteryFlag != 255 ? 1 : 0; }
    return v == 1;
}
static std::wstring ConnectedPath(IMMDevice* dev) {   // the hardware behind the endpoint: hdaudio / usb / bthenum / root ...
    std::wstring r;
    IDeviceTopology* t = nullptr;
    if (SUCCEEDED(dev->Activate(__uuidof(IDeviceTopology), CLSCTX_ALL, nullptr, (void**)&t)) && t) {
        IConnector* c = nullptr;
        if (SUCCEEDED(t->GetConnector(0, &c)) && c) {
            LPWSTR id = nullptr;
            if (SUCCEEDED(c->GetDeviceIdConnectedTo(&id)) && id) { r = ToLower(id); CoTaskMemFree(id); }
            c->Release();
        }
        t->Release();
    }
    return r;
}
// Bluetooth speakers often report a plain hardware path, so also ask: does this endpoint's physical device (container) have a Bluetooth part?
static const PROPERTYKEY PK_ContainerId = {{0x8c7ed206, 0x3f8a, 0x4827, {0xb3, 0xab, 0xae, 0x9e, 0x1f, 0xae, 0xfc, 0x6c}}, 2};
static std::set<std::wstring> g_btContainers;
static std::map<std::wstring, int> g_btBattery;   // container -> battery percent, for Bluetooth devices that report it
struct BtOther { std::wstring cont, name; int icon = DI_BTDEV; int battery = -1; };   // a connected Bluetooth device that isn't a speaker, with its battery
static std::vector<BtOther> g_btOthers;
struct BtOff { std::wstring cont, name; int icon = DI_SPEAKER; unsigned long long addr = 0; };   // the speaker or earbuds Knob disconnected last: its row stays, faded, so one click brings it back
static BtOff g_btOff, g_btOffNext;   // ...; the one being let go now
static std::wstring g_budsOut, g_rmOut;   // the output of the earbuds, and of the realme speaker, Knob is talking to
static volatile LONG g_btJobGen = 0;   // a newer request makes an older one stop where it is
struct BtBusy { bool connect; DWORD t0; int state; DWORD tEnd; };   // state: 0 asking / waiting for it to show up, -1 it didn't work
static std::map<std::wstring, BtBusy> g_btBusy;   // container -> a Connect or Disconnect in progress
static void KLog(const wchar_t* tag, const wchar_t* fmt, ...);
static std::wstring GuidKey(const GUID& g) { wchar_t b[64]; swprintf(b, 64, L"%08lx-%04x-%04x-%02x%02x%02x%02x%02x%02x%02x%02x", g.Data1, g.Data2, g.Data3, g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]); return b; }
struct BtInfo { std::wstring name; bool connected = false; unsigned cod = 0; unsigned long long addr = 0; };   // a Bluetooth device as its device nodes tell it
static std::map<std::wstring, BtInfo> g_btInfo;   // container -> name, connected, class of device, address
static unsigned long long BtAddrIn(const std::wstring& id);
static void RefreshBtContainers(const std::set<std::wstring>* only = nullptr) {   // only: just re-read these devices' batteries
    if (!only) { g_btContainers.clear(); g_btBattery.clear(); g_btInfo.clear(); }
    else for (auto& k : *only) g_btBattery.erase(k);   // read fresh (each device keeps its highest part's reading)
    static const DEVPROPKEY bk = {{0x104ea319, 0x6ee2, 0x4701, {0xbd, 0x47, 0x8d, 0xdb, 0xf4, 0x25, 0xbb, 0xe5}}, 2};   // Windows keeps a Bluetooth device's battery here
    static const DEVPROPKEY dk = {{0x8c7ed206, 0x3f8a, 0x4827, {0xb3, 0xab, 0xae, 0x9e, 0x1f, 0xae, 0xfc, 0x6c}}, 2};
    for (auto en : {L"BTHENUM", L"BTHLEENUM", L"BTHHFENUM", L"BTHLE"}) {
        ULONG len = 0;
        if (CM_Get_Device_ID_List_SizeW(&len, en, CM_GETIDLIST_FILTER_ENUMERATOR) != CR_SUCCESS || len < 2) continue;
        std::vector<wchar_t> buf(len + 2, 0);
        if (CM_Get_Device_ID_ListW(en, buf.data(), len, CM_GETIDLIST_FILTER_ENUMERATOR) != CR_SUCCESS) continue;
        for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1) {
            DEVINST di; if (CM_Locate_DevNodeW(&di, (DEVINSTID_W)p, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) continue;
            GUID g{}; DEVPROPTYPE ty = 0; ULONG sz = sizeof(g);
            if (CM_Get_DevNode_PropertyW(di, &dk, &ty, (PBYTE)&g, &sz, 0) == CR_SUCCESS && sz == sizeof(g)) {
                std::wstring k = GuidKey(g);
                if (only && !only->count(k)) continue;
                if (k != L"00000000-0000-0000-ffff-ffffffffffff" && k != L"00000000-0000-0000-0000-000000000000") {   // not the PC itself: the Bluetooth radio lives there, and the built-in speakers too
                    g_btContainers.insert(k);
                    BYTE pct = 0; DEVPROPTYPE bt2 = 0; ULONG bs = sizeof(pct);
                    if (CM_Get_DevNode_PropertyW(di, &bk, &bt2, &pct, &bs, 0) == CR_SUCCESS && bs >= 1 && pct <= 100) { auto it = g_btBattery.find(k); if (it == g_btBattery.end() || pct > it->second) g_btBattery[k] = pct; }
                    if (!only) {   // what the device is and whether it's connected (the devices that aren't speakers: mouse, keyboard, controller)
                        static const DEVPROPKEY ck = {{0x83da6326, 0x97a6, 0x4088, {0x94, 0x53, 0xa1, 0x92, 0x3f, 0x57, 0x3b, 0x29}}, 15};   // connected (Windows sets it on a Bluetooth device's nodes)
                        static const DEVPROPKEY cdk = {{0x2bd67d8b, 0x8beb, 0x48d5, {0x87, 0xe0, 0x6c, 0xda, 0x34, 0x28, 0x04, 0x0a}}, 10};   // class of device (classic devices)
                        static const DEVPROPKEY fk = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};   // friendly name
                        BtInfo& bi = g_btInfo[k];
                        if (!bi.addr) bi.addr = BtAddrIn(p);   // the device's address is in its nodes' ids ("BTHENUM\\DEV_AABBCCDDEEFF", "...&0&AABBCCDDEEFF_C00000000")
                        DEVPROP_BOOLEAN on = 0; DEVPROPTYPE ty2 = 0; ULONG os = sizeof(on);
                        if (CM_Get_DevNode_PropertyW(di, &ck, &ty2, (PBYTE)&on, &os, 0) == CR_SUCCESS && on) bi.connected = true;
                        bool base = _wcsnicmp(p, L"BTHENUM\\DEV_", 12) == 0 || _wcsnicmp(p, L"BTHLE\\DEV_", 10) == 0;   // the device itself, not one of its services
                        if (base) {
                            wchar_t nm[256] = {}; ULONG ns = sizeof(nm);
                            if (CM_Get_DevNode_PropertyW(di, &fk, &ty2, (PBYTE)nm, &ns, 0) == CR_SUCCESS && nm[0]) bi.name = nm;
                            UINT32 cod = 0; ULONG cs2 = sizeof(cod);
                            if (CM_Get_DevNode_PropertyW(di, &cdk, &ty2, (PBYTE)&cod, &cs2, 0) == CR_SUCCESS) bi.cod = cod;
                        }
                    }
                }
            }
        }
    }
}
static bool InBtContainer(IPropertyStore* ps, int* battery = nullptr, std::wstring* cont = nullptr) {
    PROPVARIANT pv; PropVariantInit(&pv); bool r = false; std::wstring key;
    if (SUCCEEDED(ps->GetValue(PK_ContainerId, &pv))) {
        if (pv.vt == VT_CLSID && pv.puuid) key = GuidKey(*pv.puuid);
        else if (pv.vt == VT_LPWSTR && pv.pwszVal) { GUID g; if (SUCCEEDED(CLSIDFromString(pv.pwszVal, &g))) key = GuidKey(g); }
        r = !key.empty() && g_btContainers.count(key) > 0;
        if (r && battery) { auto it = g_btBattery.find(key); if (it != g_btBattery.end()) *battery = it->second; }
        if (r && cont) *cont = key;
    }
    PropVariantClear(&pv); return r;
}
static unsigned long long BtAddrIn(const std::wstring& id) {   // the twelve hex digits of a Bluetooth address in a driver's id ("...&0&aabbccddeeff_c00000000"), 0 if none
    unsigned long long found = 0;
    for (size_t i = 0; i + 12 <= id.size(); i++) {
        bool hex = true; for (size_t k = i; k < i + 12 && hex; k++) hex = iswxdigit(id[k]) != 0;
        if (!hex || (i + 12 < id.size() && iswalnum(id[i + 12]))) continue;
        bool after = (i > 0 && id[i - 1] == L'&') || (i >= 4 && _wcsnicmp(id.c_str() + i - 4, L"dev_", 4) == 0);   // not the end of a GUID (a dash stands before that)
        if (after) found = wcstoull(id.substr(i, 12).c_str(), nullptr, 16);
    }
    return found;
}
static std::wstring MaskAddr(std::wstring id) {   // a driver id for the log, with the Bluetooth address left out
    for (size_t i = 0; i + 12 <= id.size(); i++) {
        bool hex = true; for (size_t k = i; k < i + 12 && hex; k++) hex = iswxdigit(id[k]) != 0;
        if (hex && (i + 12 == id.size() || !iswalnum(id[i + 12])) && ((i > 0 && id[i - 1] == L'&') || (i >= 4 && _wcsnicmp(id.c_str() + i - 4, L"dev_", 4) == 0))) { id.replace(i, 12, L"<addr>"); i += 5; }
    }
    return id;
}
static void Classify(Endpoint& e, bool capture, UINT ff, const std::wstring& path) {
    std::wstring nm = e.rawName, ifc = e.rawIface, both = ToLower(nm + L" " + ifc);
    bool inCont = path.find(L"|btcontainer") != std::wstring::npos;   // the physical device also has a Bluetooth part: only believed when the sound chip isn't the PC's own
    bool bt = path.find(L"bth") != std::wstring::npos || path.find(L"bluetooth") != std::wstring::npos;
    bool builtChip = path.find(L"hdaudio") != std::wstring::npos || path.find(L"intelaudio") != std::wstring::npos || path.find(L"intcaudio") != std::wstring::npos ||
                     path.find(L"acp") != std::wstring::npos || path.find(L"sst") != std::wstring::npos || path.find(L"soundwire") != std::wstring::npos || path.find(L"pci") != std::wstring::npos;
    if (!bt && inCont && !builtChip && path.find(L"usb") == std::wstring::npos) bt = true;
    bool usb = !bt && path.find(L"usb") != std::wstring::npos;
    bool codec = !bt && !usb && builtChip;   // built-in sound chip
    if (!bt && !usb && !codec && (ff == 3 || ff == 5) && !IsCodecName(ifc) && !ifc.empty() && LooksLikeEarbuds(ifc)) bt = true;   // earbuds are wireless
    bool virt = path.find(L"root#") != std::wstring::npos || path.find(L"\\root") != std::wstring::npos;
    for (auto w : {L"vb-audio", L"voicemeeter", L"virtual", L"steam streaming", L"nvidia broadcast", L"cable input", L"cable output"}) if (both.find(w) != std::wstring::npos) virt = true;
    if (bt) virt = false;
    bool headset = ff == 3 || ff == 5;
    e.bt = bt;
    std::wstring name = nm;   // only for the earbuds check: a generic name ("Headphones") gives way to the device's own
    if (IsGenericName(nm) && !ifc.empty() && !IsCodecName(ifc)) name = bt ? CleanBtName(ifc) : ifc;
    if (capture) {
        e.icon = (bt || headset) ? DI_HEADPHONES : DI_MIC;
        if (!bt && !usb && virt) e.icon = DI_VIRTUAL;
    }
    else if (ff == 9 || ff == 0) e.icon = DI_DISPLAY;   // HDMI / DP, wireless display
    else if (virt) e.icon = DI_VIRTUAL;
    else if (bt) e.icon = LooksLikeEarbuds(name) ? DI_EARBUDS : headset ? DI_HEADPHONES : DI_SPEAKER;
    else if (usb) e.icon = headset ? (LooksLikeEarbuds(name) ? DI_EARBUDS : DI_HEADPHONES) : DI_USB;
    else if (headset) e.icon = LooksLikeEarbuds(name) ? DI_EARBUDS : DI_HEADPHONES;
    else if (ff == 8 || ff == 2) e.icon = DI_SPEAKER;   // optical, line out
    else if ((ff == 1 || IsGenericName(nm)) && (codec || path.size() <= 1)) e.icon = IsLaptop() ? DI_LAPTOP : DI_SPEAKER;   // built-in
    // names stay exactly as Windows shows them ("Speakers" + "Realtek(R) Audio"); only the icon comes from the checks above
    // the device's own name first ("realme Brick Speaker"), Windows' type name ("Speakers") second
    if (!ifc.empty() && ToLower(ifc) != ToLower(nm)) { e.name = ifc; e.detail = nm; }
    else { e.name = nm; e.detail = L""; }
}
static void DemoEndpoints(EDataFlow flow, std::vector<Endpoint>& v) {
    struct D { const wchar_t *n, *d; int kind, icon; bool bt; int lvl; bool def; };
    static const D out[] = {{L"Realtek(R) Audio", L"Speakers", DK_SPEAKER, DI_LAPTOP, false, 17, true}, {L"Arctis Nova 5", L"Headphones", DK_HEADPHONES, DI_HEADPHONES, false, 100, false},
        {L"realme Brick Speaker", L"Speakers", DK_SPEAKER, DI_SPEAKER, true, 60, false}, {L"Nothing CMF", L"CMF Buds Pro 2", DK_HEADPHONES, DI_EARBUDS, true, 70, false},
        {L"27E2N1100", L"NVIDIA High Definition Audio", DK_DISPLAY, DI_DISPLAY, false, 50, false}, {L"CABLE Input", L"VB-Audio Virtual Cable", DK_SPEAKER, DI_VIRTUAL, false, 100, false}};
    static const D in[] = {{L"Realtek(R) Audio", L"Microphone Array", DK_MIC, DI_MIC, false, 100, true}, {L"Arctis Nova 5", L"Headset Microphone", DK_HEADPHONES, DI_HEADPHONES, false, 85, false}};
    bool o = flow == eRender; const D* L = o ? out : in; int n = o ? 6 : 2;
    for (int i = 0; i < n; i++) { Endpoint e; e.id = (o ? L"demo-out-" : L"demo-in-") + std::to_wstring(i); e.name = L[i].n; e.detail = L[i].d; e.kind = L[i].kind; e.icon = L[i].icon;
        e.bt = L[i].bt; if (e.bt) e.battery = i == 2 ? 82 : 64; e.level = L[i].lvl / 100.f; e.isDefault = L[i].def; v.push_back(e); }
    static bool once = false;
    if (o && !once) { once = true; g_mirror = {L"demo-out-1"}; g_delay[L"demo-out-1"] = -10; g_delay[L"demo-out-2"] = -200; }   // the design's state: two speakers together, synced
    if (o && !g_demoDefault.empty()) for (auto& e : v) e.isDefault = e.id == g_demoDefault;
    if (o) g_btOthers = {{L"demo-mouse", L"MX Master 3S", DI_MOUSE, 64}, {L"demo-pad", L"Xbox Wireless Controller", DI_GAMEPAD, 18}};   // other Bluetooth devices with a battery
    if (o) for (auto& e : v) if (e.bt) e.cont = L"demo-cont-" + e.id;
}
static void LoadBtOthers();
static void LoadEndpoints(EDataFlow flow, std::vector<Endpoint>& v) {
    FreeEndpoints(v);
    if (g_demo) { DemoEndpoints(flow, v); return; }
    if (!g_enum) return;
    RefreshBtContainers();
    std::wstring defId;
    IMMDevice* d = nullptr;
    if (SUCCEEDED(g_enum->GetDefaultAudioEndpoint(flow, eConsole, &d))) {
        LPWSTR id = nullptr;
        if (SUCCEEDED(d->GetId(&id))) { defId = id; CoTaskMemFree(id); }
        d->Release();
    }
    IMMDeviceCollection* c = nullptr;
    if (FAILED(g_enum->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &c))) return;
    UINT n = 0; c->GetCount(&n);
    for (UINT i = 0; i < n; i++) {
        IMMDevice* dev = nullptr;
        if (FAILED(c->Item(i, &dev))) continue;
        Endpoint e;
        LPWSTR id = nullptr;
        if (SUCCEEDED(dev->GetId(&id))) { e.id = id; CoTaskMemFree(id); }
        e.kind = flow == eCapture ? DK_MIC : DK_SPEAKER;
        IPropertyStore* ps = nullptr;
        UINT ff = 10;
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &ps))) {
            e.name = PropStr(ps, PK_DeviceDesc);
            e.detail = PropStr(ps, PK_IfaceName);
            if (e.name.empty()) e.name = PropStr(ps, PK_FriendlyName);
            PROPVARIANT pv; PropVariantInit(&pv);
            if (SUCCEEDED(ps->GetValue(PK_FormFactor, &pv)) && (pv.vt == VT_UI4 || pv.vt == VT_I4)) {
                ff = pv.ulVal;
                if (ff == 3 || ff == 5) e.kind = DK_HEADPHONES;          // Headphones, Headset
                else if (ff == 9) e.kind = DK_DISPLAY;                   // DigitalAudioDisplayDevice (HDMI/DP)
                else if (ff == 4) e.kind = DK_MIC;
            }
            PropVariantClear(&pv);
            ps->Release();
        }
        if (e.name.empty()) e.name = L"Audio device";
        e.rawName = e.name; e.rawIface = e.detail;
        std::wstring hwPath, cont; int batt = -1;
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &ps))) { hwPath = ToLower(PropStr(ps, PK_HwInstance)); if (InBtContainer(ps, &batt, &cont)) hwPath += L"|btcontainer"; ps->Release(); ps = nullptr; }
        std::wstring filt = ConnectedPath(dev);
        Classify(e, flow == eCapture, ff, hwPath + L"|" + filt);
        if (e.bt && flow != eCapture) {
            e.battery = batt; e.cont = cont; e.btAddr = BtAddrIn(filt);
            int from = e.btAddr ? 1 : 0;
            if (!e.btAddr) { auto bi = g_btInfo.find(cont); if (bi != g_btInfo.end() && bi->second.addr) { e.btAddr = bi->second.addr; from = 2; } }   // the driver's id doesn't carry it: the device's own node does
            static std::set<std::wstring> told;   // once per output per run
            if (told.insert(e.id).second) KLog(L"AUDIO", L"Bluetooth output %s: plays through %s; address %s", e.name.c_str(), MaskAddr(filt).c_str(), from == 1 ? L"from the driver" : from == 2 ? L"from the device" : L"not found");
        }
        dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void**)&e.vol);
        e.isDefault = (e.id == defId);
        if (e.vol) { e.vol->GetMasterVolumeLevelScalar(&e.level); e.vol->GetMute(&e.mute); if (g_volCb) e.vol->RegisterControlChangeNotify(g_volCb); }
        v.push_back(e);
        dev->Release();
    }
    c->Release();
    if (flow == eRender) LoadBtOthers();
}

// ---------------------------------------------------------------- Bluetooth: Connect and Disconnect
// Paired earbuds or a speaker that aren't connected keep their sound outputs in Windows, "unplugged". Those outputs hang on the
// Bluetooth audio driver's filter, which takes two requests: reconnect and disconnect (the property set KSPROPSETID_BtAudio; Windows'
// own sound panel sends the first from its Connect button). Knob uses the second for the Disconnect button on a connected
// Bluetooth speaker's row (the list of paired devices to connect was taken out of the panel, 1.44.230), with no driver of its own. Method as in Rusty files' btaudio.rs (MIT); the code here is Knob's own.
struct KsIdent { GUID Set; ULONG Id; ULONG Flags; };
struct IKsControlK : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE KsProperty(KsIdent* p, ULONG pLen, void* data, ULONG dLen, ULONG* ret) = 0;
    virtual HRESULT STDMETHODCALLTYPE KsMethod(KsIdent* p, ULONG pLen, void* data, ULONG dLen, ULONG* ret) = 0;
    virtual HRESULT STDMETHODCALLTYPE KsEvent(KsIdent* p, ULONG pLen, void* data, ULONG dLen, ULONG* ret) = 0;
};
static const IID IID_KsControlK = {0x28f54685, 0x06fd, 0x11d2, {0xb2, 0x7a, 0x00, 0xa0, 0xc9, 0x22, 0x31, 0x96}};
static const GUID KSPROPSETID_BtAudioK = {0x7fa06c40, 0xb8f6, 0x4c7e, {0x85, 0x56, 0xe8, 0xc3, 0x3a, 0x12, 0xe5, 0x4d}};
static std::wstring ContainerKeyOf(IPropertyStore* ps) {
    PROPVARIANT pv; PropVariantInit(&pv); std::wstring key;
    if (SUCCEEDED(ps->GetValue(PK_ContainerId, &pv))) {
        if (pv.vt == VT_CLSID && pv.puuid) key = GuidKey(*pv.puuid);
        else if (pv.vt == VT_LPWSTR && pv.pwszVal) { GUID g; if (SUCCEEDED(CLSIDFromString(pv.pwszVal, &g))) key = GuidKey(g); }
    }
    PropVariantClear(&pv); return key;
}
struct BtJob { std::wstring cont; bool connect; unsigned long long addr = 0; LONG gen = 0; };
// The driver can say yes to "disconnect" and the device stays anyway (seen with the newer "sideband" drivers), so Knob looks, and if
// it's still there drops the Bluetooth link itself (IOCTL_BTH_DISCONNECT_DEVICE, the documented request for exactly that).
struct BthDevInfo { DWORD size; unsigned long long addr; ULONG cod; BOOL connected, remembered, authenticated; SYSTEMTIME seen, used; WCHAR name[248]; };   // BLUETOOTH_DEVICE_INFO
static int BtLink(unsigned long long addr, bool drop) {   // is the device connected to this PC (1, 0, -1 unknown); drop: cut the link
    static HMODULE m = LoadLibraryExW(L"bluetoothapis.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!m || !addr) return -1;
    typedef HANDLE (WINAPI *FindT)(DWORD*, HANDLE*); typedef BOOL (WINAPI *CloseT)(HANDLE); typedef DWORD (WINAPI *InfoT)(HANDLE, BthDevInfo*);
    static FindT find = (FindT)(void*)GetProcAddress(m, "BluetoothFindFirstRadio"); static CloseT fclose_ = (CloseT)(void*)GetProcAddress(m, "BluetoothFindRadioClose"); static InfoT info = (InfoT)(void*)GetProcAddress(m, "BluetoothGetDeviceInfo");
    if (!find || !fclose_ || !info) return -1;
    DWORD prm = sizeof(DWORD); HANDLE radio = nullptr, f = find(&prm, &radio); if (!f) return -1;
    BthDevInfo d = {}; d.size = sizeof(d); d.addr = addr; int r = info(radio, &d) == ERROR_SUCCESS ? (d.connected ? 1 : 0) : -1;
    if (drop && r != 0) { DWORD got = 0; BOOL ok = DeviceIoControl(radio, 0x41000C, &addr, sizeof(addr), nullptr, 0, &got, nullptr); KLog(L"AUDIO", L"  Bluetooth link cut: %s (error %lu)", ok ? L"yes" : L"no", ok ? 0ul : GetLastError()); if (ok) r = 0; }
    CloseHandle(radio); fclose_(f); return r;
}
static DWORD WINAPI BtJobProc(LPVOID p) {   // asks the Bluetooth audio driver; it can take a moment, so never on the panel's thread
    BtJob* j = (BtJob*)p;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    int taken = 0, tried = 0; HRESULT last = S_OK;
    IMMDeviceEnumerator* en = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en)) && en) {
        IMMDeviceCollection* c = nullptr;
        if (SUCCEEDED(en->EnumAudioEndpoints(eAll, DEVICE_STATE_ACTIVE | DEVICE_STATE_UNPLUGGED, &c)) && c) {
            std::set<std::wstring> asked;   // music and calls, speaker and mic: each filter once
            UINT n = 0; c->GetCount(&n);
            for (UINT i = 0; i < n; i++) {
                IMMDevice* dev = nullptr;
                if (FAILED(c->Item(i, &dev)) || !dev) continue;
                std::wstring cont;
                IPropertyStore* ps = nullptr;
                if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &ps)) && ps) { cont = ContainerKeyOf(ps); ps->Release(); }
                std::wstring filter;
                bool mineEnd = cont == j->cont;   // every part of the same device: its music and its calls
                if (mineEnd || j->addr) {
                    IDeviceTopology* t = nullptr;
                    if (SUCCEEDED(dev->Activate(__uuidof(IDeviceTopology), CLSCTX_ALL, nullptr, (void**)&t)) && t) {
                        IConnector* cn = nullptr;
                        if (SUCCEEDED(t->GetConnector(0, &cn)) && cn) { LPWSTR fid = nullptr; if (SUCCEEDED(cn->GetDeviceIdConnectedTo(&fid)) && fid) { filter = fid; CoTaskMemFree(fid); } cn->Release(); }
                        t->Release();
                    }
                }
                dev->Release();
                if (!mineEnd && !(j->addr && BtAddrIn(ToLower(filter)) == j->addr)) continue;   // another device's part
                if (filter.empty() || !asked.insert(ToLower(filter)).second) continue;
                IMMDevice* fd = nullptr; HRESULT h1 = en->GetDevice(filter.c_str(), &fd), h2 = E_FAIL, h3 = E_FAIL;
                if (SUCCEEDED(h1) && fd) {
                    IKsControlK* ks = nullptr;
                    h2 = fd->Activate(IID_KsControlK, CLSCTX_ALL, nullptr, (void**)&ks);
                    if (SUCCEEDED(h2) && ks) {
                        KsIdent req = {KSPROPSETID_BtAudioK, j->connect ? 0u : 1u, 1u /* KSPROPERTY_TYPE_GET */};
                        ULONG ret = 0; tried++;
                        h3 = ks->KsProperty(&req, sizeof(req), nullptr, 0, &ret);
                        if (SUCCEEDED(h3)) taken++; else last = h3;
                        ks->Release();
                    }
                    fd->Release();
                }
                KLog(L"AUDIO", L"  part %s: open 0x%08lx, control 0x%08lx, request 0x%08lx", MaskAddr(filter).c_str(), (unsigned long)h1, (unsigned long)h2, (unsigned long)h3);
            }
            c->Release();
        }
        en->Release();
    }
    KLog(L"AUDIO", L"Bluetooth %s: %d of %d parts took it (last error 0x%08lx)", j->connect ? L"connect" : L"disconnect", taken, tried, (unsigned long)last);
    if (!j->connect) {   // did it really go? give it a moment, then cut the link
        int on = 1; for (int i = 0; i < 6 && on == 1 && g_btJobGen == j->gen; i++) { Sleep(250); on = BtLink(j->addr, false); }
        if (on == 1 && g_btJobGen == j->gen) { if (BtLink(j->addr, true) == 0) taken++; Sleep(700); on = BtLink(j->addr, false); }
        KLog(L"AUDIO", L"after the disconnect: %s", on == 0 ? L"gone" : on == 1 ? L"still connected" : L"can't tell");
    }
    CoUninitialize();
    if (!PostMessageW(g_hwnd, WM_APP_BTDONE, taken > 0 ? 1 : 0, (LPARAM)j)) delete j;
    return 0;
}
static void BudsStop(); static void RmStop();
static void BtRequest(const std::wstring& cont, bool connect) {   // the user clicked Connect or Disconnect
    if (cont.empty()) return;
    auto it = g_btBusy.find(cont);
    if (it != g_btBusy.end() && it->second.state == 0 && it->second.connect == connect && GetTickCount() - it->second.t0 < 20000) return;   // already on it (the opposite is allowed: it takes the first back)
    g_btBusy[cont] = {connect, GetTickCount(), 0, 0};
    if (g_demo) { for (auto& o : g_out) if (o.cont == cont) g_btOff = {cont, o.name, o.icon, 0}; PostMessageW(g_hwnd, WM_APP_BTDONE, 0, (LPARAM)new BtJob{cont, connect}); return; }
    unsigned long long addr = 0; for (auto& o : g_out) if (o.cont == cont && o.btAddr) addr = o.btAddr;
    if (!addr) { auto bi = g_btInfo.find(cont); if (bi != g_btInfo.end()) addr = bi->second.addr; }
    if (!addr && g_btOff.cont == cont) addr = g_btOff.addr;
    if (!connect) {
        for (auto& o : g_out) if (o.cont == cont) { g_btOffNext = {cont, o.name, o.icon, addr}; if (o.id == g_budsOut) BudsStop(); if (o.id == g_rmOut) RmStop(); break; }   // Knob's own channel to it would keep the link up
    }
    HANDLE t = CreateThread(nullptr, 0, BtJobProc, new BtJob{cont, connect, addr, InterlockedIncrement(&g_btJobGen)}, 0, nullptr);
    if (t) CloseHandle(t); else g_btBusy[cont].state = -1;
    SetTimer(g_hwnd, TIMER_BTCONN, 1000, nullptr);
}

// ---------------------------------------------------------------- earbud controls (one module per maker)
// Some earbuds take settings from their maker's phone app over a small Bluetooth channel of their own. Knob speaks that language
// for makers whose earbuds it knows, and only while such earbuds are connected: nothing runs otherwise, and nobody sees controls
// for earbuds they don't have. Each maker is a small module here; new ones are added the same way, one maker at a time.
//
// Nothing / CMF (CMF Buds Pro 2, Nothing Ear): RFCOMM channel 15; frames 0x55 0x60 0x01, command (2 bytes, little-endian),
// payload length, 0x00, an operation number, the payload, then a CRC-16. Questions are 0xC0xx, answers the same with the top bit
// clear (0x40xx), settings 0xF0xx, news the earbuds send by themselves 0xE0xx. The code is Knob's own, written from the protocol as
// other projects document it (D1verlin/cmfbuds, radiance-project/ear-web, maniacx/BudsLink, SoaOaoS/something-x).
struct BudsDev { std::wstring name; BYTE mac[6]; bool on, self; };   // a phone or PC the earbuds know (two devices at once)
struct BudsState {   // -1: the earbuds haven't said (or can't): the window leaves that control out
    int anc = -1, ancLevel = 1; int bl = -1, br = -1, bc = -1; bool cl = false, cr = false, cc = false;   // anc: 0 noise cancelling, 1 transparent, 2 off
    int eq = -1; float ceq[3] = {0, 0, 0}; std::vector<BYTE> ceqRaw;   // sound preset; the custom one's bass, mid, treble, and the curve as the earbuds sent it
    int bass = -1, bassLv = 3, spatial = -1, lag = -1, inEar = -1, dual = -1, codec = -1;
    std::vector<BudsDev> devs; int devAsks = 0;
    std::map<int, int> ges;   // (part << 16 | button << 8 | gesture) -> what it does
    std::wstring fw; int fitL = -1, fitR = -1; DWORD fitT = 0; bool ringL = false, ringR = false;
};
static BudsState g_buds;
static bool g_budsLive = false, g_budsRunning = false;   // live: talking to them now; running: the thread is there (connecting or talking)
static unsigned long long g_budsAddr = 0;
static volatile LONG g_budsGen = 0;
static SOCKET g_budsSock = INVALID_SOCKET;
static CRITICAL_SECTION g_budsCs; static bool g_budsCsInit = false;
static BYTE g_budsOp = 1;
static bool BudsNothing(const Endpoint& o) {   // Nothing and CMF earbuds, by the names they give themselves
    std::wstring n = ToLower(o.name + L" | " + o.detail + L" | " + o.rawName + L" | " + o.rawIface);
    return n.find(L"cmf buds") != std::wstring::npos || n.find(L"nothing ear") != std::wstring::npos || n.find(L"ear stick") != std::wstring::npos ||
           n.rfind(L"ear (", 0) == 0 || n.find(L"| ear (") != std::wstring::npos;
}
static bool BudsSend(WORD cmd, const BYTE* pay, int len) {   // one command to the earbuds, from any thread
    BYTE f[96]; if (len > 72) return false;
    int n = 0; f[n++] = 0x55; f[n++] = 0x60; f[n++] = 0x01; f[n++] = (BYTE)(cmd & 0xFF); f[n++] = (BYTE)(cmd >> 8); f[n++] = (BYTE)len; f[n++] = 0x00;
    if (!g_budsCsInit) return false;
    EnterCriticalSection(&g_budsCs);
    f[n++] = g_budsOp; g_budsOp = g_budsOp >= 250 ? 1 : g_budsOp + 1;
    for (int i = 0; i < len; i++) f[n++] = pay[i];
    WORD crc = 0xFFFF; for (int i = 0; i < n; i++) { crc ^= f[i]; for (int b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1; }
    f[n++] = (BYTE)(crc & 0xFF); f[n++] = (BYTE)(crc >> 8);
    bool ok = g_budsSock != INVALID_SOCKET && send(g_budsSock, (const char*)f, n, 0) == n;
    LeaveCriticalSection(&g_budsCs);
    return ok;
}
// Commands go out one at a time with a short gap (the earbuds lose some when they come all at once). A setting is followed by its
// question a moment later, so what Knob shows is what the earbuds really did.
struct BudsCmd { WORD cmd; std::vector<BYTE> pay; DWORD due; };
static std::vector<BudsCmd> g_budsQ;
static void BudsPut(WORD cmd, std::vector<BYTE> pay = {}, DWORD after = 0) {
    if ((cmd & 0xF000) == 0xC000) for (size_t i = 0; i < g_budsQ.size(); i++) if (g_budsQ[i].cmd == cmd) { g_budsQ.erase(g_budsQ.begin() + i); break; }   // the same question once
    g_budsQ.push_back({cmd, std::move(pay), GetTickCount() + after});
    SetTimer(g_hwnd, TIMER_BUDSQ, 50, nullptr);
}
static bool RmPump(DWORD now);
static void BudsPump() {
    DWORD now = GetTickCount();
    for (size_t i = 0; i < g_budsQ.size(); i++) if ((int)(now - g_budsQ[i].due) >= 0) { BudsCmd c = g_budsQ[i]; g_budsQ.erase(g_budsQ.begin() + i); BudsSend(c.cmd, c.pay.data(), (int)c.pay.size()); break; }
    bool more = RmPump(now);
    if (g_budsQ.empty() && !more) KillTimer(g_hwnd, TIMER_BUDSQ);
}
static void BudsAskAll() {   // everything the earbuds window shows
    for (WORD c : {0xC007, 0xC01E, 0xC050, 0xC044, 0xC04E, 0xC04F, 0xC041, 0xC00E, 0xC027, 0xC029, 0xC018, 0xC042}) BudsPut(c, c == 0xC01E ? std::vector<BYTE>{3} : std::vector<BYTE>{});
    g_buds.devs.clear(); g_buds.devAsks = 1; BudsPut(0xC028, {0});
}
static void BudsWinRefresh(bool gone = false);
static void BudsTake(WORD cmd, const std::vector<BYTE>& p) {   // an answer or news from the earbuds, on the panel's thread
    BudsState& b = g_buds; int n = (int)p.size(); if (!n) return;
    switch (cmd) {
    case 0x4007: case 0xE001:   // battery: a count, then (part, level) pairs; the top bit means charging
        for (int i = 0; i < p[0] && 2 + i * 2 < n; i++) {
            BYTE id = p[1 + i * 2], raw = p[2 + i * 2]; int lv = std::min(100, raw & 0x7F); bool ch = (raw & 0x80) != 0;
            if (id == 2) { b.bl = lv; b.cl = ch; } else if (id == 3) { b.br = lv; b.cr = ch; } else if (id == 4) { b.bc = lv; b.cc = ch; }
        }
        break;
    case 0x401E: case 0xE003:   // noise control, in threes: 1 = the mode (1-4 cancelling at that strength, 5 off, 7 transparent), 2 = the strength kept for later
        for (int i = 0; i + 1 < n; i += 3) {
            int v = p[i + 1];
            if (p[i] == 1) { if (v >= 1 && v <= 4) { b.anc = 0; b.ancLevel = v; } else if (v == 7 || v == 0xFE) b.anc = 1; else if (v == 0 || v == 5) b.anc = 2; }
            else if (p[i] == 2 && v >= 1 && v <= 4) b.ancLevel = v;
        }
        break;
    case 0x4050: if (p[0] <= 6) b.eq = p[0]; break;
    case 0x4044:   // (an answer of another shape is only noted)
        if (n < 45 || p[0] != 3) { KLog(L"AUDIO", L"earbuds: custom curve of %d bytes, first %d", n, p[0]); break; }
        // the custom preset: a count, a pre-gain, then three bands of 13 bytes (number, gain, frequency, width): mid, treble, bass
        if (n >= 45 && p[0] == 3) { b.ceqRaw = p; static const int at[3] = {32, 6, 19}; for (int i = 0; i < 3; i++) { float f; memcpy(&f, p.data() + at[i], 4); b.ceq[i] = f >= -6.f && f <= 6.f ? f : 0.f; } }
        break;
    case 0x404E: if (n >= 2) { b.bass = p[0] == 1; if (p[1] >= 2) b.bassLv = std::max(1, std::min(5, p[1] / 2)); } break;
    case 0x404F: b.spatial = p[0] != 0; break;
    case 0x4041: b.lag = p[0] == 1; break;
    case 0x400E: if (n >= 3) b.inEar = p[2] == 1; break;
    case 0x4027: case 0xE006: b.dual = p[0] == 1; break;
    case 0x4029: b.codec = p[0]; break;
    case 0x4028: {   // the devices they know, a page at a time
        int at = 3; bool more = false;
        for (int c = n >= 3 ? p[2] : 0; c > 0 && at + 8 <= n; c--) {
            BudsDev d; d.self = (p[at] & 0xF0) != 0; d.on = (p[at] & 0x0F) != 0; memcpy(d.mac, &p[at + 1], 6);
            int nl = std::min<int>(p[at + 7] & 0x7F, n - at - 8); char u[130] = {}; memcpy(u, p.data() + at + 8, std::min(nl, 128)); wchar_t w[130] = {}; MultiByteToWideChar(CP_UTF8, 0, u, -1, w, 129); d.name = w;
            at += 8 + nl;
            auto it = std::find_if(b.devs.begin(), b.devs.end(), [&](const BudsDev& x) { return !memcmp(x.mac, d.mac, 6); });
            if (it != b.devs.end()) *it = d; else { b.devs.push_back(d); more = true; }
        }
        if (more && b.devAsks < 8) { b.devAsks++; BudsPut(0xC028, {(BYTE)b.devs.size()}); }
        break;
    }
    case 0xE00E: b.devs.clear(); b.devAsks = 1; BudsPut(0xC028, {0}, 300); break;
    case 0x4018: for (int i = 0; i < p[0] && 4 + i * 4 < n; i++) b.ges[p[1 + i * 4] << 16 | p[2 + i * 4] << 8 | p[3 + i * 4]] = p[4 + i * 4]; break;
    case 0x4042: { b.fw.clear(); for (BYTE c : p) if (c >= 32 && c < 127) b.fw += (wchar_t)c; break; }
    case 0xE00D: if (n >= 2) { b.fitL = p[0]; b.fitR = p[1]; b.fitT = 0; } break;
    default: return;
    }
    BudsWinRefresh();
}
struct BudsMsg { int what = 0; WORD cmd = 0; std::vector<BYTE> pay; };   // what: 1 an answer, 4 connected, 8 gone
static DWORD WINAPI BudsProc(LPVOID p) {   // the talk with one pair of earbuds: connect, ask, then listen until they go
    struct Job { LONG gen; unsigned long long addr; }; Job jb = *(Job*)p; delete (Job*)p;
    LONG gen = jb.gen; unsigned long long addr = jb.addr;
    auto post = [&](BudsMsg* m) { if (!PostMessageW(g_hwnd, WM_APP_BUDS, (WPARAM)gen, (LPARAM)m)) delete m; };
    WSADATA wd; if (WSAStartup(MAKEWORD(2, 2), &wd) != 0) { post(new BudsMsg{8}); return 0; }
    SOCKET s = INVALID_SOCKET;
    for (int tries = 0; tries < 4 && g_budsGen == gen; tries++) {   // just connected earbuds can take a few seconds to answer
        if (tries) for (int k = 0; k < 30 && g_budsGen == gen; k++) Sleep(100);
        s = socket(AF_BTH, SOCK_STREAM, BTHPROTO_RFCOMM);
        if (s == INVALID_SOCKET) continue;
        SOCKADDR_BTH a = {}; a.addressFamily = AF_BTH; a.btAddr = addr; a.port = 15;
        u_long nb = 1; ioctlsocket(s, FIONBIO, &nb);
        bool ok = connect(s, (sockaddr*)&a, sizeof(a)) == 0;
        if (!ok && WSAGetLastError() == WSAEWOULDBLOCK) {
            fd_set wf, ef; FD_ZERO(&wf); FD_ZERO(&ef); FD_SET(s, &wf); FD_SET(s, &ef);
            timeval tv = {6, 0};
            if (select(0, nullptr, &wf, &ef, &tv) > 0 && FD_ISSET(s, &wf)) { int e = 0; int l = sizeof(e); ok = getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&e, &l) == 0 && e == 0; }
        }
        if (ok) break;
        closesocket(s); s = INVALID_SOCKET;
    }
    bool mine = false;
    if (s != INVALID_SOCKET) {
        u_long nb = 0; ioctlsocket(s, FIONBIO, &nb);
        EnterCriticalSection(&g_budsCs);
        if (g_budsGen == gen) { g_budsSock = s; mine = true; }
        LeaveCriticalSection(&g_budsCs);
    }
    KLog(L"AUDIO", L"earbuds %s", mine ? L"answered" : L"didn't answer (not a model Knob knows, or busy)");
    if (mine) {
        DWORD to = 2000; setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&to, sizeof(to));   // a setting never holds up the panel for long
        post(new BudsMsg{4});
        std::vector<BYTE> buf; char tmp[512];
        for (;;) {
            int n = recv(s, tmp, sizeof(tmp), 0);
            if (n <= 0) break;
            buf.insert(buf.end(), tmp, tmp + n);
            while (buf.size() >= 10) {
                if (buf[0] != 0x55) { buf.erase(buf.begin()); continue; }
                size_t len = buf[5], fl = 8 + len + (buf[1] & 0x20 ? 2 : 0);   // that bit: a checksum follows
                if (buf.size() < fl) break;
                WORD cmd = (WORD)(buf[3] | (buf[4] << 8));
                if ((cmd >> 12) == 4 || (cmd >> 12) == 0xE) { BudsMsg* m = new BudsMsg{1, cmd}; m->pay.assign(buf.begin() + 8, buf.begin() + 8 + len); post(m); }   // not the plain "got it" (0x70xx)
                buf.erase(buf.begin(), buf.begin() + fl);
            }
        }
        EnterCriticalSection(&g_budsCs);
        if (g_budsSock == s) g_budsSock = INVALID_SOCKET;
        LeaveCriticalSection(&g_budsCs);
    }
    if (s != INVALID_SOCKET) closesocket(s);
    post(new BudsMsg{8});
    WSACleanup();
    return 0;
}
static void BudsStop() {
    if (!g_budsCsInit) return;
    EnterCriticalSection(&g_budsCs);
    InterlockedIncrement(&g_budsGen);
    if (g_budsSock != INVALID_SOCKET) shutdown(g_budsSock, SD_BOTH);   // its thread wakes, closes and ends
    g_budsSock = INVALID_SOCKET;
    LeaveCriticalSection(&g_budsCs);
    g_budsLive = g_budsRunning = false; g_budsAddr = 0; g_budsOut.clear(); g_buds = BudsState(); g_budsQ.clear();
    BudsWinRefresh(true);
}
static void BudsDemo();
static bool BtLeaving(const std::wstring& cont) { auto it = g_btBusy.find(cont); return it != g_btBusy.end() && !it->second.connect && it->second.state == 0; }   // being disconnected: don't open a channel to it again
static void RmSync();
static void BudsSync() {   // after the speakers were read: talk to known earbuds while they're connected, and only then
    if (g_demo) { if (!g_budsLive) BudsDemo(); return; }
    RmSync();
    const Endpoint* pick = nullptr;
    for (auto& o : g_out) if (o.bt && o.btAddr && BudsNothing(o) && !BtLeaving(o.cont) && (!pick || o.isDefault)) pick = &o;
    if (!pick) {
        static bool toldNo = false;
        for (auto& o : g_out) if (o.bt && BudsNothing(o) && !o.btAddr && !toldNo) { toldNo = true; KLog(L"AUDIO", L"earbuds %s: no Bluetooth address found, so their controls can't start", o.name.c_str()); }
        if (g_budsRunning || g_budsAddr) BudsStop();
        return;
    }
    if (pick->btAddr == g_budsAddr && g_budsRunning) { g_budsOut = pick->id; return; }
    BudsStop();
    if (!g_budsCsInit) { InitializeCriticalSection(&g_budsCs); g_budsCsInit = true; }
    g_budsAddr = pick->btAddr; g_budsOut = pick->id; g_budsRunning = true;
    KLog(L"AUDIO", L"earbuds %s: asking for their controls", pick->name.c_str());
    struct Job { LONG gen; unsigned long long addr; };
    Job* jb = new Job{g_budsGen, g_budsAddr};
    HANDLE t = CreateThread(nullptr, 0, BudsProc, jb, 0, nullptr);
    if (t) CloseHandle(t); else { delete jb; g_budsRunning = false; }
}
static void BudsSetAnc(int mode, int level = 0) {   // 0 noise cancelling, 1 transparent, 2 off
    if (level) g_buds.ancLevel = level;
    g_buds.anc = mode;
    BudsPut(0xF00F, {1, (BYTE)(mode == 0 ? std::max(1, std::min(4, g_buds.ancLevel)) : mode == 1 ? 7 : 5), 0}); BudsPut(0xC01E, {3}, 500);
}
static void BudsSetEq(int k) { g_buds.eq = k; BudsPut(0xF01D, {(BYTE)k, 0}); BudsPut(0xC050, {}, 500); if (k == 6) BudsPut(0xC044, {}, 200); }
static void BudsFlatCurve() {   // the Buds Pro 2 don't always send their curve: start from the flat one, with their own three bands (980 Hz, 3.5 kHz, 140 Hz)
    if (!g_buds.ceqRaw.empty()) return;
    std::vector<BYTE> c(53, 0); c[0] = 3; static const BYTE id[3] = {1, 2, 0}; static const float fr[3] = {980, 3500, 140}, q[3] = {0.66f, 1.f, 0.8f};
    for (int i = 0; i < 3; i++) { int o = 5 + i * 13; c[o] = id[i]; memcpy(&c[o + 5], &fr[i], 4); memcpy(&c[o + 9], &q[i], 4); }
    g_buds.ceqRaw = c;
}
static void BudsSetCustom() {   // the three gains into the curve the earbuds sent; the rest of it stays theirs
    std::vector<BYTE> c = g_buds.ceqRaw; if (c.size() < 45 || c.size() > 72) return;
    float* q = g_buds.ceq; static const int at[3] = {32, 6, 19};
    float top = std::max(0.f, std::max(q[0], std::max(q[1], q[2]))), pre = -top;   // as much down overall as the highest band goes up, so it doesn't distort
    memcpy(&c[1], &pre, 4); for (int i = 0; i < 3; i++) memcpy(&c[at[i]], &q[i], 4);
    g_buds.ceqRaw = c; BudsPut(0xF041, c); BudsPut(0xC044, {}, 500);
}
static void BudsSetBass(bool on, int lv) { g_buds.bass = on; g_buds.bassLv = lv; BudsPut(0xF051, {(BYTE)on, (BYTE)(lv * 2)}); BudsPut(0xC04E, {}, 500); }
static void BudsSetGes(int key, int act) { g_buds.ges[key] = act; BudsPut(0xF003, {1, (BYTE)(key >> 16), (BYTE)(key >> 8), (BYTE)key, (BYTE)act}); BudsPut(0xC018, {}, 500); }
static void BudsRing(bool left, bool on) { (left ? g_buds.ringL : g_buds.ringR) = on; BudsPut(0xF002, {(BYTE)(left ? 2 : 3), (BYTE)on}); }
static bool BudsLiveFor(int i) { return g_budsLive && i >= 0 && i < (int)g_out.size() && g_out[i].id == g_budsOut; }
// ---------------------------------------------------------------- realme speakers (Brick, Cobble, Pocket)
// They take settings from the realme Link app over a serial Bluetooth service of their own. Messages: 0xAA, the length, two zeros, a
// command (2 bytes, little-endian), a number that comes back with the answer, the payload's length (2 bytes), the payload. Questions are
// 0x01xx, settings 0x04xx, answers the same with the top bit set, news 0x02xx / 0x05xx. The first answer says what the speaker can do,
// and Knob asks for and shows nothing else. The code is Knob's own, from the protocol as spizganed/QuickBuds documents it.
struct RmState { int batt = -1, eq = -1, lag = -1; bool chg = false; };   // -1: it hasn't said
static RmState g_rm; static bool g_rmLive = false, g_rmRunning = false; static unsigned long long g_rmAddr = 0, g_rmNo = 0;   // g_rmNo: this one didn't answer; not asked again until it has been away
static volatile LONG g_rmGen = 0; static SOCKET g_rmSock = INVALID_SOCKET; static BYTE g_rmSeq = 1; static int g_rmTold = 0;
static std::vector<BudsCmd> g_rmQ; static DWORD g_rmLast = 0;
static void RmPut(WORD cmd, std::vector<BYTE> pay = {}, DWORD after = 0) {   // 200 ms between messages, like the phone app
    DWORD now = GetTickCount(), due = g_rmQ.empty() && (int)(now - g_rmLast) > 200 ? now : std::max(now, g_rmLast + 200);
    g_rmLast = due + after; g_rmQ.push_back({cmd, std::move(pay), g_rmLast}); SetTimer(g_hwnd, TIMER_BUDSQ, 50, nullptr);
}
static bool RmPump(DWORD now) {
    if (!g_rmQ.empty() && (int)(now - g_rmQ[0].due) >= 0) {
        BudsCmd c = g_rmQ[0]; g_rmQ.erase(g_rmQ.begin()); int n = (int)c.pay.size(); BYTE f[64] = {0xAA, (BYTE)(7 + n), 0, 0, (BYTE)c.cmd, (BYTE)(c.cmd >> 8), g_rmSeq, (BYTE)n, 0};
        g_rmSeq = g_rmSeq >= 0xBF ? 1 : g_rmSeq + 1; if (n < 50) { for (int i = 0; i < n; i++) f[9 + i] = c.pay[i]; if (g_budsCsInit) { EnterCriticalSection(&g_budsCs); if (g_rmSock != INVALID_SOCKET) send(g_rmSock, (const char*)f, 9 + n, 0); LeaveCriticalSection(&g_budsCs); } }
    }
    return !g_rmQ.empty();
}
static void RmTake(WORD cmd, const std::vector<BYTE>& p) {   // an answer or news from the speaker, on the panel's thread
    int n = (int)p.size(); if (!n) return;
    if (g_rmTold < 40) { g_rmTold++; std::wstring t; for (int i = 0; i < n && i < 24; i++) { wchar_t x[4]; swprintf(x, 4, L"%02X ", p[i]); t += x; } KLog(L"AUDIO", L"realme speaker: %04X %s", cmd, t.c_str()); }   // the first ones, to check the protocol against a real speaker
    auto batt = [&](int at) { int best = -1; for (int i = 0; i < p[at] && at + 2 + i * 2 < n; i++) { BYTE r = p[at + 2 + i * 2]; int lv = r & 0x7F; if (lv > 0 && lv <= 100 && lv > best) { best = lv; g_rm.chg = (r & 0x80) != 0; } } if (best > 0) g_rm.batt = best; };
    switch (cmd) {
    case 0x8100: {
        if (g_rmLive) break;
        g_rmLive = true; auto can = [&](int bit) { int i = 1 + bit / 8; return i < n && (p[i] >> (bit % 8) & 1); };
        RmPut(0x0201, {1}); RmPut(0x0201, {5}); RmPut(0x0106);   // news about the battery and low lag, then the battery now
        if (can(7)) RmPut(0x010D, {3, 5, 6, 7});
        if (can(10)) RmPut(0x010F);
        RmPut(0x0105); break;
    }
    case 0x8106: if (n >= 2 && !p[0]) batt(1); break;
    case 0x810D: if (!p[0] && n >= 2) for (int i = 0; i < p[1] && 3 + i * 2 < n; i++) if (p[2 + i * 2] == 6) g_rm.lag = p[3 + i * 2] == 1; break;
    case 0x810F: if (!p[0] && n >= 2) g_rm.eq = p[1]; break;
    case 0x0504: g_rm.eq = p[0]; break;
    case 0x0204: if (p[0] == 1 && n >= 2) batt(1); else if (p[0] == 5 && n >= 2) g_rm.lag = p[n - 1] == 1; break;
    default: return;
    }
    BudsWinRefresh();
}
static void RmSetEq(int k) { g_rm.eq = k; RmPut(0x0406, {(BYTE)k}); RmPut(0x010F, {}, 400); }   // each setting is followed by its question: the window shows what the speaker really did
static void RmSetLag(bool on) { g_rm.lag = on; RmPut(0x0403, {6, (BYTE)on}); RmPut(0x010D, {2, 5, 6}, 1200); }
static DWORD WINAPI RmProc(LPVOID pv) {   // the talk with one speaker: connect, then listen until it goes
    struct Job { LONG gen; unsigned long long addr; }; Job jb = *(Job*)pv; delete (Job*)pv; LONG gen = jb.gen;
    auto post = [&](BudsMsg* m) { if (!PostMessageW(g_hwnd, WM_APP_RM, (WPARAM)gen, (LPARAM)m)) delete m; };
    WSADATA wd; if (WSAStartup(MAKEWORD(2, 2), &wd) != 0) { post(new BudsMsg{8}); return 0; }
    SOCKET s = INVALID_SOCKET; int err = 0;
    for (int k = 0; k < 4 && s == INVALID_SOCKET && g_rmGen == gen; k++) {
        for (int w = 0; w < (k ? 20 : 8) && g_rmGen == gen; w++) Sleep(100);
        s = socket(AF_BTH, SOCK_STREAM, BTHPROTO_RFCOMM); if (s == INVALID_SOCKET) continue;
        SOCKADDR_BTH a = {}; a.addressFamily = AF_BTH; a.btAddr = jb.addr;
        a.serviceClassId = {k == 3 ? 0x00001107u : 0x0000079Au, 0xD102, 0x11E1, {0x9B, 0x23, 0x00, 0x02, 0x5B, 0x00, 0xA5, 0xA5}};   // Windows looks the channel up
        if (connect(s, (sockaddr*)&a, sizeof(a)) != 0) { err = WSAGetLastError(); closesocket(s); s = INVALID_SOCKET; }
    }
    bool mine = false;
    if (s != INVALID_SOCKET) { EnterCriticalSection(&g_budsCs); if (g_rmGen == gen) { g_rmSock = s; mine = true; } LeaveCriticalSection(&g_budsCs); }
    KLog(L"AUDIO", mine ? L"realme speaker: connected to its controls" : L"realme speaker: no controls (error %d)", err);
    if (mine) {
        DWORD to = 2000; setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&to, sizeof(to));
        post(new BudsMsg{4}); std::vector<BYTE> b; char tmp[512];
        for (;;) {
            int n = recv(s, tmp, sizeof(tmp), 0); if (n <= 0) break;
            b.insert(b.end(), tmp, tmp + n);
            while (b.size() >= 2) {
                if (b[0] != 0xAA) { b.erase(b.begin()); continue; }
                size_t h = 2, len = b[1] & 0x7F; if (b[1] & 0x80) { if (b.size() < 3) break; len |= (size_t)(b[2] & 0x7F) << 7; h = 3; }
                if (len < 2 || len > 4096) { b.erase(b.begin()); continue; }
                if (b.size() < h + len) break;
                if (len >= 7 && !(b[h] & 7)) { size_t pl = std::min<size_t>(b[h + 5] | b[h + 6] << 8, len - 7); BudsMsg* m = new BudsMsg{1, (WORD)(b[h + 2] | b[h + 3] << 8)}; if (m->cmd == 0x8100) pl = len - 7; m->pay.assign(b.begin() + h + 7, b.begin() + h + 7 + pl); post(m); }   // whole messages; nothing Knob asks for comes in pieces
                b.erase(b.begin(), b.begin() + h + len);
            }
        }
        EnterCriticalSection(&g_budsCs); if (g_rmSock == s) g_rmSock = INVALID_SOCKET; LeaveCriticalSection(&g_budsCs);
    }
    if (s != INVALID_SOCKET) closesocket(s);
    post(new BudsMsg{8}); WSACleanup(); return 0;
}
static void RmStop() {
    if (!g_budsCsInit) return;
    EnterCriticalSection(&g_budsCs); InterlockedIncrement(&g_rmGen); if (g_rmSock != INVALID_SOCKET) shutdown(g_rmSock, SD_BOTH); g_rmSock = INVALID_SOCKET; LeaveCriticalSection(&g_budsCs);
    g_rmLive = g_rmRunning = false; g_rmAddr = 0; g_rmOut.clear(); g_rm = RmState(); g_rmQ.clear(); BudsWinRefresh(true);
}
static void RmSync() {   // like BudsSync: only while such a speaker is connected
    const Endpoint* pick = nullptr;
    for (auto& o : g_out) { if (!o.bt || !o.btAddr || BtLeaving(o.cont)) continue; std::wstring n = ToLower(o.name + L" " + o.rawName + L" " + o.rawIface); if (n.find(L"realme") != std::wstring::npos && n.find(L"speaker") != std::wstring::npos && (!pick || o.isDefault)) pick = &o; }
    if (!pick) { g_rmNo = 0; if (g_rmRunning || g_rmAddr) RmStop(); return; }
    if (pick->btAddr == g_rmNo) return;
    if (pick->btAddr == g_rmAddr && g_rmRunning) { g_rmOut = pick->id; return; }
    RmStop();
    if (!g_budsCsInit) { InitializeCriticalSection(&g_budsCs); g_budsCsInit = true; }
    g_rmAddr = pick->btAddr; g_rmOut = pick->id; g_rmRunning = true; g_rmTold = 0;
    struct Job { LONG gen; unsigned long long addr; }; Job* jb = new Job{g_rmGen, g_rmAddr};
    HANDLE t = CreateThread(nullptr, 0, RmProc, jb, 0, nullptr); if (t) CloseHandle(t); else { delete jb; g_rmRunning = false; }
}
static int CtlFor(int i) { return BudsLiveFor(i) ? 1 : g_rmLive && i >= 0 && i < (int)g_out.size() && g_out[i].id == g_rmOut ? 2 : 0; }   // a device Knob has controls for: 1 the earbuds, 2 the realme speaker
static void BudsDemo() {   // the demo's earbuds, for looking at the window
    g_rmLive = true; g_rmOut = L"demo-out-2"; g_rm.batt = 65; g_rm.eq = 1; g_rm.lag = 0;
    BudsState& b = g_buds; g_budsLive = true; g_budsOut = L"demo-out-3"; b.anc = 0; b.ancLevel = 4; b.bl = 100; b.br = 85; b.cr = true; b.eq = 6; b.ceq[0] = 3; b.ceq[1] = -1; b.ceq[2] = 2; b.ceqRaw.assign(53, 0); b.ceqRaw[0] = 3; b.bass = 1; b.bassLv = 3;
    b.spatial = 0; b.lag = 0; b.inEar = 1; b.dual = 1; b.codec = 0; b.fw = L"1.0.1.72"; b.devs = {{L"OnePlus 11R 5G", {1}, true, false}, {L"ROG Zephyrus G14", {2}, true, true}};
    for (int d : {2, 3}) { b.ges[d << 16 | 0x102] = 9; b.ges[d << 16 | 0x103] = 8; b.ges[d << 16 | 0x107] = 22; b.ges[d << 16 | 0x109] = 1; }
    for (int t : {1, 2, 3, 7, 9, 10}) b.ges[4 << 16 | 0x100 | t] = t == 10 ? 23 : 1;
}
static void OpenBudsWin(int dev = 0);
static void BudsWinClose();
static int BudsWinOpen();   // 0 closed, 1 the earbuds' window, 2 the realme speaker's
static int BtKind(const BtInfo& b) {   // mouse, keyboard, controller or phone: by its class of device, else by its name
    unsigned major = (b.cod >> 8) & 0x1F, minor = (b.cod >> 2) & 0x3F;
    if (major == 4) return -1;   // sound: it's among the speakers (or the faded ones) already
    if (major == 5) { if ((minor & 0xF) == 1 || (minor & 0xF) == 2) return DI_GAMEPAD; if ((minor >> 4) == 2) return DI_MOUSE; if ((minor >> 4) & 1) return DI_KEYBOARD; }
    if (major == 2) return DI_PHONE;
    std::wstring n = ToLower(b.name);
    for (auto w : {L"controller", L"gamepad", L"xbox", L"dualsense", L"dualshock", L"joy-con", L"8bitdo"}) if (n.find(w) != std::wstring::npos) return DI_GAMEPAD;
    for (auto w : {L"mouse", L"mx master", L"mx anywhere", L"trackball", L"trackpad"}) if (n.find(w) != std::wstring::npos) return DI_MOUSE;
    for (auto w : {L"keyboard", L"keys", L"mx key"}) if (n.find(w) != std::wstring::npos) return DI_KEYBOARD;
    for (auto w : {L"phone", L"pixel", L"galaxy", L"oneplus", L"redmi", L"xiaomi", L"realme", L"iqoo", L"vivo", L"oppo", L"moto"}) if (n.find(w) != std::wstring::npos) return DI_PHONE;
    for (auto w : {L"buds", L"headphone", L"headset", L"speaker", L"airpods", L"earbuds", L"soundbar"}) if (n.find(w) != std::wstring::npos) return -1;
    return DI_BTDEV;
}
static void LoadBtOthers() {   // the connected Bluetooth devices that report a battery and aren't speakers
    g_btOthers.clear();
    for (auto& kv : g_btInfo) {
        const BtInfo& b = kv.second;
        if (!b.connected || b.name.empty()) continue;
        auto bi = g_btBattery.find(kv.first); if (bi == g_btBattery.end()) continue;
        bool sound = false; for (auto& o : g_out) if (o.cont == kv.first) sound = true;
        int kind = BtKind(b);
        if (sound || kind < 0) continue;
        g_btOthers.push_back({kv.first, b.name, kind, bi->second});
    }
    std::sort(g_btOthers.begin(), g_btOthers.end(), [](const BtOther& a, const BtOther& b) { return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0; });
}
static int BtOutIndex(const std::wstring& cont) { for (int i = 0; i < (int)g_out.size(); i++) if (g_out[i].cont == cont) return i; return -1; }

static void RefreshEndpointLevels(std::vector<Endpoint>& v) {
    for (auto& e : v) if (e.vol) { e.vol->GetMasterVolumeLevelScalar(&e.level); e.vol->GetMute(&e.mute); }
}

static void SetDefaultDevice(const std::wstring& id) {
    if (g_demo) { g_demoDefault = id; return; }
    for (auto& o : g_out) if (o.id == id && o.isDefault) return;   // already the main speaker: no switch, so apps aren't disturbed
    IPolicyConfig* pc = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_PolicyConfigClient, nullptr, CLSCTX_ALL, IID_IPolicyConfig, (void**)&pc)) && pc) {
        pc->SetDefaultEndpoint(id.c_str(), eConsole);
        pc->SetDefaultEndpoint(id.c_str(), eMultimedia);
        if (g_callDev.empty()) pc->SetDefaultEndpoint(id.c_str(), eCommunications);   // calls follow, unless a call device is set
        pc->Release();
    }
}
static void SetCallDevice(const std::wstring& id) {   // empty = same as the main output
    g_callDev = id;
    std::wstring target = id;
    if (target.empty()) { for (auto& o : g_out) if (o.isDefault) target = o.id; }
    IPolicyConfig* pc = nullptr;
    if (!target.empty() && SUCCEEDED(CoCreateInstance(CLSID_PolicyConfigClient, nullptr, CLSCTX_ALL, IID_IPolicyConfig, (void**)&pc)) && pc) {
        pc->SetDefaultEndpoint(target.c_str(), eCommunications); pc->Release();
    }
}
// Windows' own audio settings, reached from Knob
static const wchar_t* AUDIO_KEY = L"Software\\Microsoft\\Multimedia\\Audio";
static DWORD AudioRegGet(const wchar_t* name, DWORD def) { DWORD v = def, sz = sizeof(v); RegGetValueW(HKEY_CURRENT_USER, AUDIO_KEY, name, RRF_RT_REG_DWORD, nullptr, &v, &sz); return v; }
static void AudioRegSet(const wchar_t* name, DWORD v) { RegSetKeyValueW(HKEY_CURRENT_USER, AUDIO_KEY, name, REG_DWORD, &v, sizeof(v)); }
static bool MonoOn() { return AudioRegGet(L"AccessibilityMonoMixState", 0) != 0; }
static int Ducking() { return (int)std::min<DWORD>(3, AudioRegGet(L"UserDuckingPreference", 1)); }   // 0 mute, 1 -80%, 2 -50%, 3 nothing

static bool OutSelected(int i) { return g_out[i].isDefault || g_mirror.count(g_out[i].id) > 0; }
static int SelectedOutCount() { int n = 0; for (int i = 0; i < (int)g_out.size(); i++) if (OutSelected(i)) n++; return n; }
static int DefaultOut() { for (int i = 0; i < (int)g_out.size(); i++) if (g_out[i].isDefault) return i; return -1; }

// ---------------------------------------------------------------- audio: app sessions
static void FreeApps() {
    for (auto& a : g_apps) { for (auto* v : a.vols) v->Release(); for (auto* m : a.meters) m->Release(); }
    g_apps.clear();
}

// ---- per-app output: the same Windows feature as Settings > Volume mixer > app > Output device.
// Windows offers no public API for it; this uses the one Windows itself and EarTrumpet use.
typedef HRESULT (WINAPI* PFN_RoGetActivationFactory)(void* cls, REFIID iid, void** f);
typedef HRESULT (WINAPI* PFN_WindowsCreateString)(PCWSTR s, UINT32 n, void** hs);
typedef HRESULT (WINAPI* PFN_WindowsDeleteString)(void* hs);
typedef PCWSTR (WINAPI* PFN_WindowsGetStringRawBuffer)(void* hs, UINT32* n);
static void* g_apcf = nullptr;   // IAudioPolicyConfigFactory
static PFN_WindowsCreateString pWCS; static PFN_WindowsDeleteString pWDS; static PFN_WindowsGetStringRawBuffer pWGB;
static bool AppRouteReady() {
    static int state = 0;   // 0 not tried, 1 ok, 2 unavailable
    if (state) return state == 1;
    state = 2;
    HMODULE cb = LoadLibraryW(L"combase.dll");
    if (!cb) return false;
    auto pRGAF = (PFN_RoGetActivationFactory)(void*)GetProcAddress(cb, "RoGetActivationFactory");
    pWCS = (PFN_WindowsCreateString)(void*)GetProcAddress(cb, "WindowsCreateString");
    pWDS = (PFN_WindowsDeleteString)(void*)GetProcAddress(cb, "WindowsDeleteString");
    pWGB = (PFN_WindowsGetStringRawBuffer)(void*)GetProcAddress(cb, "WindowsGetStringRawBuffer");
    if (!pRGAF || !pWCS || !pWDS || !pWGB) return false;
    const wchar_t* cls = L"Windows.Media.Internal.AudioPolicyConfig";
    void* hs = nullptr;
    if (FAILED(pWCS(cls, (UINT32)wcslen(cls), &hs))) return false;
    static const GUID iidNew = {0xab3d4648, 0xe242, 0x459f, {0xb0, 0x2f, 0x54, 0x1c, 0x70, 0x30, 0x63, 0x24}};   // Windows 10 21H2 and later
    static const GUID iidOld = {0x2a59116d, 0x6c4f, 0x45e0, {0xa7, 0x4f, 0x70, 0x7e, 0x3f, 0xef, 0x92, 0x58}};
    if (FAILED(pRGAF(hs, iidNew, &g_apcf)) || !g_apcf) { g_apcf = nullptr; pRGAF(hs, iidOld, &g_apcf); }
    pWDS(hs);
    if (!g_apcf) return false;
    state = 1;
    return true;
}
typedef HRESULT (STDMETHODCALLTYPE* PFN_SetPersisted)(void* self, UINT pid, EDataFlow flow, ERole role, void* devId);
typedef HRESULT (STDMETHODCALLTYPE* PFN_GetPersisted)(void* self, UINT pid, EDataFlow flow, ERole role, void** devId);
typedef HRESULT (STDMETHODCALLTYPE* PFN_ClearAll)(void* self);
static void** ApcfVtbl() { return *(void***)g_apcf; }
static std::wstring AppOutputGet(DWORD pid) {   // endpoint id the app is pinned to, or empty
    if (!AppRouteReady()) return L"";
    std::wstring r;
    for (ERole role : {eMultimedia, eConsole}) {
        void* hs = nullptr;
        if (SUCCEEDED(((PFN_GetPersisted)ApcfVtbl()[26])(g_apcf, pid, eRender, role, &hs)) && hs) {
            UINT32 n = 0; PCWSTR b = pWGB(hs, &n);
            std::wstring full(b ? b : L"", n);
            size_t a = full.find(L"MMDEVAPI#"), z = full.rfind(L"#{");
            if (a != std::wstring::npos && z != std::wstring::npos && z > a + 9) r = full.substr(a + 9, z - a - 9);
            pWDS(hs);
        }
        if (!r.empty()) break;
    }
    return r;
}
static bool AppOutputSet(const AppGroup& a, const std::wstring& endpointId) {   // empty id = follow the main output again
    if (!AppRouteReady() || a.pids.empty()) return false;
    void* hs = nullptr;
    if (!endpointId.empty()) {
        std::wstring full = L"\\\\?\\SWD#MMDEVAPI#" + endpointId + L"#{e6327cad-dcec-4949-ae8a-991e976a79d2}";
        if (FAILED(pWCS(full.c_str(), (UINT32)full.size(), &hs))) return false;
    }
    bool ok = true;
    for (DWORD pid : a.pids)
        for (ERole role : {eConsole, eMultimedia})
            if (FAILED(((PFN_SetPersisted)ApcfVtbl()[25])(g_apcf, pid, eRender, role, hs))) ok = false;
    if (hs) pWDS(hs);
    return ok;
}
static void AppOutputResetAll() { if (AppRouteReady()) ((PFN_ClearAll)ApcfVtbl()[27])(g_apcf); }
// per-app extra speakers: live only (never saved), gone when the app or Knob closes
struct AppExtra { DWORD pid = 0; std::wstring primary; std::vector<std::wstring> ids; };
static std::map<std::wstring, AppExtra> g_appExtra;   // app key -> speakers it also plays on
static void RestartAppRouters();
static void RestartMicRouters();
static void RestartRouter();
static void StartAutoSync();
static std::vector<std::wstring> AppRoutes(const AppGroup& a);   // every speaker an app plays on (empty = with everything else)
static void LoadApps(bool all = false) {   // all = include apps Windows marks idle (only for the mute-the-app-in-front shortcut)
    FreeApps();
    if (g_demo) {
        struct D { const wchar_t* n; int lvl; bool sys; } L[] = {{L"Brave", 100, false}, {L"Discord", 72, false}, {L"Spotify", 85, false}, {L"System sounds", 60, true}};
        DWORD pid = 9000;
        for (auto& d : L) { AppGroup a; a.key = d.sys ? L"*system" : ToLower(d.n); a.name = d.n; a.system = d.sys; a.level = d.lvl / 100.f; if (!d.sys) a.pids.push_back(pid++); g_apps.push_back(a); }
        g_apps[1].outId = L"demo-out-1"; g_apps[2].outId = L"demo-out-0";   // Discord on the headphones, Spotify on the laptop and the Brick
        AppExtra x; x.pid = g_apps[2].pids[0]; x.primary = L"demo-out-0"; x.ids = {L"demo-out-2"}; g_appExtra[g_apps[2].key] = x;
        return;
    }
    if (!g_enum) return;
    std::map<std::wstring, size_t> idx;
    DWORD self = GetCurrentProcessId();
    IMMDeviceCollection* c = nullptr;
    if (FAILED(g_enum->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &c))) return;
    std::wstring mainId;   // Windows' mixer shows the apps on the speaker you picked; old sessions left on other speakers stay hidden
    { IMMDevice* dd = nullptr; LPWSTR id = nullptr;
      if (SUCCEEDED(g_enum->GetDefaultAudioEndpoint(eRender, eConsole, &dd)) && dd) { if (SUCCEEDED(dd->GetId(&id)) && id) { mainId = id; CoTaskMemFree(id); } dd->Release(); } }
    UINT n = 0; c->GetCount(&n);
    for (UINT i = 0; i < n; i++) {
        IMMDevice* dev = nullptr;
        if (FAILED(c->Item(i, &dev))) continue;
        bool isMain = false;
        { LPWSTR id = nullptr; if (SUCCEEDED(dev->GetId(&id)) && id) { isMain = mainId == id; CoTaskMemFree(id); } }
        IAudioSessionManager2* mgr = nullptr;
        if (SUCCEEDED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, (void**)&mgr)) && mgr) {
            IAudioSessionEnumerator* se = nullptr;
            if (SUCCEEDED(mgr->GetSessionEnumerator(&se)) && se) {
                int cnt = 0; se->GetCount(&cnt);
                for (int j = 0; j < cnt; j++) {
                    IAudioSessionControl* sc = nullptr;
                    if (FAILED(se->GetSession(j, &sc)) || !sc) continue;
                    IAudioSessionControl2* sc2 = nullptr;
                    AudioSessionState st = AudioSessionStateInactive;
                    sc->GetState(&st);
                    if (st != AudioSessionStateExpired && SUCCEEDED(sc->QueryInterface(__uuidof(IAudioSessionControl2), (void**)&sc2)) && sc2) {
                        DWORD pid = 0; sc2->GetProcessId(&pid);
                        bool sys = sc2->IsSystemSoundsSession() == S_OK;
                        if (pid != self || sys) {
                            std::wstring key, name, path;
                            if (sys) { key = L"*system"; name = L"System sounds"; }
                            else {
                                path = ProcPath(pid);
                                if (!path.empty()) { key = ToLower(path); name = GetProcInfo(path).name; }
                                else {
                                    LPWSTR dn = nullptr;
                                    if (SUCCEEDED(sc2->GetDisplayName(&dn)) && dn) { name = dn; CoTaskMemFree(dn); }
                                    if (name.empty() || name[0] == L'@') name = L"App (PID " + std::to_wstring(pid) + L")";
                                    key = L"pid:" + std::to_wstring(pid);
                                }
                            }
                            ISimpleAudioVolume* sv = nullptr;
                            if (SUCCEEDED(sc->QueryInterface(__uuidof(ISimpleAudioVolume), (void**)&sv)) && sv) {
                                auto it = idx.find(key);
                                if (it == idx.end()) {
                                    AppGroup g; g.key = key; g.name = name; g.path = path; g.system = sys;
                                    sv->GetMasterVolume(&g.level); sv->GetMute(&g.mute);
                                    idx[key] = g_apps.size();
                                    g_apps.push_back(g);
                                    it = idx.find(key);
                                }
                                g_apps[it->second].vols.push_back(sv);
                                if (isMain) g_apps[it->second].onMain = true;
                                if (!sys && std::find(g_apps[it->second].pids.begin(), g_apps[it->second].pids.end(), pid) == g_apps[it->second].pids.end())
                                    g_apps[it->second].pids.push_back(pid);
                                Meter* mi = nullptr;
                                if (SUCCEEDED(sc->QueryInterface(IID_Meter, (void**)&mi)) && mi)
                                    g_apps[it->second].meters.push_back(mi);
                            }
                        }
                        sc2->Release();
                    }
                    sc->Release();
                }
                se->Release();
            }
            mgr->Release();
        }
        dev->Release();
    }
    c->Release();
    // stable alphabetical order (rows never jump while you adjust them); system sounds last
    std::stable_sort(g_apps.begin(), g_apps.end(), [](const AppGroup& a, const AppGroup& b) {
        if (a.system != b.system) return b.system;
        return lstrcmpiW(a.name.c_str(), b.name.c_str()) < 0;
    });
    for (auto& a : g_apps) if (!a.system) for (DWORD pid : a.pids) { a.outId = AppOutputGet(pid); if (!a.outId.empty()) break; }   // where each app is sent (any of its processes)
    bool gone = false;   // copies for apps that have closed stop here
    for (auto it = g_appExtra.begin(); it != g_appExtra.end();) {
        HANDLE ph = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, it->second.pid); DWORD code = 0;
        bool alive = ph && GetExitCodeProcess(ph, &code) && code == STILL_ACTIVE;
        if (ph) CloseHandle(ph);
        if (alive) ++it; else { it = g_appExtra.erase(it); gone = true; }
    }
    if (gone) RestartAppRouters();
    if (all) return;
    // same list as Windows' volume mixer: every app Windows has on the main speaker, playing or paused.
    // Windows' own helper programs (in the Windows folder, like Biometric Enrollment Host) stay hidden. Apps you sent to another speaker stay too.
    static std::wstring winDir; if (winDir.empty()) { wchar_t w[MAX_PATH] = {}; GetWindowsDirectoryW(w, MAX_PATH); winDir = ToLower(std::wstring(w)) + L"\\"; }
    for (size_t i = g_apps.size(); i-- > 0;) {
        AppGroup& a = g_apps[i];
        if (a.system || !a.outId.empty() || g_appExtra.count(a.key)) continue;
        if (a.onMain && a.key.compare(0, winDir.size(), winDir) != 0) continue;
        for (auto* v : a.vols) v->Release();
        for (auto* m : a.meters) m->Release();
        g_apps.erase(g_apps.begin() + i);
    }
}

static bool AppPlaying(const AppGroup& a) {
    if (g_demo) return a.name == L"Brave" || a.name == L"Spotify";
    auto it = g_live.find(a.key);
    return it != g_live.end() && GetTickCount() - it->second.lastActive < 800;
}

static bool UpdatePeaks() {   // returns true if anything is (or just was) playing
    bool any = false;
    DWORD now = GetTickCount();
    for (auto& a : g_apps) {
        float pk = 0;
        for (auto* m : a.meters) { float p = 0; if (SUCCEEDED(m->GetPeakValue(&p))) pk = std::max(pk, p); }
        a.peak = pk;
        AppLive& l = g_live[a.key];
        l.smooth = l.smooth * 0.55f + pk * 0.45f;
        if (pk > 0.002f && !a.mute) l.lastActive = now;
        if (now - l.lastActive < 800) any = true;
    }
    return any;
}

// ---------------------------------------------------------------- audio: mirroring (loopback of default output -> extra outputs)
struct RouterTarget { std::wstring id; int delayMs; };
// Speakers that play a copy (Play together, or an app sent to them) are muted by Knob itself: their copy becomes silence. Windows' own mute
// isn't used for them: on some Bluetooth drivers (MediaTek MT7925) muting one Bluetooth speaker silences every Bluetooth speaker.
static SRWLOCK g_copyMuteLock = SRWLOCK_INIT; static std::set<std::wstring> g_copyMute;
static bool CopyMuted(const std::wstring& id) { AcquireSRWLockShared(&g_copyMuteLock); bool m = g_copyMute.count(id) > 0; ReleaseSRWLockShared(&g_copyMuteLock); return m; }
static void CopyMuteSet(const std::wstring& id, bool m) { AcquireSRWLockExclusive(&g_copyMuteLock); if (m) g_copyMute.insert(id); else g_copyMute.erase(id); ReleaseSRWLockExclusive(&g_copyMuteLock); }
static void CopyMuteClear() { AcquireSRWLockExclusive(&g_copyMuteLock); g_copyMute.clear(); ReleaseSRWLockExclusive(&g_copyMuteLock); }
// What Settings › Sound says under a copy speaker: it keeps cutting out, or it came back after dropping out (written by the copy threads)
static SRWLOCK g_copyWarnLock = SRWLOCK_INIT; static std::map<std::wstring, std::pair<DWORD, DWORD>> g_copyWarn;   // id -> (last cutting out, reconnected)
static void CopyWarnSet(const std::wstring& id, bool reconnected) {
    AcquireSRWLockExclusive(&g_copyWarnLock); auto& w = g_copyWarn[id]; (reconnected ? w.second : w.first) = GetTickCount(); ReleaseSRWLockExclusive(&g_copyWarnLock);
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
}
static std::wstring CopyWarnText(const std::wstring& id) {
    std::wstring t; DWORD now = GetTickCount();
    AcquireSRWLockShared(&g_copyWarnLock);
    auto it = g_copyWarn.find(id);
    if (it != g_copyWarn.end()) {
        if (it->second.first && now - it->second.first < 120000) t = L"Keeps cutting out: try fewer Bluetooth speakers, or Wi-Fi on 5 GHz.";
        else if (it->second.second && now - it->second.second < 600000) t = L"Reconnected: run Auto sync again if it sounds off.";
    }
    ReleaseSRWLockShared(&g_copyWarnLock);
    return t;
}
static void CopyWarnClear() { AcquireSRWLockExclusive(&g_copyWarnLock); g_copyWarn.clear(); ReleaseSRWLockExclusive(&g_copyWarnLock); }
struct RouterCtx { std::wstring src; DWORD pid = 0; std::vector<RouterTarget> targets; volatile LONG stop = 0; HANDLE thread = nullptr;
                   volatile LONG calOnly = -1; bool mic = false; };   // auto sync: -1 normal, -2 all copies silent, k = only target k plays; mic: src is a microphone
static RouterCtx* g_router;

// ---- one app's own sound (Windows 11: "process loopback"), so it can also play on extra speakers
static bool ProcLoopbackOk() {   // Windows 11 / Server 2022 (build 20348) and later
    static int v = -1;
    if (v < 0) {
        typedef LONG (WINAPI* PFN_RtlGetVersion)(PRTL_OSVERSIONINFOW);
        RTL_OSVERSIONINFOW vi = {sizeof(vi)};
        auto f = (PFN_RtlGetVersion)(void*)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
        v = f && f(&vi) == 0 && vi.dwBuildNumber >= 20348 ? 1 : 0;
    }
    return v == 1;
}
struct KnobLoopParams { DWORD activationType; DWORD pid; DWORD mode; };   // AUDIOCLIENT_ACTIVATION_PARAMS, process loopback
struct ActHandler : public IActivateAudioInterfaceCompletionHandler, public IAgileObject {
    LONG ref = 1; HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    virtual ~ActHandler() { CloseHandle(ev); }
    STDMETHODIMP QueryInterface(REFIID r, void** p) override {
        if (IsEqualIID(r, IID_IUnknown) || IsEqualIID(r, __uuidof(IActivateAudioInterfaceCompletionHandler))) *p = static_cast<IActivateAudioInterfaceCompletionHandler*>(this);
        else if (IsEqualIID(r, __uuidof(IAgileObject))) *p = static_cast<IAgileObject*>(this);
        else { *p = nullptr; return E_NOINTERFACE; }
        AddRef(); return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&ref); }
    STDMETHODIMP_(ULONG) Release() override { LONG r = InterlockedDecrement(&ref); if (!r) delete this; return r; }
    STDMETHODIMP ActivateCompleted(IActivateAudioInterfaceAsyncOperation*) override { SetEvent(ev); return S_OK; }
};
static IAudioClient* ActivateProcessLoopback(DWORD pid) {
    typedef HRESULT (WINAPI* PFN_AAIA)(LPCWSTR, REFIID, PROPVARIANT*, IActivateAudioInterfaceCompletionHandler*, IActivateAudioInterfaceAsyncOperation**);
    static PFN_AAIA f = nullptr; static bool tried = false;
    if (!tried) { tried = true; HMODULE m = LoadLibraryW(L"Mmdevapi.dll"); if (m) f = (PFN_AAIA)(void*)GetProcAddress(m, "ActivateAudioInterfaceAsync"); }
    if (!f) return nullptr;
    KnobLoopParams prm = {1 /*process loopback*/, pid, 0 /*include the process tree*/};
    PROPVARIANT pv; PropVariantInit(&pv);
    pv.vt = VT_BLOB; pv.blob.cbSize = sizeof(prm); pv.blob.pBlobData = (BYTE*)&prm;
    ActHandler* hnd = new ActHandler;
    IActivateAudioInterfaceAsyncOperation* op = nullptr;
    IAudioClient* ac = nullptr;
    if (SUCCEEDED(f(L"VAD\\Process_Loopback", __uuidof(IAudioClient), &pv, hnd, &op)) && op) {
        if (WaitForSingleObject(hnd->ev, 5000) == WAIT_OBJECT_0) {
            HRESULT hr = E_FAIL; IUnknown* u = nullptr;
            if (SUCCEEDED(op->GetActivateResult(&hr, &u)) && SUCCEEDED(hr) && u) { u->QueryInterface(__uuidof(IAudioClient), (void**)&ac); u->Release(); }
        }
        op->Release();
    }
    hnd->Release();
    return ac;
}

static void KLog(const wchar_t* tag, const wchar_t* fmt, ...);
static void JoinRouter(RouterCtx* r) {   // wait for a copy of the sound to let go of its speakers; a thread that is still busy keeps its data (freeing it under the thread would crash)
    if (r->thread) {
        if (WaitForSingleObject(r->thread, 5000) == WAIT_TIMEOUT) { KLog(L"MIX", L"a copy didn't stop in 5 s; leaving it to finish"); return; }
        CloseHandle(r->thread);
    }
    delete r;
}
static DWORD WINAPI RouterProc(LPVOID p) {
    RouterCtx* ctx = (RouterCtx*)p;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    // Windows' audio scheduling (MMCSS "Pro Audio"); the thread's own priority only if that's not there
    typedef HANDLE (WINAPI* PFN_AvSet)(LPCWSTR, LPDWORD); typedef BOOL (WINAPI* PFN_AvRevert)(HANDLE);
    static PFN_AvSet avSet = nullptr; static PFN_AvRevert avRevert = nullptr; static bool avTried = false;
    if (!avTried) { avTried = true; HMODULE m = LoadLibraryW(L"avrt.dll"); if (m) { avSet = (PFN_AvSet)(void*)GetProcAddress(m, "AvSetMmThreadCharacteristicsW"); avRevert = (PFN_AvRevert)(void*)GetProcAddress(m, "AvRevertMmThreadCharacteristics"); } }
    DWORD avIdx = 0; HANDLE avTask = avSet ? avSet(L"Pro Audio", &avIdx) : nullptr;
    if (!avTask) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    // a steady 5 ms wake-up of its own, whatever the rest of Knob does (no system-wide timer change)
    HANDLE tick = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    if (!tick) tick = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    if (tick) { LARGE_INTEGER due; due.QuadPart = -50000; SetWaitableTimer(tick, &due, 5, nullptr, nullptr, FALSE); }
    IMMDeviceEnumerator* en = nullptr;
    IMMDevice* sdev = nullptr;
    IAudioClient* cap = nullptr;
    IAudioCaptureClient* cc = nullptr;
    WAVEFORMATEX* wf = nullptr;
    struct Out { IAudioClient* ac = nullptr; IAudioRenderClient* rc = nullptr; UINT32 buf = 0; bool dead = false;
                 std::vector<BYTE> ring; UINT64 rd = 0, wr = 0; UINT32 cap = 0;   // the delay line: a ring allocated once (frames rd..wr are queued)
                 UINT32 delayFrames = 0; int ti = 0;
                 double frac = 0, errAvg = 0, ratio = 1;   // where between two frames it reads; its smoothed timing error (frames); its playing speed
                 int fade = 0, fadeLeft = 0; UINT32 owed = 0; INT64 jump = 0;
                 DWORD deadT = 0, triedT = 0; UINT32 lastPad = 1; DWORD cuts[5] = {}; int cutI = 0; };   // dropped out: since when, last try to reopen; cutting out: its last five times   // a jump after a dropout: fading out (1) or in (2), silence still to play, frames to skip
    std::vector<Out> outs;
    do {
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en))) break;
        if (ctx->pid) {   // one app's sound only; Windows asks us to pick the format
            if (!(cap = ActivateProcessLoopback(ctx->pid))) break;
            wf = (WAVEFORMATEX*)CoTaskMemAlloc(sizeof(WAVEFORMATEX));
            if (!wf) break;
            *wf = {}; wf->wFormatTag = WAVE_FORMAT_IEEE_FLOAT; wf->nChannels = 2; wf->nSamplesPerSec = 48000; wf->wBitsPerSample = 32;
            wf->nBlockAlign = 8; wf->nAvgBytesPerSec = 48000 * 8;
            if (FAILED(cap->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                       2000000, 0, wf, nullptr))) break;
        } else {
            if (FAILED(en->GetDevice(ctx->src.c_str(), &sdev))) break;
            if (FAILED(sdev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&cap))) break;
            if (FAILED(cap->GetMixFormat(&wf))) break;
            if (FAILED(cap->Initialize(AUDCLNT_SHAREMODE_SHARED, ctx->mic ? 0 : AUDCLNT_STREAMFLAGS_LOOPBACK, 2000000, 0, wf, nullptr))) break;   // a mic is recorded directly
        }
        if (FAILED(cap->GetService(__uuidof(IAudioCaptureClient), (void**)&cc))) break;
        const UINT32 rate = wf->nSamplesPerSec, fb = wf->nBlockAlign;
        const UINT32 preFrames = rate * 40 / 1000, hiFrames = rate * 120 / 1000;
        const UINT32 nch = wf->nChannels;
        const bool isF = wf->wBitsPerSample == 32 && nch > 0 && fb == nch * 4 && (wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
                         (wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE && ((WAVEFORMATEXTENSIBLE*)wf)->SubFormat.Data1 == 3));   // 32-bit float (Windows' shared format): the speed can be adjusted
        const UINT32 fadeFrames = rate * 5 / 1000;
        auto openOut = [&](Out& o, bool quiet) -> bool {   // open its speaker and start it with a small silent cushion
            IMMDevice* d = nullptr;
            if (FAILED(en->GetDevice(ctx->targets[o.ti].id.c_str(), &d))) return false;
            HRESULT hra = d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&o.ac), hri = E_FAIL;
            if (SUCCEEDED(hra)) hri = o.ac->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 2000000, 0, wf, nullptr);
            if ((FAILED(hra) || FAILED(hri)) && !quiet) KLog(L"MIX", L"speaker %d wouldn't open: activate 0x%08lX, initialise 0x%08lX", o.ti, (unsigned long)hra, (unsigned long)hri);
            bool ok = SUCCEEDED(hra) && SUCCEEDED(hri) && SUCCEEDED(o.ac->GetBufferSize(&o.buf)) && SUCCEEDED(o.ac->GetService(__uuidof(IAudioRenderClient), (void**)&o.rc));
            if (ok) {
                BYTE* dst = nullptr; UINT32 pre = std::min(preFrames, o.buf);
                if (SUCCEEDED(o.rc->GetBuffer(pre, &dst))) o.rc->ReleaseBuffer(pre, AUDCLNT_BUFFERFLAGS_SILENT);
                o.ac->Start();
            } else { if (o.rc) o.rc->Release(); if (o.ac) o.ac->Release(); o.rc = nullptr; o.ac = nullptr; }
            d->Release();
            return ok;
        };
        auto dropOut = [&](Out& o, HRESULT why) {   // it went away (a Bluetooth hiccup, switched off): let go, and try again about once a second for 30 s
            KLog(L"MIX", L"speaker %d went away: 0x%08lX, trying to bring it back", o.ti, (unsigned long)why);
            if (o.ac) o.ac->Stop(); if (o.rc) o.rc->Release(); if (o.ac) o.ac->Release(); o.rc = nullptr; o.ac = nullptr;
            o.dead = true; o.deadT = o.triedT = GetTickCount();
        };
        for (int ti = 0; ti < (int)ctx->targets.size(); ti++) {
            Out o; o.ti = ti;
            o.delayFrames = (UINT32)((UINT64)rate * std::max(0, std::min(2000, ctx->targets[ti].delayMs)) / 1000);
            o.cap = o.delayFrames + rate;   // its delay plus a second of audio; nothing is allocated or moved while it plays
            o.ring.assign((size_t)o.cap * fb, 0);
            o.wr = o.delayFrames;   // start the delay line full of silence
            if (openOut(o, false)) outs.push_back(std::move(o));
        }
        if (outs.empty()) break;
        if (FAILED(cap->Start())) break;
        const double jumpFrames = rate * 0.080, kSpeed = 0.15, maxAdj = 0.002, alpha = 0.0025;   // jump only past 80 ms; a 20 ms error is gone in about 7 s; at most 0.2% faster or slower
        DWORD lastGot = GetTickCount(), lastLog = GetTickCount();
        while (!ctx->stop) {
            if (tick) WaitForSingleObject(tick, 20); else Sleep(4);
            UINT32 pk = 0; HRESULT hr; bool got = false;
            // 1) capture: append every packet to each output's delay line
            while (SUCCEEDED(hr = cc->GetNextPacketSize(&pk)) && pk > 0) {
                BYTE* data = nullptr; UINT32 fr = 0; DWORD fl = 0;
                if (FAILED(hr = cc->GetBuffer(&data, &fr, &fl, nullptr, nullptr))) break;
                got = true;
                LONG only = ctx->calOnly;
                for (auto& o : outs) {
                    if (o.dead) continue;
                    bool silent = (fl & AUDCLNT_BUFFERFLAGS_SILENT) || (only != -1 && only != o.ti);
                    UINT32 n = std::min(fr, o.cap); const BYTE* src = data + (size_t)(fr - n) * fb;
                    if (o.wr - o.rd + n > o.cap) o.rd = o.wr + n - o.cap;   // full (shouldn't happen): the oldest audio goes
                    for (UINT32 done = 0; done < n;) {   // in at most two pieces, around the end of the ring
                        UINT32 at = (UINT32)(o.wr % o.cap), k = std::min(n - done, o.cap - at);
                        if (silent) memset(&o.ring[(size_t)at * fb], 0, (size_t)k * fb); else memcpy(&o.ring[(size_t)at * fb], src + (size_t)done * fb, (size_t)k * fb);
                        done += k; o.wr += k;
                    }
                }
                cc->ReleaseBuffer(fr);
            }
            if (FAILED(hr)) { KLog(L"MIX", L"the capture stopped: 0x%08lX", (unsigned long)hr); break; }
            DWORD nowT = GetTickCount();
            bool resumed = got && nowT - lastGot > 100;   // sound again after a quiet spell (nothing was recorded): each speaker gets its delay back in silence first
            bool flowing = got || nowT - lastGot <= 100;
            if (got) lastGot = nowT;
            bool cal = ctx->calOnly != -1;   // Auto sync measuring: plain speed, no corrections
            bool logNow = nowT - lastLog >= 30000; if (logNow) lastLog = nowT;
            // 2) render: feed each output from its delay line, at a very slightly adjusted speed so it stays in line
            for (auto& o : outs) {
                if (o.dead) {
                    if (nowT - o.deadT > 30000 || nowT - o.triedT < 1000) continue;   // given up after 30 s; otherwise once a second
                    o.triedT = nowT;
                    if (!openOut(o, true)) continue;
                    o.dead = false; o.rd = o.wr; o.frac = 0; o.owed = o.delayFrames; o.errAvg = 0; o.ratio = 1; o.fade = 0; o.jump = 0; o.lastPad = 1;   // back: its delay in silence first, then in line
                    KLog(L"MIX", L"speaker %d is back after %lu ms", o.ti, nowT - o.deadT);
                    CopyWarnSet(ctx->targets[o.ti].id, true);
                    continue;
                }
                UINT32 pad = 0;
                { HRESULT hp = o.ac->GetCurrentPadding(&pad); if (FAILED(hp)) { dropOut(o, hp); continue; } }
                if (flowing && pad == 0 && o.lastPad > 0 && !o.owed && !cal) {   // its buffer ran empty while sound plays: it cut out
                    o.cuts[o.cutI] = nowT; o.cutI = (o.cutI + 1) % 5;
                    if (g_diagLog || g_logArg) KLog(L"MIX", L"speaker %d ran empty", o.ti);
                    if (o.cuts[o.cutI] && nowT - o.cuts[o.cutI] < 60000) CopyWarnSet(ctx->targets[o.ti].id, false);   // five times in a minute
                }
                o.lastPad = pad;
                UINT32 queued = (UINT32)(o.wr - o.rd);
                const double target = (double)o.delayFrames + preFrames;   // what's waiting for it in total: its delay plus the usual cushion in its buffer
                double err = (double)queued - o.frac + o.owed + pad - target;
                if (resumed) { if (err < 0) o.owed += (UINT32)(-err); o.errAvg = 0; err = 0; }
                if (cal) { o.ratio = 1; o.errAvg = 0; }
                else if (flowing && !o.fade) {
                    o.errAvg += (err - o.errAvg) * alpha;   // the buffer fill jumps around from one wake-up to the next: about 2 s of smoothing
                    if (fabs(o.errAvg) > jumpFrames) {   // far out (a dropout, a reconnect): a quick jump, faded so there's no click
                        o.jump = (INT64)llround(o.errAvg); o.errAvg = 0; o.ratio = 1;
                        KLog(L"MIX", L"speaker %d was %d ms out: jumped back in line", o.ti, (int)(o.jump * 1000 / (INT64)rate));
                        if (isF) { o.fade = 1; o.fadeLeft = (int)fadeFrames; }
                        else { if (o.jump > 0) o.rd += std::min<UINT64>((UINT64)o.jump, queued); else o.owed += (UINT32)(-o.jump); o.jump = 0; o.frac = 0; }
                    } else if (isF) o.ratio = 1 + std::max(-maxAdj, std::min(maxAdj, kSpeed * o.errAvg / rate));
                }
                if (logNow && (g_diagLog || g_logArg)) KLog(L"MIX", L"speaker %d: speed %.5f, %.1f ms out", o.ti, o.ratio, o.errAvg * 1000 / rate);
                UINT32 room = pad < hiFrames ? std::min(o.buf - pad, hiFrames - pad) : 0;
                bool hush = CopyMuted(ctx->targets[o.ti].id);
                if (room && o.owed && !o.fade) {   // silence it owes (its delay after a quiet spell, or a speaker that ran ahead)
                    UINT32 k = std::min(room, o.owed); BYTE* dst = nullptr;
                    if (SUCCEEDED(o.rc->GetBuffer(k, &dst))) { o.rc->ReleaseBuffer(k, AUDCLNT_BUFFERFLAGS_SILENT); o.owed -= k; room -= k; if (!o.owed && isF && o.jump == 0 && o.fadeLeft == 0) { o.fade = 2; o.fadeLeft = (int)fadeFrames; } }
                }
                UINT32 n = 0;
                if (isF) { double avail = (double)queued - o.frac; double r = o.ratio; n = avail > 1 ? std::min<UINT32>(room, (UINT32)((avail - 1) / r) + 1) : 0; if (o.owed && !o.fade) n = 0; if (o.fade == 1) n = std::min<UINT32>(n, (UINT32)std::max(0, o.fadeLeft)); }   // fading out: only the fade, then the jump
                else n = o.owed ? 0 : std::min(room, queued);
                if (n) {   // (muted in Knob: the same timing, but silence)
                    BYTE* dst = nullptr; HRESULT hb = o.rc->GetBuffer(n, &dst);
                    if (FAILED(hb)) { dropOut(o, hb); continue; }
                    {
                        if (!isF) {
                            if (!hush) for (UINT32 done = 0; done < n;) { UINT32 at = (UINT32)((o.rd + done) % o.cap), k = std::min(n - done, o.cap - at); memcpy(dst + (size_t)done * fb, &o.ring[(size_t)at * fb], (size_t)k * fb); done += k; }
                            o.rd += n;
                        } else {   // read between frames at the adjusted speed: a straight line between neighbouring samples
                            float* out = (float*)dst; double pos = o.frac, r = o.ratio;
                            for (UINT32 i = 0; i < n; i++, pos += r) {
                                UINT64 i0 = (UINT64)pos; float t = (float)(pos - (double)i0);
                                const float* a = (const float*)&o.ring[(size_t)((o.rd + i0) % o.cap) * fb];
                                const float* b = (const float*)&o.ring[(size_t)((o.rd + i0 + 1) % o.cap) * fb];
                                float g = 1;
                                if (o.fade == 1) { g = std::max(0, o.fadeLeft) / (float)fadeFrames; if (o.fadeLeft > 0) o.fadeLeft--; }
                                else if (o.fade == 2) { g = 1 - std::max(0, o.fadeLeft) / (float)fadeFrames; if (o.fadeLeft > 0) o.fadeLeft--; else o.fade = 0; }
                                for (UINT32 c = 0; c < nch; c++) out[i * nch + c] = hush ? 0.f : (a[c] + (b[c] - a[c]) * t) * g;
                            }
                            UINT64 adv = (UINT64)pos; o.rd += adv; o.frac = pos - (double)adv;
                            if (o.fade == 1 && o.fadeLeft <= 0) {   // faded out: make the jump, then fade back in
                                UINT32 q2 = (UINT32)(o.wr - o.rd);
                                if (o.jump > 0) o.rd += std::min<UINT64>((UINT64)o.jump, q2); else o.owed += (UINT32)(-o.jump);
                                o.jump = 0; o.frac = 0;
                                if (!o.owed) { o.fade = 2; o.fadeLeft = (int)fadeFrames; } else o.fade = 0;   // with silence owed, the fade in comes after it
                            }
                        }
                        o.rc->ReleaseBuffer(n, hush ? AUDCLNT_BUFFERFLAGS_SILENT : 0);
                    }
                } else if (!got && queued == 0 && !o.owed && pad < preFrames / 2) {   // idle: keep a small silent cushion
                    UINT32 nfr = std::min(preFrames - pad, o.buf - pad);
                    BYTE* dst = nullptr;
                    if (nfr && SUCCEEDED(o.rc->GetBuffer(nfr, &dst))) o.rc->ReleaseBuffer(nfr, AUDCLNT_BUFFERFLAGS_SILENT);
                }
            }
        }
    } while (0);
    for (auto& o : outs) { if (o.ac) o.ac->Stop(); if (o.rc) o.rc->Release(); if (o.ac) o.ac->Release(); }
    if (tick) { CancelWaitableTimer(tick); CloseHandle(tick); }
    if (avTask && avRevert) avRevert(avTask);
    if (cap) cap->Stop();
    if (cc) cc->Release();
    if (cap) cap->Release();
    if (wf) CoTaskMemFree(wf);
    if (sdev) sdev->Release();
    if (en) en->Release();
    CoUninitialize();
    return 0;
}

static void StopRouter() {
    if (!g_router) return;
    InterlockedExchange(&g_router->stop, 1);
    JoinRouter(g_router);
    g_router = nullptr;
    Sleep(150);   // Windows needs a moment to free the speakers' streams before they're opened again
}

static volatile LONG g_calibrating = 0;
static bool g_routerPending = false;
static std::vector<RouterCtx*> g_appRouters;
static int DelayFor(const std::wstring& id) {   // how far a speaker is held back to match the main output (0 for the main one)
    for (auto& o : g_out) if (o.id == id && o.isDefault) return 0;
    auto it = g_delay.find(id); return it == g_delay.end() ? 0 : it->second;
}
static void StopAppRoutersNow() {   // waits here: only for quitting
    for (auto* r : g_appRouters) InterlockedExchange(&r->stop, 1);
    for (auto* r : g_appRouters) JoinRouter(r);
    g_appRouters.clear();
}
static void StartAppRouters() {
    if (g_demo || !ProcLoopbackOk()) return;
    int di = DefaultOut();
    for (auto& kv : g_appExtra) {
        AppExtra& x = kv.second;
        if (!x.pid || x.ids.empty()) continue;
        std::wstring prim = !x.primary.empty() ? x.primary : (di >= 0 ? g_out[di].id : L"");
        for (auto& id : x.ids) if (DelayFor(id) < DelayFor(prim)) {   // a slower speaker: it should be the one the app plays on directly
            AppGroup tmp; tmp.pids = {x.pid};
            if (AppOutputSet(tmp, id)) { std::replace(x.ids.begin(), x.ids.end(), id, prim); prim = id; x.primary = id; }
        }
        int pd = DelayFor(prim);
        auto* r = new RouterCtx;
        r->pid = x.pid;
        for (auto& id : x.ids) if (id != prim) r->targets.push_back({id, std::max(0, DelayFor(id) - pd)});   // line up with the app's own speaker
        if (r->targets.empty()) { delete r; continue; }
        r->thread = CreateThread(nullptr, 0, RouterProc, r, 0, nullptr);
        // (its priority: MMCSS, set by RouterProc itself)
        g_appRouters.push_back(r);
    }
}
// ---- a microphone played on speakers (Settings › Sound › Inputs): what it hears comes out there, lined up like everything else
static std::map<std::wstring, std::vector<std::wstring>> g_micRoutes;   // mic id -> speakers
static std::vector<RouterCtx*> g_micRouters;
static void StopMicRouters() {
    for (auto* r : g_micRouters) InterlockedExchange(&r->stop, 1);
    for (auto* r : g_micRouters) JoinRouter(r);
    g_micRouters.clear();
}
static void StartMicRouters() {
    if (g_demo) return;
    for (auto& kv : g_micRoutes) {
        if (kv.second.empty()) continue;
        int mn = INT_MAX; for (auto& id : kv.second) mn = std::min(mn, DelayFor(id));
        auto* r = new RouterCtx; r->src = kv.first; r->mic = true;
        for (auto& id : kv.second) r->targets.push_back({id, DelayFor(id) - mn});   // the slowest of its speakers waits nothing
        r->thread = CreateThread(nullptr, 0, RouterProc, r, 0, nullptr);
        // (its priority: MMCSS, set by RouterProc itself)
        g_micRouters.push_back(r);
    }
}
static std::vector<std::wstring> AppRoutes(const AppGroup& a) {
    std::vector<std::wstring> r;
    auto it = g_appExtra.find(a.key);
    if (!a.outId.empty()) r.push_back(a.outId);
    else if (it != g_appExtra.end() && !it->second.ids.empty()) { int di = DefaultOut(); if (di >= 0) r.push_back(g_out[di].id); }   // still on the main speaker, plus copies
    if (it != g_appExtra.end()) for (auto& id : it->second.ids) if (std::find(r.begin(), r.end(), id) == r.end()) r.push_back(id);
    return r;
}
static void AppRouteAdd(AppGroup& a, const std::wstring& id) {   // also play this app on that speaker
    if (a.system || a.pids.empty()) return;
    int di = DefaultOut();
    std::wstring here = !a.outId.empty() ? a.outId : (di >= 0 ? g_out[di].id : L"");
    if (!ProcLoopbackOk()) { if (AppOutputSet(a, id)) a.outId = id; g_appExtra.erase(a.key); }
    else if (a.outId.empty() && id != here) {   // leave the app playing where it is (moving it makes browsers drop their sound) and add a copy
        AppExtra& x = g_appExtra[a.key];
        x.pid = a.pids[0]; x.primary.clear();
        if (std::find(x.ids.begin(), x.ids.end(), id) == x.ids.end()) x.ids.push_back(id);
    }
    else if (!a.outId.empty() && a.outId != id) {   // Windows 11: a copy of just this app's sound
        AppExtra& x = g_appExtra[a.key];
        x.pid = a.pids[0]; x.primary = a.outId;
        if (std::find(x.ids.begin(), x.ids.end(), id) == x.ids.end()) x.ids.push_back(id);
    }
    RestartAppRouters();
}
static void AppRouteRemove(AppGroup& a, const std::wstring& id) {
    auto it = g_appExtra.find(a.key);
    int di = DefaultOut();
    if (a.outId.empty() && it != g_appExtra.end() && di >= 0 && id == g_out[di].id) {   // off the main speaker: it has to move to one of its copies
        std::wstring next = it->second.ids.empty() ? L"" : it->second.ids[0];
        if (!next.empty()) it->second.ids.erase(it->second.ids.begin());
        if (AppOutputSet(a, next)) a.outId = next;
        it->second.primary = a.outId;
    } else if (id == a.outId) {   // its own speaker goes: the first copy takes over, or it plays with everything else again
        std::wstring next;
        if (it != g_appExtra.end() && !it->second.ids.empty()) { next = it->second.ids[0]; it->second.ids.erase(it->second.ids.begin()); }
        if (AppOutputSet(a, next)) a.outId = next;
        if (it != g_appExtra.end()) it->second.primary = a.outId;
    } else if (it != g_appExtra.end()) it->second.ids.erase(std::remove(it->second.ids.begin(), it->second.ids.end(), id), it->second.ids.end());
    if (it != g_appExtra.end() && it->second.ids.empty()) g_appExtra.erase(it);
    RestartAppRouters();
}
static void AppRouteClear(AppGroup& a) { if (AppOutputSet(a, L"")) a.outId.clear(); g_appExtra.erase(a.key); RestartAppRouters(); }
static std::vector<std::wstring> UsedSpeakers() {   // every speaker something plays on through Knob
    std::vector<std::wstring> r;
    for (int i = 0; i < (int)g_out.size(); i++) if (OutSelected(i)) r.push_back(g_out[i].id);
    for (auto& kv : g_appExtra) { auto ids = kv.second.ids; ids.push_back(kv.second.primary); for (auto& id : ids) if (!id.empty() && std::find(r.begin(), r.end(), id) == r.end()) r.push_back(id); }
    for (auto& a : g_apps) if (!a.system) for (auto& id : AppRoutes(a)) if (std::find(r.begin(), r.end(), id) == r.end()) r.push_back(id);   // same speakers the routing board draws
    for (auto& kv : g_micRoutes) for (auto& id : kv.second) if (std::find(r.begin(), r.end(), id) == r.end()) r.push_back(id);
    return r;
}
static int SpeakersInUse() { return (int)UsedSpeakers().size(); }
static bool OutPlays(int i) { auto u = UsedSpeakers(); return std::find(u.begin(), u.end(), g_out[i].id) != u.end(); }   // anything plays here: the main speaker, a copy, or an app sent to it
static int MinDelay() { int m = 0; bool first = true; for (auto& id : UsedSpeakers()) { int d = DelayFor(id); if (first || d < m) m = d; first = false; } return m; }
static int ShownDelay(const std::wstring& id) { return DelayFor(id) - MinDelay(); }   // the slowest speaker shows 0 ms
static void UpdateTrayTip();
static void OneSpeaker() {   // back to a single speaker: every app and Windows sound on the default speaker, no copies
    AppOutputResetAll();
    for (auto& a : g_apps) a.outId.clear();
    g_appExtra.clear();
    g_mirror.clear();
    g_micRoutes.clear();
    SaveSettings();
    RestartRouter();
    UpdateTrayTip();
}
static void StartMirror() {
    if (g_demo) return;
    int di = DefaultOut();
    if (di < 0) return;
    std::vector<RouterTarget> targets;
    for (auto& e : g_out) if (!e.isDefault && g_mirror.count(e.id)) { auto it = g_delay.find(e.id); targets.push_back({e.id, it == g_delay.end() ? 0 : it->second}); }
    if (targets.empty()) return;
    g_router = new RouterCtx;
    g_router->src = g_out[di].id;
    g_router->targets = targets;
    g_router->thread = CreateThread(nullptr, 0, RouterProc, g_router, 0, nullptr);
    // (its priority: MMCSS, set by RouterProc itself)
}
// Restarting the copies of the sound: the old ones are told to stop at once, and the waiting for them to let go of the speakers (up to
// 5 s, then a moment for Windows) happens on a short-lived thread, not in the panel. When they're gone the new ones start. A restart
// asked for meanwhile is folded into the next one.
enum { RP_MIRROR = 1, RP_APPS = 2, RP_MICS = 4 };
static int g_wantParts = 0; static bool g_reaping = false, g_calAfterReap = false;
struct ReapJob { std::vector<RouterCtx*> v; int parts; };
static DWORD WINAPI ReapProc(LPVOID p) {
    ReapJob* j = (ReapJob*)p;
    for (auto* r : j->v) JoinRouter(r);
    if (!j->v.empty()) Sleep(150);   // Windows needs a moment to free the speakers' streams before they're opened again
    if (!PostMessageW(g_hwnd, WM_APP_ROUTERSFREE, (WPARAM)j->parts, 0)) {}
    delete j; return 0;
}
static void BeginReap() {
    ReapJob* j = new ReapJob; j->parts = g_wantParts; g_wantParts = 0;
    auto take = [&](RouterCtx* r) { InterlockedExchange(&r->stop, 1); j->v.push_back(r); };
    if ((j->parts & RP_MIRROR) && g_router) { take(g_router); g_router = nullptr; }
    if (j->parts & RP_APPS) { for (auto* r : g_appRouters) take(r); g_appRouters.clear(); }
    if (j->parts & RP_MICS) { for (auto* r : g_micRouters) take(r); g_micRouters.clear(); }
    g_reaping = true;
    HANDLE t = CreateThread(nullptr, 0, ReapProc, j, 0, nullptr);
    if (t) CloseHandle(t); else ReapProc(j);   // (no thread: wait here, as before)
}
static void RestartParts(int parts) {
    if (g_demo) return;
    if ((parts & RP_MIRROR) && g_calibrating) { g_routerPending = true; parts &= ~RP_MIRROR; }   // auto sync is using the main copy; it restarts when that finishes
    if (!parts) return;
    g_wantParts |= parts;
    if (!g_reaping) BeginReap();
}
static void RoutersFree(int parts) {   // the old copies are gone: start the new ones
    g_reaping = false;
    if (parts & RP_MIRROR) { if (g_calibrating) g_routerPending = true; else StartMirror(); }
    if (parts & RP_APPS) StartAppRouters();
    if (parts & RP_MICS) StartMicRouters();
    if (g_wantParts) BeginReap();
    else if (g_calAfterReap) { g_calAfterReap = false; StartAutoSync(); }
}
static void RestartAppRouters() { RestartParts(RP_APPS); }
static void RestartMicRouters() { RestartParts(RP_MICS); }
static void RestartRouter() { RestartParts(RP_MIRROR | RP_APPS | RP_MICS); }

// ---------------------------------------------------------------- auto sync (measure each copy with the microphone)
// Two chirps go out through the main output. During the first every copy is silent; during the second only
// copy k plays. The mic hears main alone, then main + copy k: the gap between them is copy k's offset.
struct CalTarget { std::wstring id, name; int delayMs; };
struct CalResult { std::vector<std::pair<std::wstring, int>> delays; std::vector<std::wstring> missed; std::wstring status, swapTo, swapName; };
static std::set<std::wstring> g_calMissed;   // speakers the last Auto sync couldn't hear
static int g_calPass = 0;
static bool g_calRefineRun = false, g_calChained = false;   // the extra pass after a sync: measures once more with the new delays and trims what is left
static bool g_calApps = false;   // this run also measures speakers only apps play on: no main-speaker switch, delays may go below 0   // 1 = second run after Knob made the slowest speaker the main output
static std::wstring g_calStatus;
static bool g_calShow = false;   // the panel's Auto sync card: ask, then measuring, then the result
static bool g_calAsk = false;    // showing "Pause music and keep the room quiet" before it starts
static volatile LONG g_calCancel = 0;
static HANDLE g_calThread = nullptr;   // the Auto sync thread, kept so quitting can wait for it (it uses the router)
static int g_calK = 0;           // which speaker is chirping now
static std::vector<std::wstring> g_calIds, g_calNames;
static std::map<std::wstring, int> g_calHeard;   // speaker -> what the microphone measured (ms), this run
static std::map<std::wstring, int> g_delayMeasured;   // what Auto sync set, so a tweak can be reset
static const UINT32 CAL_RATE = 48000;

static const GUID KNOB_IID_IAudioClient2 = {0x726778cd, 0xf60a, 0x4eda, {0x82, 0xde, 0xe4, 0x76, 0x10, 0xcd, 0x78, 0xaa}};
static std::vector<float> CalChirp(bool quad = false) {   // 50 ms sweep 1 -> 6 kHz, Hann window; quad = the same sweep shifted 90 degrees (for the envelope)
    const int n = CAL_RATE / 20;
    std::vector<float> c(n);
    const double f0 = 1000, f1 = 6000, T = n / (double)CAL_RATE;
    for (int i = 0; i < n; i++) {
        double t = i / (double)CAL_RATE;
        double ph = 2 * 3.14159265358979 * (f0 * t + (f1 - f0) * t * t / (2 * T));
        double w = 0.5 - 0.5 * cos(2 * 3.14159265358979 * i / (n - 1));
        c[i] = (float)((quad ? cos(ph) : sin(ph)) * w);
    }
    return c;
}
static void CalFormat(WAVEFORMATEX& f) {
    f = {}; f.wFormatTag = WAVE_FORMAT_IEEE_FLOAT; f.nChannels = 1; f.nSamplesPerSec = CAL_RATE;
    f.wBitsPerSample = 32; f.nBlockAlign = 4; f.nAvgBytesPerSec = CAL_RATE * 4;
}
// one round: returns copy-minus-main offset in ms; flags: 0 ok, 1 copy not heard, 2 nothing heard, 3 device error
static int CalAnalyze(const std::vector<float>& rec, const std::vector<float>& chirp, const std::vector<float>& chirpQ, UINT32 gap, double& offsetMs);
static int CalRound(IMMDevice* outDev, IMMDevice* micDev, LONG target, const std::vector<float>& chirp, const std::vector<float>& chirpQ, double& offsetMs) {
    WAVEFORMATEX f; CalFormat(f);
    IAudioClient *rac = nullptr, *cac = nullptr; IAudioRenderClient* rc = nullptr; IAudioCaptureClient* cc = nullptr;
    std::vector<float> rec;
    int result = 3;
    const UINT32 gap = CAL_RATE * 8 / 10, lead = CAL_RATE / 10, total = lead + gap + CAL_RATE * 9 / 10;   // the copy may land up to ~2 s later
    do {
        if (FAILED(outDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&rac))) break;
        if (FAILED(micDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&cac))) break;
        IAudioClient2* c2 = nullptr;   // ask for the raw mic signal (no noise suppression), if the driver allows it
        if (SUCCEEDED(cac->QueryInterface(KNOB_IID_IAudioClient2, (void**)&c2))) {
            AudioClientProperties pr = {}; pr.cbSize = sizeof(pr); pr.eCategory = AudioCategory_Other; pr.Options = AUDCLNT_STREAMOPTIONS_RAW;
            c2->SetClientProperties(&pr); c2->Release();
        }
        const DWORD fl = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        if (FAILED(rac->Initialize(AUDCLNT_SHAREMODE_SHARED, fl, 30000000, 0, &f, nullptr))) break;
        if (FAILED(cac->Initialize(AUDCLNT_SHAREMODE_SHARED, fl, 10000000, 0, &f, nullptr))) break;
        if (FAILED(rac->GetService(__uuidof(IAudioRenderClient), (void**)&rc))) break;
        if (FAILED(cac->GetService(__uuidof(IAudioCaptureClient), (void**)&cc))) break;
        UINT32 bufFrames = 0; rac->GetBufferSize(&bufFrames);
        UINT32 n = std::min(total, bufFrames);
        BYTE* dst = nullptr;
        if (FAILED(rc->GetBuffer(n, &dst))) break;
        float* out = (float*)dst;
        memset(out, 0, (size_t)n * 4);
        for (size_t i = 0; i < chirp.size(); i++) {
            if (lead + i < n) out[lead + i] = 0.6f * chirp[i];
            if (lead + gap + i < n) out[lead + gap + i] = 0.6f * chirp[i];
        }
        rc->ReleaseBuffer(n, 0);
        if (g_router) InterlockedExchange(&g_router->calOnly, -2);
        cac->Start(); rac->Start();
        DWORD t0 = GetTickCount();
        bool switched = false;
        while (GetTickCount() - t0 < 3800) {
            Sleep(5);
            if (!switched && GetTickCount() - t0 > 500) { if (g_router) InterlockedExchange(&g_router->calOnly, target); switched = true; }
            UINT32 pk = 0;
            while (SUCCEEDED(cc->GetNextPacketSize(&pk)) && pk) {
                BYTE* d = nullptr; UINT32 fr = 0; DWORD bf = 0;
                if (FAILED(cc->GetBuffer(&d, &fr, &bf, nullptr, nullptr))) break;
                size_t at = rec.size(); rec.resize(at + fr);
                if (bf & AUDCLNT_BUFFERFLAGS_SILENT) memset(&rec[at], 0, (size_t)fr * 4); else memcpy(&rec[at], d, (size_t)fr * 4);
                cc->ReleaseBuffer(fr);
            }
        }
        rac->Stop(); cac->Stop();
        result = 2;
    } while (0);
    if (g_router) InterlockedExchange(&g_router->calOnly, -1);
    if (cc) cc->Release();
    if (rc) rc->Release();
    if (cac) cac->Release();
    if (rac) rac->Release();
    if (result == 3) return 3;
    return CalAnalyze(rec, chirp, chirpQ, gap, offsetMs);
}

// Envelope of the matched filter (in-phase and 90-degree versions) around a coarse peak, with the top found to a fraction of a sample.
// It ignores the carrier's phase, which each speaker bends differently, so the main and the copy are timed the same way.
static void CalRefine(const std::vector<float>& rec, const std::vector<float>& c, const std::vector<float>& q, size_t at, double& pos) {
    const size_t m = c.size();
    int lo = std::max(0, (int)at - 48), hi = (int)at + 48;
    if (rec.size() < m + 1) return;
    hi = std::min(hi, (int)(rec.size() - m));
    if (hi - lo < 4) return;
    std::vector<double> env(hi - lo + 1);
    for (int i = lo; i <= hi; i++) {
        double a = 0, b = 0; const float* r = &rec[i];
        for (size_t j = 0; j < m; j++) { a += (double)r[j] * c[j]; b += (double)r[j] * q[j]; }
        env[i - lo] = sqrt(a * a + b * b);
    }
    int bi = 0; for (int k = 1; k < (int)env.size(); k++) if (env[k] > env[bi]) bi = k;
    double frac = 0;
    if (bi > 0 && bi + 1 < (int)env.size()) { double y0 = env[bi - 1], y1 = env[bi], y2 = env[bi + 1], d = y0 - 2 * y1 + y2; if (d < 0) frac = std::max(-1.0, std::min(1.0, 0.5 * (y0 - y2) / d)); }
    pos = lo + bi + frac;
}
static int CalAnalyze(const std::vector<float>& rec, const std::vector<float>& chirp, const std::vector<float>& chirpQ, UINT32 gap, double& offsetMs) {   // what the microphone recorded -> copy minus main, in ms
    const size_t m = chirp.size();
    if (rec.size() < m + CAL_RATE) return 2;
    std::vector<float> corr(rec.size() - m);
    for (size_t i = 0; i < corr.size(); i++) {
        float acc = 0; const float* r = &rec[i];
        for (size_t j = 0; j < m; j++) acc += r[j] * chirp[j];
        corr[i] = fabsf(acc);
    }
    auto peakIn = [&](size_t a, size_t b, size_t skipA = 0, size_t skipB = 0) -> std::pair<size_t, float> {
        size_t bi = a; float bv = -1;
        for (size_t i = a; i < b && i < corr.size(); i++) { if (i >= skipA && i < skipB) continue; if (corr[i] > bv) { bv = corr[i]; bi = i; } }
        return {bi, bv};
    };
    const size_t split = CAL_RATE * 3 / 4, guard = CAL_RATE / 100;   // 750 ms, 10 ms
    double noise = 0; for (size_t i = 0; i < std::min(corr.size(), (size_t)(CAL_RATE / 20)); i++) noise += corr[i]; noise /= (CAL_RATE / 20);
    auto p1 = peakIn(0, split);
    if (p1.second < noise * 8 + 1e-4f) return 2;   // mic didn't hear the main output
    size_t expect = p1.first + gap;
    auto pa = peakIn(split, corr.size());
    auto pb = peakIn(split, corr.size(), pa.first > guard ? pa.first - guard : 0, pa.first + guard);
    size_t mainAt, copyAt; float copyV;
    auto isNear = [&](size_t x) { return (x > expect ? x - expect : expect - x) < guard; };
    if (isNear(pa.first)) { mainAt = pa.first; copyAt = pb.first; copyV = pb.second; }
    else if (isNear(pb.first)) { mainAt = pb.first; copyAt = pa.first; copyV = pa.second; }
    else return 1;
    if (copyV < p1.second * 0.2f) {
        // no second chirp: either the copy lands on top of main (already in sync) or it wasn't heard
        if (corr[mainAt] > p1.second * 1.35f) { offsetMs = 0; return 0; }
        return 1;
    }
    double mainPos = (double)mainAt, copyPos = (double)copyAt;   // then sharpen both to a fraction of a sample on the matched filter's envelope
    CalRefine(rec, chirp, chirpQ, mainAt, mainPos); CalRefine(rec, chirp, chirpQ, copyAt, copyPos);
    offsetMs = (copyPos - mainPos) * 1000.0 / CAL_RATE;
    return 0;
}
static DWORD WINAPI CalibrateProc(LPVOID p) {
    std::vector<CalTarget>* ts = (std::vector<CalTarget>*)p;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (g_calApps) Sleep(300);   // the measuring copy just started: let it get going (this wait used to hold up the panel)
    CalResult* res = new CalResult;
    IMMDeviceEnumerator* en = nullptr; IMMDevice *outDev = nullptr, *micDev = nullptr;
    std::vector<float> chirp = CalChirp(), chirpQ = CalChirp(true);
    std::wstring notes;
    do {
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en))) { res->status = L"Couldn't open audio devices"; break; }
        if (FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &outDev))) { res->status = L"No main output"; break; }
        {   // the laptop's built-in mic hears the room best, and never puts Bluetooth buds into call mode
            auto builtIn = [](IMMDevice* d) {   // not Bluetooth, not USB
                IPropertyStore* ps = nullptr; std::wstring hw;
                if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &ps)) && ps) { hw = ToLower(PropStr(ps, PK_HwInstance)); ps->Release(); }
                hw += L"|" + ToLower(ConnectedPath(d));
                return hw.find(L"bth") == std::wstring::npos && hw.find(L"usb") == std::wstring::npos;
            };
            IMMDevice* def = nullptr;
            if (SUCCEEDED(en->GetDefaultAudioEndpoint(eCapture, eConsole, &def)) && def) { if (builtIn(def)) micDev = def; else def->Release(); }
            IMMDeviceCollection* mc = nullptr;
            if (!micDev && SUCCEEDED(en->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &mc)) && mc) {
                UINT mn = 0; mc->GetCount(&mn);
                for (UINT i = 0; i < mn && !micDev; i++) { IMMDevice* d = nullptr; if (SUCCEEDED(mc->Item(i, &d)) && d) { if (builtIn(d)) micDev = d; else d->Release(); } }
                mc->Release();
            }
        }
        if (!micDev && FAILED(en->GetDefaultAudioEndpoint(eCapture, eConsole, &micDev))) { res->status = L"No microphone found — auto sync needs one"; break; }
        int ok = 0;
        int worst = 0; std::wstring worstId, worstName;   // most negative delay = slowest speaker
        for (int k = 0; k < (int)ts->size(); k++) {
            if (g_calCancel) { res->status = L"Stopped"; res->delays.clear(); ok = 0; break; }
            if (g_hwnd) PostMessageW(g_hwnd, WM_APP_CALCHIRP, k, 0);   // the panel shows which speaker is chirping
            CalTarget& t = (*ts)[k];
            double off = 0; int r = CalRound(outDev, micDev, k, chirp, chirpQ, off);
            if (r == 0) {
                // Speakers jitter by a few ms from round to round (Bluetooth most of all): take two rounds and use their average when they
                // agree within 5 ms, otherwise a third and the middle one. The check pass after a sync takes a single round.
                std::vector<double> got{off};
                for (int again = 1; again < (g_calRefineRun ? 1 : 3) && !g_calCancel; again++) {
                    double o2 = 0; if (CalRound(outDev, micDev, k, chirp, chirpQ, o2) != 0) continue;
                    got.push_back(o2);
                    if (got.size() == 2 && fabs(got[0] - got[1]) <= 5) break;
                }
                std::sort(got.begin(), got.end());
                off = got.size() == 1 ? got[0] : got.size() == 2 ? (got[0] + got[1]) / 2 : got[1];
                int nd = (int)lround(t.delayMs - off);   // to the millisecond
                if (g_calRefineRun) { if (abs(nd - t.delayMs) > 40) nd = t.delayMs; }   // the check pass only trims; a big jump means this reading was off
                if (g_hwnd && !g_calRefineRun) PostMessageW(g_hwnd, WM_APP_CALHEARD, k, (LPARAM)(INT_PTR)lround(fabs(off)));   // the check pass leaves the list showing the first measurement
                if (nd < worst) { worst = nd; worstId = t.id; worstName = t.name; }
                if (nd < -10 && g_calPass == 1) notes += t.name + L" couldn't be lined up fully. ";
                nd = g_calApps ? std::max(-2000, std::min(2000, nd)) : std::max(0, std::min(2000, nd));   // app copies: keep "faster than main" too
                res->delays.push_back({t.id, nd});
                ok++;
            } else if (g_calRefineRun) { continue; }   // the check pass: keep what the first pass set
            else if (r == 2) { res->status = L"The microphone couldn't hear the main output — turn the volume up"; break; }
            else if (r == 3) { notes += L"Couldn't use " + t.name + L". "; res->missed.push_back(t.id); }
            else { notes += L"Couldn't hear " + t.name + L" \u2014 turn it up and try again. "; res->missed.push_back(t.id); }
        }
        if (res->status == L"Stopped") break;
        if (res->status.empty() && worst < -10 && !g_calPass && !g_calApps) {   // let Knob make the slowest speaker the main output, then sync again
            res->swapTo = worstId; res->swapName = worstName; res->delays.clear();
            res->status = L"Syncing\u2026 keep the room quiet";   // the slowest speaker quietly becomes the one Windows plays on, then a second pass
        }
        if (res->status.empty()) res->status = ok ? L"In sync \u00b7 " + std::to_wstring(ok + 1) + L" speakers lined up. " + notes : notes;
    } while (0);
    if (micDev) micDev->Release();
    if (outDev) outDev->Release();
    if (en) en->Release();
    CoUninitialize();
    delete ts;
    if (!g_hwnd || !PostMessageW(g_hwnd, WM_APP_CALDONE, 0, (LPARAM)res)) delete res;
    return 0;
}
// every other app is muted while Auto sync measures, so music doesn't drown out the test sounds; put back exactly as it was afterwards
static std::vector<std::pair<ISimpleAudioVolume*, BOOL>> g_calMuted;
static void CalMuteOthers(bool on) {
    if (!on) { for (auto& m : g_calMuted) { m.first->SetMute(m.second, nullptr); m.first->Release(); } g_calMuted.clear(); return; }
    if (!g_calMuted.empty() || g_demo || !g_enum) return;   // already muted (second pass)
    DWORD self = GetCurrentProcessId();
    IMMDeviceCollection* c = nullptr;
    if (FAILED(g_enum->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &c))) return;
    UINT n = 0; c->GetCount(&n);
    for (UINT i = 0; i < n; i++) {
        IMMDevice* dev = nullptr; IAudioSessionManager2* mgr = nullptr; IAudioSessionEnumerator* se = nullptr;
        if (FAILED(c->Item(i, &dev))) continue;
        if (SUCCEEDED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, (void**)&mgr)) && mgr && SUCCEEDED(mgr->GetSessionEnumerator(&se)) && se) {
            int cnt = 0; se->GetCount(&cnt);
            for (int j = 0; j < cnt; j++) {
                IAudioSessionControl* sc = nullptr; IAudioSessionControl2* sc2 = nullptr; ISimpleAudioVolume* sv = nullptr;
                if (FAILED(se->GetSession(j, &sc)) || !sc) continue;
                DWORD pid = 0;
                if (SUCCEEDED(sc->QueryInterface(__uuidof(IAudioSessionControl2), (void**)&sc2)) && sc2) { sc2->GetProcessId(&pid); sc2->Release(); }
                if (pid != self && SUCCEEDED(sc->QueryInterface(__uuidof(ISimpleAudioVolume), (void**)&sv)) && sv) {   // Knob's own test sound stays
                    BOOL m = FALSE; sv->GetMute(&m); sv->SetMute(TRUE, nullptr); g_calMuted.push_back({sv, m});
                }
                sc->Release();
            }
            se->Release();
        }
        if (mgr) mgr->Release();
        dev->Release();
    }
    c->Release();
}
static void StartAutoSync() {
    if (g_calibrating) return;
    if (g_reaping) { g_calAfterReap = true; return; }   // old copies of the sound are still letting go of the speakers: start right after
    if (!g_calChained) { g_calPass = 0; g_calRefineRun = false; }   // a fresh run; only the follow-up passes Knob starts itself keep their state
    g_calChained = false;
    int di = DefaultOut();
    std::vector<RouterTarget> all;
    if (g_router) all = g_router->targets;
    std::vector<std::wstring> appIds;   // speakers apps are copied to, and each app's own speaker
    for (auto& kv : g_appExtra) { appIds.insert(appIds.end(), kv.second.ids.begin(), kv.second.ids.end()); appIds.push_back(kv.second.primary); }
    for (auto& a : g_apps) if (!a.system && g_appExtra.count(a.key)) for (auto& id : AppRoutes(a)) appIds.push_back(id);
    for (auto& kv : g_micRoutes) appIds.insert(appIds.end(), kv.second.begin(), kv.second.end());   // speakers a mic plays on
    {
        for (auto& id : appIds) {
            if (id.empty() || (di >= 0 && g_out[di].id == id)) continue;
            bool have = false; for (auto& t : all) if (t.id == id) have = true;
            if (!have) { auto it = g_delay.find(id); all.push_back({id, it == g_delay.end() ? 0 : std::max(0, it->second)}); }
        }
    }
    if (all.empty() || di < 0) { g_calStatus = L"Connect an app to two or more speakers first"; return; }
    g_calApps = !g_router || all.size() > g_router->targets.size();
    if (g_calApps) {   // a short-lived copy of the main speaker's sound to all of them, just for measuring
        StopRouter();
        g_router = new RouterCtx;
        g_router->src = g_out[di].id;
        g_router->targets = all;
        g_router->thread = CreateThread(nullptr, 0, RouterProc, g_router, 0, nullptr);
        // (its priority: MMCSS, set by RouterProc itself)
    }
    auto* ts = new std::vector<CalTarget>;
    for (auto& t : all) {
        std::wstring name = t.id;
        for (auto& e : g_out) if (e.id == t.id) name = e.name;
        ts->push_back({t.id, name, t.delayMs});
    }
    InterlockedExchange(&g_calibrating, 1);
    InterlockedExchange(&g_calCancel, 0);
    g_calStatus = L"Listening… other apps are muted until it's done";
    g_calIds.clear(); g_calNames.clear(); g_calK = 0; if (!g_calPass) g_calHeard.clear();
    for (auto& t : *ts) { g_calIds.push_back(t.id); g_calNames.push_back(t.name); }
    CalMuteOthers(true);
    if (g_calThread) { CloseHandle(g_calThread); g_calThread = nullptr; }   // (the last run's, long finished)
    HANDLE h = CreateThread(nullptr, 0, CalibrateProc, ts, 0, nullptr);
    if (h) g_calThread = h; else { delete ts; InterlockedExchange(&g_calibrating, 0); g_calStatus = L"Couldn't start"; CalMuteOthers(false); }
}

// ---------------------------------------------------------------- display worker (DDC/CI + WMI + orientation)
struct Mon {
    std::wstring name, detail, gdi; HANDLE phys = nullptr; bool wmi = false, internal = false, ok = false, hasCon = false, wireless = false;
    int cloneOf = -1; LUID adapter{}; UINT32 target = 0; bool hdrOk = false, hdr = false;
    DWORD mn = 0, mx = 100, cur = 50, cmn = 0, cmx = 100, ccur = 50; int orient = 0; RECT rc{};
    bool vcpB = false, vcpC = false;   // fall back to raw VCP codes 0x10 / 0x12 when the high-level API fails
    std::vector<int> inputs; int input = -1;   // VCP 0x60 input sources the monitor lists
    bool canRead = false, sendOnly = false; DWORD lastErr = 0; int state = ST_NO_HANDLE; std::wstring key;   // key: name|adapter|target
};
static std::map<std::wstring, std::vector<int>> w_inputCache;   // capability strings are slow: ask each monitor once
static std::vector<int> ReadInputs(HANDLE phys) {
    std::vector<int> v;
    DWORD len = 0;
    if (!GetCapabilitiesStringLength(phys, &len) || !len || len > 16384) return v;
    std::vector<char> buf(len + 1);
    if (!CapabilitiesRequestAndCapabilitiesReply(phys, buf.data(), len)) return v;
    std::string caps(buf.data());
    for (auto& c : caps) c = (char)toupper((unsigned char)c);
    size_t vcp = caps.find("VCP(");
    size_t p = caps.find("60(", vcp == std::string::npos ? 0 : vcp);
    while (p != std::string::npos && p > 0 && isxdigit((unsigned char)caps[p - 1])) p = caps.find("60(", p + 1);   // a real code, not part of 160(
    if (p == std::string::npos) return v;
    size_t e = caps.find(')', p);
    std::string list = caps.substr(p + 3, e == std::string::npos ? std::string::npos : e - p - 3);
    size_t i = 0;
    while (i < list.size()) {
        while (i < list.size() && !isxdigit((unsigned char)list[i])) i++;
        size_t j = i;
        while (j < list.size() && isxdigit((unsigned char)list[j])) j++;
        if (j > i) v.push_back((int)strtol(list.substr(i, j - i).c_str(), nullptr, 16) & 0xFF);
        i = j;
    }
    return v;
}
static std::vector<Mon> w_mons;
static HANDLE g_bEvent;
static bool g_bEnumReq = false, g_bReadReq = false, g_bQuit = false;
static std::vector<std::pair<std::wstring, int>> g_pwrReq;   // monitor power (DDC/CI 0xD6: 1 on, 4 off), by NAME: a wake re-lists the monitors, and an index-based command for the old list was thrown away
static std::map<std::wstring, int> g_pwrSeen;   // what each monitor said its power is right after Knob set it (1 on; 0 didn't answer)
static std::map<int, int> g_bSets;   // key = index*4 + (0 brightness | 1 contrast | 2 input | 3 power) -> value
static bool g_bRecheckReq = false;   // re-detect only the monitors that failed
static int g_bTryIdx = -1, g_bTryGen = -1;   // "Try anyway": send 20 then 80 to this screen
static int g_bSetGen = 0;
static int w_gen = 0;
static IWbemServices* g_wmi;

static bool WmiConnect() {
    if (g_wmi) return true;
    IWbemLocator* loc = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator, (void**)&loc)) || !loc) return false;
    BSTR ns = SysAllocString(L"ROOT\\WMI");
    HRESULT hr = loc->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &g_wmi);
    SysFreeString(ns);
    loc->Release();
    if (FAILED(hr)) { g_wmi = nullptr; return false; }
    CoSetProxyBlanket(g_wmi, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
    return true;
}
static IWbemClassObject* WmiFirst(const wchar_t* query) {
    if (!WmiConnect()) return nullptr;
    IEnumWbemClassObject* en = nullptr;
    BSTR wql = SysAllocString(L"WQL"), q = SysAllocString(query);
    HRESULT hr = g_wmi->ExecQuery(wql, q, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &en);
    SysFreeString(wql); SysFreeString(q);
    if (FAILED(hr) || !en) return nullptr;
    IWbemClassObject* o = nullptr; ULONG n = 0;
    if (en->Next(3000, 1, &o, &n) != S_OK || !n) o = nullptr;
    en->Release();
    return o;
}
static bool WmiGet(int& out) {
    IWbemClassObject* o = WmiFirst(L"SELECT CurrentBrightness FROM WmiMonitorBrightness WHERE Active=TRUE");
    if (!o) return false;
    VARIANT v; VariantInit(&v);
    bool ok = false;
    if (SUCCEEDED(o->Get(L"CurrentBrightness", 0, &v, nullptr, nullptr))) {
        if (v.vt == VT_UI1) { out = v.bVal; ok = true; }
        else if (v.vt == VT_I4) { out = v.lVal; ok = true; }
    }
    VariantClear(&v);
    o->Release();
    return ok;
}
static bool WmiSet(int pct) {
    IWbemClassObject* o = WmiFirst(L"SELECT * FROM WmiMonitorBrightnessMethods WHERE Active=TRUE");
    if (!o) return false;
    bool ok = false;
    VARIANT path; VariantInit(&path);
    IWbemClassObject *cls = nullptr, *inDef = nullptr, *in = nullptr;
    BSTR clsName = SysAllocString(L"WmiMonitorBrightnessMethods"), meth = SysAllocString(L"WmiSetBrightness");
    if (SUCCEEDED(o->Get(L"__PATH", 0, &path, nullptr, nullptr)) && path.vt == VT_BSTR &&
        SUCCEEDED(g_wmi->GetObject(clsName, 0, nullptr, &cls, nullptr)) &&
        SUCCEEDED(cls->GetMethod(L"WmiSetBrightness", 0, &inDef, nullptr)) && inDef &&
        SUCCEEDED(inDef->SpawnInstance(0, &in))) {
        VARIANT t; VariantInit(&t); t.vt = VT_I4; t.lVal = 0;
        VARIANT b; VariantInit(&b); b.vt = VT_UI1; b.bVal = (BYTE)pct;
        in->Put(L"Timeout", 0, &t, 0);
        in->Put(L"Brightness", 0, &b, 0);
        ok = SUCCEEDED(g_wmi->ExecMethod(path.bstrVal, meth, 0, nullptr, in, nullptr, nullptr));
    }
    SysFreeString(clsName); SysFreeString(meth);
    VariantClear(&path);
    if (in) in->Release();
    if (inDef) inDef->Release();
    if (cls) cls->Release();
    o->Release();
    return ok;
}

struct DcName { std::wstring friendly, tech; bool internal; LUID adapter; UINT32 target; bool hdrOk, hdr; bool wireless = false; };
static std::map<std::wstring, std::vector<DcName>> QueryDisplayNames() {   // GDI source -> its screens (more than one when duplicated)
    std::map<std::wstring, std::vector<DcName>> r;
    UINT32 np = 0, nm = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS) return r;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(np);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(nm);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths.data(), &nm, modes.data(), nullptr) != ERROR_SUCCESS) return r;
    for (UINT32 i = 0; i < np; i++) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME src = {};
        src.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME; src.header.size = sizeof(src);
        src.header.adapterId = paths[i].sourceInfo.adapterId; src.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&src.header) != ERROR_SUCCESS) continue;
        DISPLAYCONFIG_TARGET_DEVICE_NAME tgt = {};
        tgt.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME; tgt.header.size = sizeof(tgt);
        tgt.header.adapterId = paths[i].targetInfo.adapterId; tgt.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&tgt.header) != ERROR_SUCCESS) continue;
        auto t = tgt.outputTechnology;
        bool internal = t == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL || t == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED ||
                        t == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED || t == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS;
        const wchar_t* tech = L"";
        switch (t) {
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI: tech = L"HDMI"; break;
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EXTERNAL: tech = L"DisplayPort"; break;
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DVI: tech = L"DVI"; break;
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HD15: tech = L"VGA"; break;
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_MIRACAST: tech = L"Wireless"; break;
        default: if (internal) tech = L"Laptop panel"; break;
        }
        DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO ac = {};   // HDR: can this screen do it, is it on
        ac.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO; ac.header.size = sizeof(ac);
        ac.header.adapterId = paths[i].targetInfo.adapterId; ac.header.id = paths[i].targetInfo.id;
        bool hdrOk = false, hdr = false;
        if (DisplayConfigGetDeviceInfo(&ac.header) == ERROR_SUCCESS) { hdrOk = ac.advancedColorSupported && !ac.advancedColorForceDisabled && !ac.wideColorEnforced; hdr = hdrOk && ac.advancedColorEnabled; }
        r[src.viewGdiDeviceName].push_back({tgt.monitorFriendlyDeviceName, tech, internal, paths[i].targetInfo.adapterId, paths[i].targetInfo.id, hdrOk, hdr, t == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_MIRACAST});
    }
    return r;
}

static BOOL CALLBACK EnumMonProc(HMONITOR h, HDC, LPRECT, LPARAM l) { ((std::vector<HMONITOR>*)l)->push_back(h); return TRUE; }

static std::wstring DdcFile(const wchar_t* name) {   // %LOCALAPPDATA%\Knob\<name>
    wchar_t p[MAX_PATH] = {};
    SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, p);
    std::wstring d = std::wstring(p) + L"\\Knob";
    CreateDirectoryW(d.c_str(), nullptr);
    return d + L"\\" + name;
}
static void LogLine(const wchar_t* tag, const wchar_t* buf) {   // one line in knob-log.txt: time, area, what happened
    // the everyday lines (frames, flyouts showing and hiding, each display command, player status) only in the detailed log;
    // errors, updates and what Knob decided are always written
    bool detail = !wcscmp(tag, L"FLY") || !wcscmp(tag, L"PV") || !wcscmp(tag, L"DDC") || !wcscmp(tag, L"MEDIA") || !wcscmp(tag, L"COVER");
    if (detail && !g_diagLog && !g_logArg && !IsDebuggerPresent() && !wcsstr(buf, L"FAIL") && !wcsstr(buf, L"rror") && !wcsstr(buf, L"COULDN'T") && !wcsstr(buf, L"failed")) return;
    static CRITICAL_SECTION cs; static bool init = false;
    if (!init) { InitializeCriticalSection(&cs); init = true; }
    SYSTEMTIME t; GetLocalTime(&t);
    wchar_t line[800]; _snwprintf(line, 799, L"%02d:%02d:%02d.%03d  %-5s %s\r\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, tag, buf); line[799] = 0;
    char u8[2600]; int n = WideCharToMultiByte(CP_UTF8, 0, line, -1, u8, sizeof(u8), nullptr, nullptr);
    if (n <= 1) return;
    EnterCriticalSection(&cs);
    std::wstring f = DdcFile(L"knob-log.txt");
    HANDLE h = CreateFileW(f.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER sz; if (GetFileSizeEx(h, &sz) && sz.QuadPart > 600000) { SetFilePointer(h, 0, nullptr, FILE_BEGIN); SetEndOfFile(h); }   // keep it small: start over
        DWORD w; WriteFile(h, u8, n - 1, &w, nullptr); CloseHandle(h);
    }
    LeaveCriticalSection(&cs);
}
static void KLog(const wchar_t* tag, const wchar_t* fmt, ...) {
    wchar_t buf[600]; va_list ap; va_start(ap, fmt); _vsnwprintf(buf, 599, fmt, ap); va_end(ap); buf[599] = 0;
    LogLine(tag, buf);
}
static void DdcLog(const wchar_t* fmt, ...) {   // one line per display call: what was asked, whether it worked, Windows' error code
    wchar_t buf[600]; va_list ap; va_start(ap, fmt); _vsnwprintf(buf, 599, fmt, ap); va_end(ap); buf[599] = 0;
    LogLine(L"DDC", buf);
}
static bool RawVcp(HANDLE p, BYTE code, DWORD& cur, DWORD& mx, DWORD& err) {   // a raw VCP read with paced retries on errors that can clear
    static const int waits[3] = {100, 300, 1000};
    for (int i = 0;; i++) {
        SetLastError(0);
        DWORD c = 0, m = 0;
        if (GetVCPFeatureAndVCPFeatureReply(p, code, nullptr, &c, &m) && m > 0) { cur = c; mx = m; err = 0; return true; }
        err = GetLastError();
        if (i >= 3) return false;
        bool again = err == 0xC0262582 || err == 0xC0262583 || err == 0xC0262585 || err == 0xC0262588 || (err >= 0xC0262589 && err <= 0xC026258B) || err == 0xC02625D8 || err == 1460 || err == 0;
        if (!again) return false;   // not supported, handle gone, driver refusing: waiting won't help
        Sleep(waits[i]);
    }
}
static void ReadPhys(Mon& m) {   // brightness, contrast and inputs of one physical screen
    if (m.internal || !m.phys) { if (!m.phys && !m.internal) m.state = ST_NO_HANDLE; return; }
    DWORD a = 0, b = 0, c = 0, err = 0;
    m.canRead = false; m.lastErr = 0;
    SetLastError(0);
    bool ok = GetMonitorBrightness(m.phys, &a, &b, &c);
    if (!ok) { err = GetLastError(); Sleep(60); ok = GetMonitorBrightness(m.phys, &a, &b, &c); if (!ok) err = GetLastError(); }
    DdcLog(L"%s  read brightness (high-level): %s  err=0x%08X  min=%u cur=%u max=%u", m.name.c_str(), ok ? L"ok" : L"FAILED", ok ? 0 : (unsigned)err, a, b, c);
    if (ok && c > a) { m.mn = a; m.cur = b; m.mx = c; m.ok = true; m.canRead = true; m.vcpB = false; }
    if (!m.canRead) {   // many monitors only answer raw VCP requests (what PowerToys uses)
        DWORD cur = 0, mx = 0;
        bool rv = RawVcp(m.phys, 0x10, cur, mx, err);
        DdcLog(L"%s  read brightness (raw VCP 0x10): %s  err=0x%08X  cur=%u max=%u", m.name.c_str(), rv ? L"ok" : L"FAILED", (unsigned)err, cur, mx);
        if (rv) { m.mn = 0; m.cur = cur; m.mx = mx; m.ok = true; m.canRead = true; m.vcpB = true; }
        else m.lastErr = err;
    }
    if (m.canRead) {
        m.state = ST_OK; m.lastErr = 0;
        EnterCriticalSection(&g_bcs); if (g_ddcWorked.insert(m.name).second) g_ddcDirty = true; LeaveCriticalSection(&g_bcs);
    } else {
        DWORD e = m.lastErr;
        m.state = e == 0x1F ? ST_DRIVER_REFUSED : (e == 0xC0262580 || e == 0xC0262581 || e == 0xC0262584) ? ST_NO_ANSWER : (e == 0xC026258C || e == 0xC026258D) ? ST_NO_HANDLE : ST_GARBLED;
        bool on; EnterCriticalSection(&g_bcs); on = g_sendOnly.count(m.key) > 0; LeaveCriticalSection(&g_bcs);
        if (on) { m.sendOnly = true; m.ok = true; m.mn = 0; m.mx = 100; m.cur = 50; m.vcpB = true; m.state = ST_SENDONLY; }   // the user confirmed that commands get through
    }
    if (m.canRead || m.sendOnly) {   // input sources (HDMI / DisplayPort / USB-C), asked once per monitor
        auto ic = w_inputCache.find(m.name + m.gdi);
        if (ic == w_inputCache.end()) ic = w_inputCache.emplace(m.name + m.gdi, ReadInputs(m.phys)).first;
        m.inputs = ic->second;
        if (m.inputs.size() >= 2) { DWORD cur = 0, mx = 0; if (GetVCPFeatureAndVCPFeatureReply(m.phys, 0x60, nullptr, &cur, &mx)) m.input = (int)(cur & 0xFF); }
        else m.inputs.clear();
    }
    DWORD ca = 0, cb = 0, ccx = 0, cerr = 0;
    SetLastError(0);
    bool cok = GetMonitorContrast(m.phys, &ca, &cb, &ccx) != 0;
    DdcLog(L"%s  read contrast (high-level): %s  err=0x%08X  min=%u cur=%u max=%u", m.name.c_str(), cok ? L"ok" : L"FAILED", cok ? 0 : (unsigned)GetLastError(), ca, cb, ccx);
    if (cok && ccx > ca) { m.cmn = ca; m.ccur = cb; m.cmx = ccx; m.hasCon = true; m.vcpC = false; }
    else if (m.canRead || m.hasCon) {
        DWORD cur = 0, mx = 0;
        bool rv = RawVcp(m.phys, 0x12, cur, mx, cerr);
        DdcLog(L"%s  read contrast (raw VCP 0x12): %s  err=0x%08X  cur=%u max=%u", m.name.c_str(), rv ? L"ok" : L"FAILED", (unsigned)cerr, cur, mx);
        if (rv) { m.cmn = 0; m.ccur = cur; m.cmx = mx; m.hasCon = true; m.vcpC = true; }
        else {   // reads fail but the monitor may still list contrast as a feature: show it, 0-100, starting at the middle
            DWORD caps = 0, temps = 0;
            bool gc = GetMonitorCapabilities(m.phys, &caps, &temps) != 0;
            DdcLog(L"%s  capabilities flags: %s  caps=0x%X (contrast bit %s)", m.name.c_str(), gc ? L"ok" : L"FAILED", caps, (caps & MC_CAPS_CONTRAST) ? L"set" : L"not set");
            if (gc && (caps & MC_CAPS_CONTRAST)) { m.cmn = 0; m.ccur = 50; m.cmx = 100; m.hasCon = true; m.vcpC = false; }
        }
    }
}
// The first look at the screens comes in two parts when there's a built-in screen: the list and the built-in screen's level
// (WMI, fast) go to the panel at once; the external monitors' DDC/CI checks (slow, with retries on some hubs) follow one by one,
// with brightness changes still served in between, and the list is sent again when they're done.
static bool w_physPending = false;
static void WorkerEnum(bool deferPhys = false) {
    w_physPending = false;
    for (auto& m : w_mons) if (m.phys) DestroyPhysicalMonitor(m.phys);
    w_mons.clear();
    auto names = QueryDisplayNames();
    std::vector<HMONITOR> hms;
    EnumDisplayMonitors(nullptr, nullptr, EnumMonProc, (LPARAM)&hms);
    for (HMONITOR h : hms) {
        MONITORINFOEXW mi = {}; mi.cbSize = sizeof(mi);
        GetMonitorInfoW(h, &mi);
        int orient = 0;
        { DEVMODEW dm = {}; dm.dmSize = sizeof(dm); if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) orient = (int)dm.dmDisplayOrientation; }
        auto it = names.find(mi.szDevice);
        std::vector<DcName> nm; if (it != names.end()) nm = it->second;
        bool anyInternal = false; for (auto& kv : names) for (auto& d : kv.second) if (d.internal) anyInternal = true;
        auto readPhys = [&](Mon& m) {
            if (m.wireless) { m.state = ST_NO_HANDLE; DdcLog(L"%s  wireless: no DDC/CI over Wi-Fi, not asked", m.name.c_str()); return; }   // DDC/CI can't travel over Wi-Fi: never opened, asked or retried
            if (deferPhys && anyInternal && !m.internal) { m.state = ST_CHECKING; w_physPending = true; return; }   // later, after the built-in screen is out
            ReadPhys(m);
        };
        auto setKey = [&](Mon& m) { wchar_t kb[64]; swprintf(kb, 64, L"|%08lx%08lx|%u", (unsigned long)m.adapter.HighPart, (unsigned long)m.adapter.LowPart, (unsigned)m.target); m.key = m.name + kb; };
        auto makeMon = [&](size_t k) {   // screen k of this source (k > 0: it shows the same picture as screen 0)
            Mon m;
            m.gdi = mi.szDevice; m.rc = mi.rcMonitor; m.orient = orient;
            if (k < nm.size()) { m.name = nm[k].friendly; m.internal = nm[k].internal; m.detail = nm[k].tech; m.adapter = nm[k].adapter; m.target = nm[k].target; m.hdrOk = nm[k].hdrOk; m.hdr = nm[k].hdr; m.wireless = nm[k].wireless; }
            return m;
        };
        size_t first = w_mons.size();
        DWORD np = 0;
        std::vector<PHYSICAL_MONITOR> pm;
        if (GetNumberOfPhysicalMonitorsFromHMONITOR(h, &np) && np) { pm.resize(np); if (!GetPhysicalMonitorsFromHMONITOR(h, np, pm.data())) pm.clear(); }
        size_t count = std::max<size_t>(1, std::max(pm.size(), nm.size()));
        for (size_t k = 0; k < count; k++) {
            Mon m = makeMon(k);
            if (k < pm.size()) {
                m.phys = pm[k].hPhysicalMonitor;
                if (m.name.empty() && !m.internal) m.name = pm[k].szPhysicalMonitorDescription;
                setKey(m);
                readPhys(m);
            }
            if (m.name.empty()) m.name = m.internal ? L"Built-in display" : L"Display";
            setKey(m);
            if (k > 0) m.cloneOf = (int)first;
            w_mons.push_back(m);
        }
    }
    int cand = -1;
    for (int i = 0; i < (int)w_mons.size(); i++) if (!w_mons[i].ok && w_mons[i].internal && !w_mons[i].wireless) { cand = i; break; }
    if (cand < 0) for (int i = 0; i < (int)w_mons.size(); i++) if (!w_mons[i].ok && !w_mons[i].wireless) { cand = i; break; }
    int v = 0;
    if (cand >= 0 && WmiGet(v)) {
        auto& m = w_mons[cand];
        m.wmi = true; m.ok = true; m.canRead = true; m.state = ST_OK; m.mn = 0; m.mx = 100; m.cur = v;
        if (m.name == L"Display") m.name = L"Built-in display";
        if (m.detail.empty()) m.detail = L"Laptop panel";
    }
}
static bool WorkerPhysNext() {   // the next external monitor still waiting for its first DDC/CI look; false when none is left
    for (auto& m : w_mons) if (m.phys && !m.internal && !m.wmi && !m.wireless && m.state == ST_CHECKING && !m.ok) { ReadPhys(m); if (m.state == ST_CHECKING) m.state = ST_NO_ANSWER; return true; }
    return false;
}
static void WorkerRead() {
    for (auto& m : w_mons) {
        if (!m.ok) continue;
        if (m.wmi) { int v; if (WmiGet(v)) m.cur = v; }
        else if (m.phys) {
            DWORD a, b, c;
            if (m.sendOnly) {}   // can't be read: asking would only waste bus time
            else if (m.vcpB) { DWORD cur, mx; if (GetVCPFeatureAndVCPFeatureReply(m.phys, 0x10, nullptr, &cur, &mx) && mx) { m.cur = cur; m.mx = mx; } }
            else if (GetMonitorBrightness(m.phys, &a, &b, &c) && c > a) { m.mn = a; m.cur = b; m.mx = c; }
            if (m.hasCon) {
                if (m.vcpC) { DWORD cur, mx; if (GetVCPFeatureAndVCPFeatureReply(m.phys, 0x12, nullptr, &cur, &mx) && mx) { m.ccur = cur; m.cmx = mx; } }
                else if (GetMonitorContrast(m.phys, &a, &b, &c) && c > a) { m.cmn = a; m.ccur = b; m.cmx = c; }
            }
        }
    }
}
static int Pct(DWORD mn, DWORD mx, DWORD cur) { return mx > mn ? (int)lround((double)(cur - mn) * 100.0 / (mx - mn)) : 0; }
static void WorkerPost(bool fromEnum, bool partial = false) {
    MonMsg* msg = new MonMsg;
    msg->gen = w_gen; msg->fromEnum = fromEnum; msg->partial = partial;
    for (auto& m : w_mons) {
        MonUI u; u.name = m.name; u.detail = m.detail; u.gdi = m.gdi; u.ok = m.ok; u.internal = m.internal;
        u.hasCon = m.hasCon; u.orient = m.orient; u.rc = m.rc;
        u.pct = Pct(m.mn, m.mx, m.cur); u.con = Pct(m.cmn, m.cmx, m.ccur);
        u.inputs = m.inputs; u.input = m.input;
        u.canRead = m.canRead; u.sendOnly = m.sendOnly; u.state = m.state; u.lastErr = m.lastErr; u.key = m.key; u.canTry = m.phys && !m.internal && !m.wmi && !m.wireless; u.wireless = m.wireless;
        { EnterCriticalSection(&g_bcs); u.worked = g_ddcWorked.count(m.name) > 0; LeaveCriticalSection(&g_bcs); }
        u.cloneOf = m.cloneOf; u.adapter = m.adapter; u.target = m.target; u.hdrOk = m.hdrOk; u.hdr = m.hdr;
        {   // refresh rates offered at the current resolution
            DEVMODEW cur = {}; cur.dmSize = sizeof(cur);
            if (EnumDisplaySettingsW(m.gdi.c_str(), ENUM_CURRENT_SETTINGS, &cur)) {
                u.rate = (int)cur.dmDisplayFrequency;
                std::set<int> rs;
                DEVMODEW dm = {}; dm.dmSize = sizeof(dm);
                for (DWORD i = 0; EnumDisplaySettingsW(m.gdi.c_str(), i, &dm); i++)
                    if (dm.dmPelsWidth == cur.dmPelsWidth && dm.dmPelsHeight == cur.dmPelsHeight && dm.dmBitsPerPel == cur.dmBitsPerPel && dm.dmDisplayFrequency > 1)
                        rs.insert((int)dm.dmDisplayFrequency);
                if (!m.wireless) u.rates.assign(rs.begin(), rs.end());   // a wireless screen gets a stream at the rate the receiver sets: a choice here changes nothing, so no dropdown
            }
        }
        msg->mons.push_back(u);
    }
    if (!g_hwnd || !PostMessageW(g_hwnd, WM_APP_MONITORS, 0, (LPARAM)msg)) delete msg;
}
static volatile LONG g_bProbeReq = 0;
static void WorkerProbe() {   // asks every external monitor what it supports and writes ddc-report.txt
    std::wstring out = L"Knob " APP_VERSION L" monitor test\r\n\r\n";
    wchar_t b[400];
    for (auto& m : w_mons) {
        if (m.internal || m.wmi) continue;
        _snwprintf(b, 399, L"=== %s  (%s)  key=%s  handle=%s\r\n", m.name.c_str(), m.detail.c_str(), m.key.c_str(), m.phys ? L"yes" : L"NONE"); out += b;
        if (!m.phys) { out += L"  no physical monitor handle: Windows gave Knob nothing to talk to\r\n\r\n"; continue; }
        DWORD caps = 0, temps = 0; SetLastError(0);
        bool gc = GetMonitorCapabilities(m.phys, &caps, &temps) != 0;
        _snwprintf(b, 399, L"  capability flags: %s  0x%X  (brightness %s, contrast %s)  err=0x%08X\r\n", gc ? L"ok" : L"FAILED", caps, (caps & MC_CAPS_BRIGHTNESS) ? L"yes" : L"no", (caps & MC_CAPS_CONTRAST) ? L"yes" : L"no", gc ? 0 : (unsigned)GetLastError()); out += b;
        DWORD len = 0; SetLastError(0);
        if (GetCapabilitiesStringLength(m.phys, &len) && len > 0 && len < 8192) {
            std::string cs(len, '\0');
            if (CapabilitiesRequestAndCapabilitiesReply(m.phys, &cs[0], len)) { std::wstring w(cs.begin(), cs.end()); out += L"  capabilities string: "; out += w; out += L"\r\n"; }
            else { _snwprintf(b, 399, L"  capabilities string: read FAILED  err=0x%08X\r\n", (unsigned)GetLastError()); out += b; }
        } else { _snwprintf(b, 399, L"  capabilities string: not available  err=0x%08X\r\n", (unsigned)GetLastError()); out += b; }
        static const struct { BYTE c; const wchar_t* n; } V[] = {{0x10, L"brightness"}, {0x12, L"contrast"}, {0x14, L"colour preset"}, {0x16, L"red gain"}, {0x18, L"green gain"}, {0x1A, L"blue gain"},
            {0x60, L"input source"}, {0x62, L"speaker volume"}, {0x8D, L"audio mute"}, {0xD6, L"power mode"}, {0xDC, L"display mode"}, {0xDF, L"VCP version"}, {0xC0, L"usage hours"}, {0xC8, L"controller"}, {0xCA, L"OSD"}};
        DWORD c10 = 0, c12 = 0; bool ok10 = false, ok12 = false;
        for (auto& v : V) {
            DWORD cur = 0, mx = 0, ty = 0; SetLastError(0);
            bool r = GetVCPFeatureAndVCPFeatureReply(m.phys, v.c, (LPMC_VCP_CODE_TYPE)&ty, &cur, &mx) != 0;
            DWORD e = r ? 0 : GetLastError();
            _snwprintf(b, 399, L"  VCP 0x%02X %-14s %s  cur=%u max=%u  err=0x%08X\r\n", v.c, v.n, r ? L"ok    " : L"FAILED", cur, mx, (unsigned)e); out += b;
            if (v.c == 0x10 && r) { ok10 = true; c10 = cur; }
            if (v.c == 0x12 && r) { ok12 = true; c12 = cur; }
            Sleep(60);
        }
        if (ok10) { SetLastError(0); BOOL r = SetVCPFeature(m.phys, 0x10, c10); _snwprintf(b, 399, L"  write test, brightness set to its own value %u: %s  err=0x%08X\r\n", c10, r ? L"ok" : L"FAILED", r ? 0 : (unsigned)GetLastError()); out += b; }
        if (ok12) { SetLastError(0); BOOL r = SetVCPFeature(m.phys, 0x12, c12); _snwprintf(b, 399, L"  write test, contrast set to its own value %u: %s  err=0x%08X\r\n", c12, r ? L"ok" : L"FAILED", r ? 0 : (unsigned)GetLastError()); out += b; }
        out += L"\r\n";
    }
    if (out.find(L"===") == std::wstring::npos) out += L"No external monitors were found.\r\n";
    char* u8 = nullptr; int n = WideCharToMultiByte(CP_UTF8, 0, out.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (n > 1 && (u8 = (char*)malloc(n))) {
        WideCharToMultiByte(CP_UTF8, 0, out.c_str(), -1, u8, n, nullptr, nullptr);
        HANDLE h = CreateFileW(DdcFile(L"ddc-report.txt").c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(h, u8, n - 1, &w, nullptr); CloseHandle(h); }
        free(u8);
    }
    if (g_hwnd) PostMessageW(g_hwnd, WM_APP_DDCREPORT, 0, 0);
}
static DWORD WINAPI BrightProc(LPVOID) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
        WaitForSingleObject(g_bEvent, INFINITE);
        EnterCriticalSection(&g_bcs);
        bool en = g_bEnumReq, rd = g_bReadReq, quit = g_bQuit, rc = g_bRecheckReq;
        std::map<int, int> sets; sets.swap(g_bSets);
        std::vector<std::pair<std::wstring, int>> pwr; pwr.swap(g_pwrReq);
        int setGen = g_bSetGen, tryIdx = g_bTryIdx, tryGen = g_bTryGen;
        g_bEnumReq = g_bReadReq = g_bRecheckReq = false; g_bTryIdx = -1;
        LeaveCriticalSection(&g_bcs);
        if (quit) break;
        if (en) { WorkerEnum(true); w_gen++; WorkerPost(true, w_physPending); rc = false; }
        if (rc) {   // a monitor that didn't answer yet (hub waking, late DDC/CI): ask the failing ones again, nothing else
            bool stale = false;
            for (auto& m : w_mons) {
                if (m.ok || m.internal || !m.phys || m.wmi || m.wireless) continue;
                ReadPhys(m);
                if (!m.ok && (m.lastErr == 0xC026258C || m.lastErr == 0xC026258D)) stale = true;
            }
            if (stale) { WorkerEnum(); w_gen++; WorkerPost(true); }
            else WorkerPost(false);
        }
        for (auto& pq : pwr) {   // power, by name, on whatever the monitor list is now; then ask the monitor what it is
            bool found = false;
            for (auto& m : w_mons) {
                if (m.name != pq.first || !m.phys || m.wireless) continue;
                found = true;
                SetLastError(0); BOOL sok = SetVCPFeature(m.phys, 0xD6, (DWORD)pq.second); DWORD se = sok ? 0 : GetLastError();
                Sleep(60);
                DWORD cur = 0, mx = 0; BOOL rok = GetVCPFeatureAndVCPFeatureReply(m.phys, 0xD6, nullptr, &cur, &mx);
                DdcLog(L"%s  SET power %s: %s  err=0x%08X  · now reports %s", m.name.c_str(), pq.second == 1 ? L"on" : L"off", sok ? L"ok" : L"FAILED", (unsigned)se,
                       !rok ? L"nothing (no answer)" : cur == 1 ? L"on" : L"off/standby");
                EnterCriticalSection(&g_bcs); g_pwrSeen[pq.first] = rok ? (int)cur : 0; LeaveCriticalSection(&g_bcs);
            }
            if (!found) DdcLog(L"%s  SET power %s: monitor not in the list right now", pq.first.c_str(), pq.second == 1 ? L"on" : L"off");
        }
        if (setGen == w_gen) {
            for (auto& kv : sets) {
                int idx = kv.first / 4, type = kv.first % 4;
                if (idx < 0 || idx >= (int)w_mons.size()) continue;
                auto& m = w_mons[idx];
                if (type == 2) { if (m.phys && SetVCPFeature(m.phys, 0x60, (DWORD)kv.second)) m.input = kv.second; continue; }   // switch input
                if (!m.ok) continue;
                int pct = std::max(0, std::min(100, kv.second));
                if (type == 0) {
                    if (m.wmi) WmiSet(pct);
                    else if (m.phys) {
                        DWORD val = m.mn + (DWORD)lround((double)pct * (m.mx - m.mn) / 100.0);
                        SetLastError(0);
                        BOOL sok = m.vcpB ? SetVCPFeature(m.phys, 0x10, val) : SetMonitorBrightness(m.phys, val);
                        DdcLog(L"%s  SET brightness %u via %s: %s  err=0x%08X", m.name.c_str(), (unsigned)val, m.vcpB ? L"raw VCP" : L"high-level", sok ? L"ok" : L"FAILED", sok ? 0 : (unsigned)GetLastError());
                        if (sok) m.cur = val;
                    }
                } else if (m.hasCon && m.phys) {
                    DWORD val = m.cmn + (DWORD)lround((double)pct * (m.cmx - m.cmn) / 100.0);
                    SetLastError(0);
                    BOOL sok = m.vcpC ? SetVCPFeature(m.phys, 0x12, val) : SetMonitorContrast(m.phys, val);
                    DdcLog(L"%s  SET contrast %u via %s: %s  err=0x%08X", m.name.c_str(), (unsigned)val, m.vcpC ? L"raw VCP" : L"high-level", sok ? L"ok" : L"FAILED", sok ? 0 : (unsigned)GetLastError());
                    if (sok) m.ccur = val;
                }
            }
        }
        if (tryIdx >= 0 && tryGen == w_gen && tryIdx < (int)w_mons.size() && w_mons[tryIdx].phys) {   // "Try anyway": dim, wait, brighten, the user watches the screen
            HANDLE p = w_mons[tryIdx].phys;
            bool a = SetVCPFeature(p, 0x10, 20) != 0;
            Sleep(1500);
            bool b = SetVCPFeature(p, 0x10, 80) != 0;
            if (g_hwnd) PostMessageW(g_hwnd, WM_APP_DDCTRY, (WPARAM)tryIdx, (a || b) ? 1 : 0);
        }
        if (InterlockedExchange(&g_bProbeReq, 0)) WorkerProbe();
        if (rd && !en && !rc) { WorkerRead(); WorkerPost(false); }
        if (w_physPending) {   // one external monitor's first look per turn, so a brightness change waiting in between isn't held up
            if (WorkerPhysNext()) SetEvent(g_bEvent);
            else { w_physPending = false; for (auto& m : w_mons) if (m.wmi) { int v; if (WmiGet(v)) m.cur = v; } WorkerPost(true); }   // the built-in level read fresh: it may have moved meanwhile
        }
    }
    for (auto& m : w_mons) if (m.phys) DestroyPhysicalMonitor(m.phys);
    if (g_wmi) g_wmi->Release();
    CoUninitialize();
    return 0;
}
static void BrightRequest(bool enumReq, bool readReq) {
    EnterCriticalSection(&g_bcs);
    if (enumReq) g_bEnumReq = true;
    if (readReq) g_bReadReq = true;
    LeaveCriticalSection(&g_bcs);
    SetEvent(g_bEvent);
}
static void BrightRecheck() {
    EnterCriticalSection(&g_bcs); g_bRecheckReq = true; LeaveCriticalSection(&g_bcs);
    SetEvent(g_bEvent);
}
static std::wstring g_tryKey; static int g_tryPhase = 0;   // "Try anyway" on one screen: 1 watching, 2 asking, 3 nothing changed
static bool g_ddcArm = false;                               // the next enumeration may start the re-checks
static bool g_ddcWait = false;                              // display-change re-checks are pending: failing screens read "Checking…"
static int g_ddcStep = 0;
static void DdcTryStart(int idx) {
    if (idx < 0 || idx >= (int)g_mons.size()) return;
    g_tryKey = g_mons[idx].key; g_tryPhase = 1;
    EnterCriticalSection(&g_bcs); g_bTryIdx = idx; g_bTryGen = g_monGen; LeaveCriticalSection(&g_bcs);
    SetEvent(g_bEvent);
}
static void DdcRearm(HWND h) {   // a display change starts the re-check schedule over; the first enumeration decides whether it is needed
    KillTimer(h, TIMER_DDCRECHECK); g_ddcStep = 0; g_ddcWait = false; g_tryPhase = 0; g_tryKey.clear(); g_ddcArm = true;
}
// The last levels Knob set itself, each with its time. The change event that follows one of them isn't a key, so it's ignored, but
// only once and only for a moment: going up and back down passes the same levels again, and those are real key presses.
static DWORD g_briOwnT = 0; static int g_briOwnVals[8] = {-1, -1, -1, -1, -1, -1, -1, -1}; static DWORD g_briOwnTs[8] = {}; static unsigned g_briOwnN = 0;
static bool BriIsOwn(int v) {
    DWORD now = GetTickCount();
    for (int i = 0; i < 8; i++) if (g_briOwnVals[i] == v && now - g_briOwnTs[i] < 1000) { g_briOwnVals[i] = -1; return true; }
    return false;
}   // Knob itself just set a brightness: the laptop's change event that follows isn't a key
static void MonSet(int idx, int type, int pct, bool remember = true) {   // remember = false: a temporary value (Turn off displays' 0) that must never come back after a wake
    if (type == 0) { g_briOwnT = GetTickCount(); unsigned k = g_briOwnN++ % 8; g_briOwnVals[k] = pct; g_briOwnTs[k] = g_briOwnT; }
    if (remember && idx >= 0 && idx < (int)g_mons.size()) {
        const MonUI& m = g_mons[idx];
        auto& lm = g_lastMon[m.name];
        lm.first = type == 0 ? pct : m.pct;
        lm.second = type == 1 ? pct : (m.hasCon ? m.con : -1);
    }
    EnterCriticalSection(&g_bcs);
    g_bSets[idx * 4 + type] = pct;
    g_bSetGen = g_monGen;
    LeaveCriticalSection(&g_bcs);
    SetEvent(g_bEvent);
}

static void SetMonitorPower(int idx, bool on) {   // the monitor's own screen-off command; the PC and the other screens carry on
    if (idx < 0 || idx >= (int)g_mons.size()) return;
    EnterCriticalSection(&g_bcs); g_pwrReq.push_back({g_mons[idx].name, on ? 1 : 4}); LeaveCriticalSection(&g_bcs);
    SetEvent(g_bEvent);
}
static void SetMonitorInput(int idx, int code) {
    if (idx < 0 || idx >= (int)g_mons.size()) return;
    g_mons[idx].input = code;
    EnterCriticalSection(&g_bcs);
    g_bSets[idx * 4 + 2] = code;
    g_bSetGen = g_monGen;
    LeaveCriticalSection(&g_bcs);
    SetEvent(g_bEvent);
}
static void SetRefreshRate(int idx, int hz) {
    if (idx < 0 || idx >= (int)g_mons.size()) return;
    DEVMODEW dm = {}; dm.dmSize = sizeof(dm);
    if (!EnumDisplaySettingsW(g_mons[idx].gdi.c_str(), ENUM_CURRENT_SETTINGS, &dm)) return;
    dm.dmDisplayFrequency = (DWORD)hz;
    dm.dmFields = DM_DISPLAYFREQUENCY | DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
    if (ChangeDisplaySettingsExW(g_mons[idx].gdi.c_str(), &dm, nullptr, CDS_UPDATEREGISTRY, nullptr) == DISP_CHANGE_SUCCESSFUL)
        g_mons[idx].rate = hz;
}
static std::wstring InputName(int code, const std::vector<int>& all) {
    auto has = [&](int c) { return std::find(all.begin(), all.end(), c) != all.end(); };
    switch (code) {
    case 0x01: return L"VGA"; case 0x02: return L"VGA 2"; case 0x03: return L"DVI"; case 0x04: return L"DVI 2";
    case 0x0F: return has(0x10) ? L"DisplayPort 1" : L"DisplayPort"; case 0x10: return L"DisplayPort 2";
    case 0x11: return has(0x12) ? L"HDMI 1" : L"HDMI"; case 0x12: return L"HDMI 2"; case 0x13: return L"HDMI 3";
    case 0x1B: case 0x19: return L"USB-C";
    default: { wchar_t b[24]; swprintf(b, 24, L"Input %02X", code); return b; }
    }
}
static std::vector<std::pair<std::wstring, std::wstring>> HkInputOpts() {   // "Switch input": every screen's inputs as (label, param "name|code")
    std::vector<std::pair<std::wstring, std::wstring>> o;
    for (auto& m : g_mons) for (int c : m.inputs) {
        wchar_t hx[8]; swprintf(hx, 8, L"%02X", c);
        o.push_back({m.name + L" \u00B7 " + InputName(c, m.inputs), m.name + L"|" + hx});
    }
    return o;
}
static std::wstring HkInputLabel(const std::wstring& param) {   // the saved choice, readable even while that screen isn't connected
    size_t b = param.rfind(L'|'); if (b == std::wstring::npos) return param;
    int c = (int)wcstol(param.c_str() + b + 1, nullptr, 16);
    for (auto& m : g_mons) if (m.name == param.substr(0, b)) return m.name + L" \u00B7 " + InputName(c, m.inputs);
    return param.substr(0, b) + L" \u00B7 " + InputName(c, {});
}
static void SetOrientation(int idx, int orient) {
    if (idx < 0 || idx >= (int)g_mons.size()) return;
    DEVMODEW dm = {}; dm.dmSize = sizeof(dm);
    if (!EnumDisplaySettingsW(g_mons[idx].gdi.c_str(), ENUM_CURRENT_SETTINGS, &dm)) return;
    bool wasPortrait = (dm.dmDisplayOrientation % 2) == 1, nowPortrait = (orient % 2) == 1;
    if (wasPortrait != nowPortrait) std::swap(dm.dmPelsWidth, dm.dmPelsHeight);
    dm.dmDisplayOrientation = orient;
    dm.dmFields = DM_DISPLAYORIENTATION | DM_PELSWIDTH | DM_PELSHEIGHT;
    if (ChangeDisplaySettingsExW(g_mons[idx].gdi.c_str(), &dm, nullptr, CDS_UPDATEREGISTRY, nullptr) == DISP_CHANGE_SUCCESSFUL)
        g_mons[idx].orient = orient;
}

// ---- HDR, Extend / Duplicate, night light and "dim further" (per screen)
static bool SetHdr(int idx, bool on) {
    if (idx < 0 || idx >= (int)g_mons.size() || !g_mons[idx].hdrOk) return false;
    DISPLAYCONFIG_SET_ADVANCED_COLOR_STATE st = {};
    st.header.type = DISPLAYCONFIG_DEVICE_INFO_SET_ADVANCED_COLOR_STATE; st.header.size = sizeof(st);
    st.header.adapterId = g_mons[idx].adapter; st.header.id = g_mons[idx].target;
    st.enableAdvancedColor = on ? 1 : 0;
    if (DisplayConfigSetDeviceInfo(&st.header) != ERROR_SUCCESS) return false;
    g_mons[idx].hdr = on;
    return true;
}
static bool KeepDisplayChange() {   // like Windows: keep the new layout, or go back by itself after 15 seconds
    typedef int (WINAPI* PFN_MBT)(HWND, LPCWSTR, LPCWSTR, UINT, WORD, DWORD);
    static auto mbt = (PFN_MBT)(void*)GetProcAddress(GetModuleHandleW(L"user32.dll"), "MessageBoxTimeoutW");
    const wchar_t* t = L"Keep these display settings?\n\nIf you don't answer, the previous settings come back in 15 seconds.";
    int r = mbt ? mbt(nullptr, t, APP_NAME, MB_YESNO | MB_ICONQUESTION | MB_TOPMOST | MB_SETFOREGROUND, 0, 15000)
                : MessageBoxW(nullptr, t, APP_NAME, MB_YESNO | MB_ICONQUESTION | MB_TOPMOST);
    return r == IDYES;
}
static std::wstring g_dispStatus;
static int g_connScreens = 0;   // screens plugged in, including ones switched off by "Only this screen"
struct OffScreen { std::wstring name; bool internal = false; };
static std::vector<OffScreen> g_offScreens;   // plugged in but switched off: listed with their name and a way to bring them back
static void CountScreens() {   // every screen plugged in, active or not
    UINT32 np = 0, nm = 0; g_connScreens = 0; g_offScreens.clear();
    if (GetDisplayConfigBufferSizes(QDC_ALL_PATHS, &np, &nm) != ERROR_SUCCESS) return;
    std::vector<DISPLAYCONFIG_PATH_INFO> p(np); std::vector<DISPLAYCONFIG_MODE_INFO> m(nm);
    if (QueryDisplayConfig(QDC_ALL_PATHS, &np, p.data(), &nm, m.data(), nullptr) != ERROR_SUCCESS) return;
    auto key = [](const DISPLAYCONFIG_PATH_INFO& x) { return ((unsigned long long)x.targetInfo.adapterId.LowPart << 32) ^ x.targetInfo.id ^ ((unsigned long long)x.targetInfo.adapterId.HighPart << 48); };
    std::set<unsigned long long> seen, active;
    for (UINT32 i = 0; i < np; i++) if (p[i].flags & DISPLAYCONFIG_PATH_ACTIVE) active.insert(key(p[i]));
    for (UINT32 i = 0; i < np; i++) {
        if (!p[i].targetInfo.targetAvailable) continue;
        unsigned long long k = key(p[i]);
        if (!seen.insert(k).second) continue;
        if (active.count(k)) continue;
        DISPLAYCONFIG_TARGET_DEVICE_NAME tgt = {};
        tgt.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME; tgt.header.size = sizeof(tgt);
        tgt.header.adapterId = p[i].targetInfo.adapterId; tgt.header.id = p[i].targetInfo.id;
        OffScreen o;
        if (DisplayConfigGetDeviceInfo(&tgt.header) == ERROR_SUCCESS) {
            auto t = tgt.outputTechnology;
            o.internal = t == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL || t == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED ||
                         t == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED || t == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS;
            o.name = tgt.monitorFriendlyDeviceName;
        }
        if (o.name.empty()) o.name = o.internal ? L"Built-in display" : L"Display";
        g_offScreens.push_back(o);
    }
    g_connScreens = (int)seen.size();
}   // shown under the Display tab when Windows refuses a layout
static bool ActivePathState(UINT32& n, bool& cloned) {   // how many screens are on, and whether two of them show the same picture
    UINT32 np = 0, nm = 0; n = 0; cloned = false;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS) return false;
    std::vector<DISPLAYCONFIG_PATH_INFO> p(np); std::vector<DISPLAYCONFIG_MODE_INFO> m(nm);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, p.data(), &nm, m.data(), nullptr) != ERROR_SUCCESS) return false;
    n = np;
    for (UINT32 i = 0; i < np; i++) for (UINT32 j = i + 1; j < np; j++)
        if (p[i].sourceInfo.adapterId.LowPart == p[j].sourceInfo.adapterId.LowPart && p[i].sourceInfo.adapterId.HighPart == p[j].sourceInfo.adapterId.HighPart && p[i].sourceInfo.id == p[j].sourceInfo.id) cloned = true;
    return true;
}
static void RunDisplaySwitch(const wchar_t* arg) {   // Windows' own Win+P switcher: the most reliable way to get Extend / Duplicate back
    wchar_t sys[MAX_PATH]; if (!GetSystemDirectoryW(sys, MAX_PATH)) return;
    std::wstring cmd = L"\"" + std::wstring(sys) + L"\\DisplaySwitch.exe\" " + arg;
    STARTUPINFOW si = {}; si.cb = sizeof(si); PROCESS_INFORMATION pi = {};
    if (CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) { WaitForSingleObject(pi.hProcess, 8000); CloseHandle(pi.hProcess); CloseHandle(pi.hThread); }
}
static void SetDisplayMode(int idx, int dupOf) {   // dupOf -1 = extend, else show the same picture as screen dupOf
    if (idx < 0 || idx >= (int)g_mons.size()) return;
    CountScreens();
    UINT32 np = 0, nm = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS) return;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(np), oldP; std::vector<DISPLAYCONFIG_MODE_INFO> modes(nm), oldM;
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths.data(), &nm, modes.data(), nullptr) != ERROR_SUCCESS) return;
    paths.resize(np); modes.resize(nm); oldP = paths; oldM = modes;
    LONG r;
    g_dispStatus.clear();
    auto findP = [&](const MonUI& m) { for (UINT32 i = 0; i < np; i++) if (paths[i].targetInfo.id == m.target && paths[i].targetInfo.adapterId.LowPart == m.adapter.LowPart && paths[i].targetInfo.adapterId.HighPart == m.adapter.HighPart) return (int)i; return -1; };
    if (dupOf == -1) r = SetDisplayConfig(0, nullptr, 0, nullptr, SDC_APPLY | SDC_TOPOLOGY_EXTEND | SDC_SAVE_TO_DATABASE);
    else if (dupOf == -2) {   // this screen only; the others switch off (Extend brings them back)
        int b = findP(g_mons[idx]);
        if (b < 0) return;
        DISPLAYCONFIG_PATH_INFO one = paths[b];
        r = SetDisplayConfig(1, &one, nm, modes.data(), SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES | SDC_SAVE_TO_DATABASE);
        if (r != ERROR_SUCCESS) { one.sourceInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID; one.targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
                                  r = SetDisplayConfig(1, &one, 0, nullptr, SDC_APPLY | SDC_TOPOLOGY_SUPPLIED | SDC_ALLOW_PATH_ORDER_CHANGES); }
        if (r != ERROR_SUCCESS) r = SetDisplayConfig(0, nullptr, 0, nullptr, SDC_APPLY | (g_mons[idx].internal ? SDC_TOPOLOGY_INTERNAL : SDC_TOPOLOGY_EXTERNAL));
    }
    else if (np == 2 || dupOf == -3) r = SetDisplayConfig(0, nullptr, 0, nullptr, SDC_APPLY | SDC_TOPOLOGY_CLONE | SDC_SAVE_TO_DATABASE);   // two screens: Windows' own Duplicate
    else {
        if (dupOf >= (int)g_mons.size()) return;
        auto find = [&](const MonUI& m) { for (UINT32 i = 0; i < np; i++) if (paths[i].targetInfo.id == m.target && paths[i].targetInfo.adapterId.LowPart == m.adapter.LowPart && paths[i].targetInfo.adapterId.HighPart == m.adapter.HighPart) return (int)i; return -1; };
        int a = find(g_mons[dupOf]), b = find(g_mons[idx]);
        if (a < 0 || b < 0) return;
        paths[b].sourceInfo = paths[a].sourceInfo;   // both screens show the same desktop
        paths[b].targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
        r = SetDisplayConfig(np, paths.data(), nm, modes.data(), SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES | SDC_SAVE_TO_DATABASE);
        if (r != ERROR_SUCCESS) {   // let Windows pick the modes for this topology
            for (auto& pth : paths) { pth.sourceInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID; pth.targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID; }
            r = SetDisplayConfig(np, paths.data(), 0, nullptr, SDC_APPLY | SDC_TOPOLOGY_SUPPLIED | SDC_ALLOW_PATH_ORDER_CHANGES);
        }
    }
    if (dupOf != -2) {   // Extend / Duplicate: check Windows really did it, and if not, ask Windows' own Win+P switcher
        auto done = [&]() { UINT32 n = 0; bool cl = false; if (!ActivePathState(n, cl)) return false; return dupOf == -1 ? (n >= 2 && !cl) : cl; };
        Sleep(400);
        if (r != ERROR_SUCCESS || !done()) {
            RunDisplaySwitch(dupOf == -1 ? L"/extend" : L"/clone"); Sleep(800);
            r = done() ? ERROR_SUCCESS : ERROR_GEN_FAILURE;
        }
    }
    if (r != ERROR_SUCCESS) { g_dispStatus = dupOf == -1 ? L"Windows couldn't extend the screens" : dupOf == -2 ? L"Windows couldn't switch the other screens off" : L"Your graphics card can't show these two screens the same picture"; return; }
    if (!KeepDisplayChange())
        SetDisplayConfig((UINT32)oldP.size(), oldP.data(), (UINT32)oldM.size(), oldM.data(), SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES | SDC_SAVE_TO_DATABASE);
}

static bool HttpGet(const std::wstring& url, std::string& out, const std::wstring& saveTo, DWORD* status, int timeoutMs, const wchar_t* agent = nullptr);
// Night light is Windows' own (as HDR is): Knob turns it on and off exactly as Quick Settings does, through the setting Windows keeps for it,
// and Windows applies it, keeps it after sleep and runs its schedule. Strength and schedule are set in Windows' Night light settings.
// (It's for all screens together, as in Windows.)
static const wchar_t* NL_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\CloudStore\\Store\\DefaultAccount\\Current\\default$windows.data.bluelightreduction.bluelightreductionstate\\windows.data.bluelightreduction.bluelightreductionstate";
static std::vector<BYTE> NlRead() {
    std::vector<BYTE> d; HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, NL_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        DWORD n = 0; if (RegQueryValueExW(k, L"Data", nullptr, nullptr, nullptr, &n) == ERROR_SUCCESS && n) { d.resize(n); if (RegQueryValueExW(k, L"Data", nullptr, nullptr, d.data(), &n) == ERROR_SUCCESS) d.resize(n); else d.clear(); }
        RegCloseKey(k);
    }
    return d;
}
static int WinNight() { auto d = NlRead(); if (d.size() < 24 || (d[18] != 0x13 && d[18] != 0x15)) return -1; return d[18] == 0x15 ? 1 : 0; }   // 1 on, 0 off, -1 unknown
static bool WinNightSet(bool on) {
    auto d = NlRead();
    if (d.size() < 24 || (d[18] != 0x13 && d[18] != 0x15)) { KLog(L"NIGHT", L"Windows' night light setting isn't in the expected form (%d bytes): opening its settings", (int)d.size()); ShellExecuteW(nullptr, L"open", L"ms-settings:nightlight", nullptr, nullptr, SW_SHOWNORMAL); return false; }
    bool cur = d[18] == 0x15; if (cur == on) return true;
    if (on) { d.insert(d.begin() + 23, {0x10, 0x00}); d[18] = 0x15; }   // on: the "enabled" field goes in
    else { d.erase(d.begin() + 23, d.begin() + 25); d[18] = 0x13; }
    for (int i = 10; i < 15; i++) if (d[i] != 0xFF) { d[i]++; break; }   // newer than before, so Windows takes it
    HKEY k; bool ok = false;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, NL_KEY, 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) { ok = RegSetValueExW(k, L"Data", 0, REG_BINARY, d.data(), (DWORD)d.size()) == ERROR_SUCCESS; RegCloseKey(k); }
    KLog(L"NIGHT", L"Windows' night light %s: %s", on ? L"on" : L"off", ok ? L"set" : L"FAILED");
    return ok;
}

// dim further: a dark, click-through layer over one screen, below what the monitor itself can do
static std::map<std::wstring, int> g_dim;           // monitor name -> 0-80 % darker (not saved)
static std::map<std::wstring, HWND> g_dimWnds;
static LRESULT CALLBACK DimProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); FillRect(dc, &ps.rcPaint, (HBRUSH)GetStockObject(BLACK_BRUSH)); EndPaint(h, &ps); return 0; }
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(h, msg, wp, lp);
}
static void ApplyDim() {
    static bool reg = false;
    if (!reg) { WNDCLASSW wc = {}; wc.lpfnWndProc = DimProc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"KnobDim"; RegisterClassW(&wc); reg = true; }
    std::set<std::wstring> want;
    for (auto& m : g_mons) {
        auto it = g_dim.find(m.name);
        if (it == g_dim.end() || it->second <= 0 || m.cloneOf >= 0) continue;
        want.insert(m.name);
        HWND& w = g_dimWnds[m.name];
        if (!w) w = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"KnobDim", L"", WS_POPUP,
                                    0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!w) continue;
        SetLayeredWindowAttributes(w, 0, (BYTE)std::min(230, it->second * 255 / 100), LWA_ALPHA);
        SetWindowPos(w, HWND_TOPMOST, m.rc.left, m.rc.top, m.rc.right - m.rc.left, m.rc.bottom - m.rc.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        if (g_hwnd && !g_set && IsWindowVisible(g_hwnd)) SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);   // the panel stays readable
    }
    for (auto it = g_dimWnds.begin(); it != g_dimWnds.end();) {
        if (!want.count(it->first)) { if (it->second) DestroyWindow(it->second); it = g_dimWnds.erase(it); } else ++it;
    }
}

// ---------------------------------------------------------------- theme + fonts
struct Theme {
    bool dark = true, taskbarLight = false, glass = false;   // glass = Glass style is active (Windows 11 acrylic available)
    Color surface, t1, t2, t3, track, thumb, subtle, subtle2, subtle3, accent, onAccent;
    Color tabsBg, tabSel, badge, master, hover, ddBtn, ddBtnHover, valBg, rail, popup;
    Color selRow[2];   // selected row, at rest and hovered
} T;

static Color WithAlpha(Color c, int a) { return Color((BYTE)a, c.GetR(), c.GetG(), c.GetB()); }
static Color LerpColor(Color a, Color b, float k) {   // a to b, k 0..1
    auto l = [&](int x, int y) { return (BYTE)lroundf(x + (y - x) * std::max(0.f, std::min(1.f, k))); };
    return Color(l(a.GetA(), b.GetA()), l(a.GetR(), b.GetR()), l(a.GetG(), b.GetG()), l(a.GetB(), b.GetB()));
}
static Color Hex(DWORD rgb) { return Color(255, (rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255); }


static Color Hsl(float h, float sat, float l) {   // h 0..360, sat/l 0..1
    float c = (1 - fabsf(2 * l - 1)) * sat, hp = fmodf(h, 360.f) / 60.f, x = c * (1 - fabsf(fmodf(hp, 2.f) - 1));
    float r = 0, g = 0, b = 0;
    if (hp < 1) { r = c; g = x; } else if (hp < 2) { r = x; g = c; } else if (hp < 3) { g = c; b = x; }
    else if (hp < 4) { g = x; b = c; } else if (hp < 5) { r = x; b = c; } else { r = c; b = x; }
    float m = l - c / 2;
    return Color(255, (BYTE)lroundf((r + m) * 255), (BYTE)lroundf((g + m) * 255), (BYTE)lroundf((b + m) * 255));
}
static Color CustomAccent(bool dark, int hue, int sat) { return Hsl((float)hue, sat / 100.f, dark ? 0.64f : 0.42f); }
static Color WindowsAccent(bool dark) {
    BYTE pal[32]; DWORD psz = sizeof(pal);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent", L"AccentPalette", RRF_RT_REG_BINARY, nullptr, pal, &psz) == ERROR_SUCCESS && psz >= 32) {
        int i = dark ? 2 : 4;   // Light1 on dark, Dark1 on light: strong enough to carry white icons
        return Color(255, pal[i * 4], pal[i * 4 + 1], pal[i * 4 + 2]);
    }
    DWORD c; BOOL op;
    if (SUCCEEDED(DwmGetColorizationColor(&c, &op))) return Color(255, (c >> 16) & 255, (c >> 8) & 255, c & 255);
    return Color(255, 0, 120, 212);
}

static void LoadTheme() {
    DWORD v = 0, sz = sizeof(v);
    T.dark = !(RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS && v);
    if (g_themeMode == 1) T.dark = false; else if (g_themeMode == 2) T.dark = true;   // Appearance > Theme
    v = 0; sz = sizeof(v);
    T.taskbarLight = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS && v;
    T.accent = g_accentId == 0 ? WindowsAccent(T.dark) : CustomAccent(T.dark, g_accentHue, g_accentSat);
    T.onAccent = Color(255, 255, 255, 255);
    bool d = T.dark, gl = T.glass;
    T.t1 = d ? Color(255, 255, 255, 255) : Color(228, 0, 0, 0);
    T.t2 = d ? Color(200, 255, 255, 255) : Color(155, 0, 0, 0);
    T.t3 = d ? Color(139, 255, 255, 255) : Color(114, 0, 0, 0);
    T.track = d ? Color(92, 255, 255, 255) : Color(77, 0, 0, 0);
    T.thumb = d ? Color(255, 69, 69, 69) : Color(255, 255, 255, 255);
    T.subtle = d ? Color(15, 255, 255, 255) : Color(9, 0, 0, 0);
    T.subtle2 = d ? Color(23, 255, 255, 255) : Color(15, 0, 0, 0);
    T.subtle3 = d ? Color(31, 255, 255, 255) : Color(23, 0, 0, 0);
    {   // the same elements in both styles (as in the design); Solid only swaps the surface
        T.surface = gl ? (d ? Color(40, 16, 16, 16) : Color(40, 250, 250, 250)) : (d ? Color(255, 32, 32, 32) : Color(255, 243, 243, 243));
        T.tabsBg = d ? Color(15, 255, 255, 255) : Color(10, 0, 0, 0);
        T.tabSel = d ? Color(33, 255, 255, 255) : Color(217, 255, 255, 255);
        T.badge = d ? Color(26, 255, 255, 255) : Color(15, 0, 0, 0);
        T.master = d ? Color(18, 255, 255, 255) : Color(140, 255, 255, 255);
        T.hover = d ? Color(15, 255, 255, 255) : Color(10, 0, 0, 0);
        T.ddBtn = d ? Color(20, 255, 255, 255) : Color(13, 0, 0, 0);
        T.ddBtnHover = d ? Color(31, 255, 255, 255) : Color(20, 0, 0, 0);
        T.valBg = d ? Color(18, 255, 255, 255) : Color(13, 0, 0, 0);
        T.rail = d ? Color(41, 255, 255, 255) : Color(36, 0, 0, 0);
        T.popup = d ? Color(240, 40, 40, 40) : Color(245, 249, 249, 249);
        auto mixW = [&](float wa, float wb, Color b) {   // color-mix(accent wa%, b) the way the design's CSS does it
            float ab = b.GetA() / 255.f, al = wa + wb * ab, k = wa / al;
            return Color((BYTE)lroundf(al * 255), (BYTE)lroundf(T.accent.GetR() * k + b.GetR() * (1 - k)), (BYTE)lroundf(T.accent.GetG() * k + b.GetG() * (1 - k)), (BYTE)lroundf(T.accent.GetB() * k + b.GetB() * (1 - k)));
        };
        T.selRow[0] = d ? mixW(.07f, .93f, Color(15, 255, 255, 255)) : mixW(.08f, .92f, Color(102, 255, 255, 255));
        T.selRow[1] = d ? mixW(.10f, .90f, Color(23, 255, 255, 255)) : mixW(.11f, .89f, Color(115, 255, 255, 255));
        if (!gl) T.popup = d ? Color(255, 44, 44, 44) : Color(255, 249, 249, 249);
    }
}

static FontFamily *g_famText, *g_famSemi, *g_famIcon;
static Font *g_fName, *g_fName600, *g_fSmall, *g_fSmall600, *g_fH3, *g_fTab, *g_fTab600, *g_fIcon, *g_fIconS, *g_fNum, *g_f11, *g_f11s;

static FontFamily* PickFamily(std::initializer_list<const wchar_t*> names) {
    for (auto n : names) { FontFamily* f = new FontFamily(n); if (f->IsAvailable()) return f; delete f; }
    return FontFamily::GenericSansSerif()->Clone();
}
static void InitFonts() {
    if (!g_famText) {
        g_famText = PickFamily({L"Segoe UI Variable Text", L"Segoe UI", L"Tahoma"});
        g_famSemi = PickFamily({L"Segoe UI Semibold", L"Segoe UI Variable Text", L"Segoe UI", L"Tahoma"});
        g_famIcon = g_famText;   // icons are drawn as shapes; the fonts below only carry their size
    }
    for (Font** f : {&g_fName, &g_fName600, &g_fSmall, &g_fSmall600, &g_fH3, &g_fTab, &g_fTab600, &g_fIcon, &g_fIconS, &g_fNum, &g_f11, &g_f11s}) { delete *f; *f = nullptr; }
    g_fName = new Font(g_famText, S(13), FontStyleRegular, UnitPixel);
    g_fName600 = new Font(g_famSemi, S(13), FontStyleRegular, UnitPixel);
    g_fSmall = new Font(g_famText, S(11.5f), FontStyleRegular, UnitPixel);
    g_fSmall600 = new Font(g_famSemi, S(12), FontStyleRegular, UnitPixel);
    g_fH3 = new Font(g_famSemi, S(10.5f), FontStyleRegular, UnitPixel);
    g_fTab = new Font(g_famText, S(13), FontStyleRegular, UnitPixel);
    g_fTab600 = new Font(g_famSemi, S(13), FontStyleRegular, UnitPixel);
    g_fIcon = new Font(g_famIcon, S(18), FontStyleRegular, UnitPixel);
    g_fIconS = new Font(g_famIcon, S(16), FontStyleRegular, UnitPixel);
    g_fNum = new Font(g_famSemi, S(10), FontStyleRegular, UnitPixel);
    g_f11 = new Font(g_famText, S(11), FontStyleRegular, UnitPixel);    // value pills, chips
    g_f11s = new Font(g_famSemi, S(11), FontStyleRegular, UnitPixel);   // refresh rate, delay
}

// Segoe Fluent Icons / MDL2 glyphs
enum : wchar_t {
    G_VOLUME = 0xE767, G_MUTE = 0xE74F, G_MIC = 0xE720, G_MICOFF = 0xEC54, G_SPEAKERS = 0xE7F5, G_HEADPHONE = 0xE7F6,
    G_TV = 0xE7F4, G_BRIGHT = 0xE706, G_CONTRAST = 0xE793, G_ROTATE = 0xE7AD, G_APPS = 0xE71D, G_CHEVDOWN = 0xE70D,
    G_SETTINGS = 0xE713, G_RINGER = 0xEA8F, G_EQ = 0xE9E9, G_IDENT = 0xE7F4, G_REFRESH = 0xE72C, G_EYE = 0xE890,
    G_POWER = 0xE7E8, G_CLOSE = 0xE711, G_OPEN = 0xE8A7
};

// ---------------------------------------------------------------- layout model
enum ElKind { E_H3, E_OUT, E_IN, E_MASTER, E_APP, E_MONHEAD, E_MONB, E_MONC, E_MONO, E_MONDIM, E_NOTE, E_DTOP, E_MONOFF, E_BTDEV, E_BTOFF };
struct El { ElKind k; int idx; RectF r; std::wstring text; };
enum HitKind { H_NONE, H_TAB, H_ROW, H_SLIDER, H_MUTE, H_DROPDOWN, H_IDENT, H_GEAR, H_REFRESH, H_DDOPT, H_MENUBG, H_MICALL, H_DELAYCHIP, H_UPDATE, H_RATEDD, H_INPUTDD, H_PROFDD, H_SCREENOFF, H_APPOUT, H_RESETOUT, H_ROUTING, H_NIGHT, H_HDR, H_MODEDD, H_ONESPK, H_AUTOSYNC, H_DLMINUS, H_DLPLUS, H_DLSYNC, H_CALDONE, H_DLRESET, H_DLZERO, H_CALSTART, H_CALCANCEL, H_OFFEXT, H_OFFDUP, H_PARTY, H_DDCTRY, H_DDCYES, H_DDCNO, H_VERSION, H_BTSET, H_AWAKE, H_BTDISC, H_BUDSWIN, H_BTCONN };
struct Hit { HitKind h = H_NONE; int el = -1; int idx = -1; };

static const float OUTIDLEH = 46;   // a speaker that plays nothing: one line
static const float LW = 380, TABH = 54, FTR = 44, PANEH = 470, ROWH = 78, ROWGAP = 3;
static std::vector<El> g_els;
static int g_W = 0, g_H = 0;
static float g_contentH = 0;
static Hit g_hover;
static int g_dragEl = -1;
static int g_hoverSlider = -1; static DWORD g_hoverSince = 0;
static int g_ddOpen = -1;          // display index whose list is open (0 for the profile list)
static int g_ddKind = 0;           // which list: 0 orientation, 1 refresh rate, 2 input, 3 profiles
static DWORD g_spinUntil = 0;      // refresh icon animation
static int SI() { return g_tab; }

static float PaneTop() { return S(TABH); }
static float PaneBottom() { return g_H - S(FTR); }
static float PaneX() { return S(12); }
static float PaneW() { return g_W - S(24); }   // 12 px each side; the scrollbar sits in the margin, over the window edge

static const int SP_SOUND_PAGE = 1;   // Settings › Sound (where the routing lives)
static bool OutHasApps(int i) {   // some app is sent to this speaker on its own
    for (auto& a : g_apps) { if (a.system) continue; auto r = AppRoutes(a); if (std::find(r.begin(), r.end(), g_out[i].id) != r.end()) return true; }
    return false;
}
static void KickAnim();
static bool g_animating = false;   // something on the panel is still moving: keep drawing frames
struct OutTween { float from, to, now; DWORD t0; };   // a speaker row easing between one line (0) and open (1)
static std::map<std::wstring, OutTween> g_outOpen;
static const DWORD OUT_TWEEN_MS = 240;
static float OutOpen(int i) { auto it = g_outOpen.find(g_out[i].id); return it == g_outOpen.end() ? (OutPlays(i) ? 1.f : 0.f) : it->second.now; }
static void OutOpenStep() {   // each row goes from where it is to its new size in a fixed time, slow-fast-slow, timed from the moment it changed
    DWORD now = GetTickCount(); bool moving = false;
    for (int i = 0; i < (int)g_out.size(); i++) {
        float tgt = OutPlays(i) ? 1.f : 0.f; auto it = g_outOpen.find(g_out[i].id);
        if (it == g_outOpen.end()) { g_outOpen[g_out[i].id] = {tgt, tgt, tgt, now}; continue; }   // a speaker seen for the first time: as it is
        OutTween& w = it->second;
        if (w.to != tgt) { w.from = w.now; w.to = tgt; w.t0 = now; }   // a new target: start from wherever it is (even mid-way)
        float p = std::min(1.f, (now - w.t0) / (float)OUT_TWEEN_MS), e = p < .5f ? 4 * p * p * p : 1 - powf(-2 * p + 2, 3) / 2;   // ease in and out (cubic)
        w.now = w.from + (w.to - w.from) * e;
        if (p < 1) moving = true;
    }
    if (moving) { g_animating = true; KickAnim(); }
}
static void Layout() {
    g_els.clear();
    if (g_tab == T_SOUND) OutOpenStep();
    float x = PaneX(), w = PaneW();
    float y = PaneTop() + S(6) - g_scroll[SI()];
    bool prevRow = false;
    // section label: 18 above, 8 below (the design's h3); h is taller where buttons sit beside it
    auto h3 = [&](const wchar_t* t, float h = 13) { y += S(18); g_els.push_back({E_H3, -1, RectF(x + S(10), y, w - S(16), S(h)), t}); y += S(h) + S(8); prevRow = false; };
    auto row = [&](ElKind k, int i) { if (prevRow) y += S(ROWGAP); g_els.push_back({k, i, RectF(x, y, w, S(ROWH)), L""}); y += S(ROWH); prevRow = true; };
    if (g_tab == T_SOUND) {
        h3(L"OUTPUT", 24);
        for (int i = 0; i < (int)g_out.size(); i++) {
            row(E_OUT, i);
            if (OutOpen(i) > 0.5f) { std::wstring wt = CopyWarnText(g_out[i].id); if (!wt.empty()) { g_els.push_back({E_NOTE, -1, RectF(x + S(52), y + S(2), w - S(60), S(18)), wt}); y += S(22); } }   // a copy speaker that keeps cutting out, or came back: one line under it
            { float cut = (S(ROWH) - S(OUTIDLEH)) * (1 - OutOpen(i)); g_els.back().r.Height -= cut; y -= cut; }   // nothing plays here: only its name; it opens and closes smoothly
        }
        if (!g_btOff.cont.empty()) { row(E_BTOFF, 0); g_els.back().r.Height = S(OUTIDLEH); y -= S(ROWH) - S(OUTIDLEH); }   // the one Knob just disconnected
        h3(L"INPUT");
        for (int i = 0; i < (int)g_in.size(); i++) row(E_IN, i);
        if (!g_btOthers.empty()) {   // other Bluetooth devices' batteries: mouse, keyboard, controller
            h3(L"BATTERY");
            for (int k = 0; k < (int)g_btOthers.size(); k++) { g_els.push_back({E_BTDEV, k, RectF(x, y, w, S(34)), L""}); y += S(34); }
        }
    } else if (g_tab == T_APPS) {
        row(E_MASTER, 0);
        h3(L"APPS", 18);
        for (int i = 0; i < (int)g_apps.size(); i++) row(E_APP, i);
        if (g_apps.empty()) { g_els.push_back({E_NOTE, -1, RectF(x + S(10), y, w, S(24)), L"No apps are using sound right now"}); y += S(30); }
    } else {
        y += S(14);
        g_els.push_back({E_DTOP, 0, RectF(x, y, w, S(32)), L""}); y += S(32);   // profile list + turn off displays
        h3(L"DISPLAYS");
        if (!g_dispStatus.empty()) { g_els.push_back({E_NOTE, -1, RectF(x + S(10), y, w - S(20), S(20)), g_dispStatus}); y += S(24); }
        if (g_mons.empty()) { g_els.push_back({E_NOTE, -1, RectF(x + S(10), y + S(6), w, S(24)), g_monsLoaded ? L"No displays found" : L"Looking for displays…"}); y += S(36); }
        for (int i = 0; i < (int)g_mons.size(); i++) {
            if (i) y += S(14);
            y += S(4);
            g_els.push_back({E_MONHEAD, i, RectF(x, y, w, S(30)), L""}); y += S(30);
            if (!g_mons[i].wireless) { float bh = MonTall(g_mons[i]) ? S(58) : S(36); g_els.push_back({E_MONB, i, RectF(x, y, w, bh), L""}); y += bh; }   // a wireless screen has no brightness control to ask for, and no message about it
            bool dimRow = g_mons[i].wireless ? g_mons[i].cloneOf < 0 : g_mons[i].ok && (g_mons[i].pct == 0 || (g_dim.count(g_mons[i].name) && g_dim[g_mons[i].name] > 0)) && g_mons[i].cloneOf < 0;
            if (dimRow) { g_els.push_back({E_MONDIM, i, RectF(x, y, w, S(36)), L""}); y += S(36); }   // only at 0%: go darker than the monitor can
            if (g_mons[i].hasCon) { g_els.push_back({E_MONC, i, RectF(x, y, w, S(36)), L""}); y += S(36); }
            // (night light strength is Windows' own now: set in its Night light settings)   // night light strength
            g_els.push_back({E_MONO, i, RectF(x, y, w, S(36)), L""}); y += S(36);
            y += S(2);
        }
        for (int k = 0; k < (int)g_offScreens.size(); k++) {   // switched-off screens: just the name and a way back, no sliders
            y += S(g_mons.empty() && !k ? 4 : 14);
            g_els.push_back({E_MONOFF, k, RectF(x, y, w, S(34)), L""}); y += S(34);
        }
    }
    g_contentH = y + g_scroll[SI()] - PaneTop() + S(14);
}

static void ClampScroll() {
    float view = PaneBottom() - PaneTop();
    float mx = std::max(0.f, g_contentH - view);
    g_scroll[SI()] = std::max(0.f, std::min(g_scroll[SI()], mx));
}

// row geometry, as in the design: padding 7 8 5 10; name line 30; control line 36
static bool IsRowKind(ElKind k) { return k == E_OUT || k == E_IN || k == E_MASTER || k == E_APP; }
static float RowCy1(const El& e) { return e.r.Y + S(22); }
static float RowCy2(const El& e) { return e.r.Y + (e.k == E_OUT ? std::min(e.r.Height, S(ROWH)) : e.r.Height) - S(23); }   // a speaker row can be taller below (its earbuds' line)
static float CtlPadL(const El& e) { return IsRowKind(e.k) ? S(8) : S(6); }    // rows sit 2 px further in than the display lines
static float CtlPadR(const El& e) { return IsRowKind(e.k) ? S(8) : S(6); }
static RectF CtlMute(const El& e, float cy) { return RectF(e.r.X + CtlPadL(e), cy - S(16), S(32), S(32)); }
static RectF CtlVal(const El& e, float cy) { return RectF(e.r.X + e.r.Width - CtlPadR(e) - S(40), cy - S(10), S(40), S(20)); }
static RectF CtlSlider(const El& e, float cy) { float l = e.r.X + CtlPadL(e) + S(42), r = CtlVal(e, cy).X - S(12); return RectF(l, cy - S(16), r - l, S(32)); }
static float SliderCy(const El& e) { return IsRowKind(e.k) ? RowCy2(e) : e.r.Y + e.r.Height / 2; }

static RectF TabRect(int i) {
    float x = S(12) + S(3), w = (g_W - S(24) - S(6) - S(4)) / 3;
    return RectF(x + i * (w + S(2)), S(12) + S(3), w, S(32));
}
static RectF GearRect() { return RectF(g_W - S(6) - S(32), g_H - S(FTR) + S(6), S(32), S(32)); }
static bool IdentShown() { return g_mons.size() > 1; }   // "identify screens" only means something with two or more
static RectF IdentRect() { RectF g = GearRect(); return IdentShown() ? RectF(g.X - S(4) - S(32), g.Y, S(32), S(32)) : RectF(g.X, g.Y, 0, 0); }   // hidden: the buttons beside it close up
static RectF RefreshRect() { RectF i = IdentRect(); return RectF(i.X - S(4) - S(32), i.Y, S(32), S(32)); }
static RectF MicAllRect() { RectF r = RefreshRect(); return RectF(r.X - S(4) - S(32), r.Y, S(32), S(32)); }
static RectF BtSetRect() { RectF r = MicAllRect(); return RectF(r.X - S(4) - S(32), r.Y, S(32), S(32)); }   // Windows' Bluetooth & devices page
static RectF AwakeRect() { RectF r = BtSetRect(); return RectF(r.X - S(4) - S(32), r.Y, S(32), S(32)); }   // Keep awake, on or off
static int g_delayOpen = -1;     // output whose sync-delay popup is open
static std::map<int, float> g_appChipW;   // measured when drawn: the chip is as wide as its label, up to a limit
static RectF AppOutChip(const El& e) { auto it = g_appChipW.find(e.idx); float w = it != g_appChipW.end() ? it->second : S(122); return RectF(e.r.X + e.r.Width - S(8) - w, e.r.Y + S(22) - S(13), w, S(26)); }
static bool AnyAppRouted() { for (auto& a : g_apps) if (!a.outId.empty()) return true; return !g_appExtra.empty(); }
static RectF AppIconRect(const El& e) { float lx = e.r.X + S(10) + S(16), cy = e.r.Y + S(22); return RectF(lx - S(16), cy - S(16), S(32), S(32)); }
static RectF AppDdAnchor(const El& e) { return g_apps[e.idx].system ? AppIconRect(e) : AppOutChip(e); }   // the list opens from the chip
static bool NeedsSync();
static Graphics* MeasureG() {   // one small surface for measuring text outside of painting
    static Bitmap* bm = nullptr; static Graphics* mg = nullptr;
    if (!mg) { bm = new Bitmap(4, 4, PixelFormat32bppPARGB); mg = new Graphics(bm); mg->SetTextRenderingHint(TextRenderingHintAntiAliasGridFit); }
    return mg;
}
static float MeasureW(const wchar_t* s, Font* f) { RectF out; MeasureG()->MeasureString(s, -1, f, PointF(0, 0), &out); return out.Width; }
// Sound header, right to left: Routing · "N speakers ×"   (Auto sync lives in Settings › Sound only)
static bool ShowSyncBtns() { return SpeakersInUse() > 1; }
static RectF RoutingRect(const El& e) {
    float w = S(4) + MeasureW(L"Routing", g_fSmall) + S(4), right = e.r.X + e.r.Width;
    return RectF(right - w, e.r.Y + e.r.Height / 2 - S(9), w, S(18));
}
static std::wstring OneLabel() { return std::to_wstring(SpeakersInUse()) + L" speakers"; }
static RectF OneRect(const El& e) { float w = S(10) + MeasureW(OneLabel().c_str(), g_f11) + S(6) + S(11) + S(9); RectF r = RoutingRect(e); return RectF(r.X - S(8) - w, e.r.Y + e.r.Height / 2 - S(12), w, S(24)); }
static RectF ResetOutRect(const El& e) { float w = S(4) + MeasureW(L"Reset outputs", g_fSmall) + S(4); return RectF(e.r.X + e.r.Width - w, e.r.Y + e.r.Height / 2 - S(9), w, S(18)); }
static std::wstring OutLabel(const Endpoint& o) {   // the device's name; add its type when two devices share a name
    int same = 0; for (auto& x : g_out) if (x.name == o.name) same++;
    return same > 1 && !o.detail.empty() ? o.name + L" \u00b7 " + o.detail : o.name;
}
static std::wstring OutName(const std::wstring& id) { for (auto& o : g_out) if (o.id == id) return OutLabel(o); return L"Default output"; }
static float g_delayChipW = 88;
static RectF DelayChip(const El& e) { float w = g_delayChipW; return RectF(e.r.X + e.r.Width - S(8) - w, e.r.Y + S(22) - S(13), w, S(26)); }
static bool HasDelayChip(int i);
static bool BtDiscCan(int i) { return i >= 0 && i < (int)g_out.size() && g_out[i].bt && !g_out[i].cont.empty() && !g_calibrating; }
static RectF BudsPill(const El& e) {   // the controls button at the end of the name line: opens the window beside the panel
    float right = HasDelayChip(e.idx) ? DelayChip(e).X - S(6) : e.r.X + e.r.Width - S(8);
    return RectF(right - S(28), e.r.Y + S(22) - S(14), S(28), S(28));
}
static RectF BtDiscRect(const El& e) {   // Disconnect: a small round button at the end of a Bluetooth speaker's name line, while the row is hovered
    float right = CtlFor(e.idx) ? BudsPill(e).X - S(6) : HasDelayChip(e.idx) ? DelayChip(e).X - S(6) : e.r.X + e.r.Width - S(8);
    return RectF(right - S(28), e.r.Y + S(22) - S(14), S(28), S(28));
}
static bool DelayAnchor(RectF& chip) { for (auto& e : g_els) if (e.k == E_OUT && e.idx == g_delayOpen) { chip = DelayChip(e); return true; } return false; }
static std::wstring DelayNote(int i, bool* bold = nullptr);
static float DelayNoteLines();
static RectF DelayPopup(const RectF& chip) {   // the design's "bstep" popup: 256 wide, under the chip
    float w = S(256), h = S(12) + S(17) + S(8) + S(34) + S(8) + DelayNoteLines() * S(17.25f) + S(10) + S(24) + S(12);
    float y = chip.Y + S(30);
    if (y + h > PaneBottom() - S(4)) y = chip.Y - S(4) - h;
    return RectF(std::max(PaneX(), chip.X + chip.Width - w), y, w, h);
}
static RectF DlMinus(const RectF& pop) { return RectF(pop.X + S(14), pop.Y + S(37), S(34), S(34)); }
static RectF DlPlus(const RectF& pop) { return RectF(pop.X + pop.Width - S(14) - S(34), pop.Y + S(37), S(34), S(34)); }
static RectF DlReset(const RectF& pop) { float w = S(22) + MeasureW(L"Reset", g_f11s); return RectF(pop.X + pop.Width - S(14) - w, pop.Y + pop.Height - S(12) - S(24), w, S(24)); }
static RectF DlZero(const RectF& pop) { RectF r = DlReset(pop); float w = S(22) + MeasureW(L"0 ms", g_f11s); return RectF(r.X - S(8) - w, r.Y, w, r.Height); }   // no wait at all
static bool InUse(int i) { auto u = UsedSpeakers(); return i >= 0 && i < (int)g_out.size() && std::find(u.begin(), u.end(), g_out[i].id) != u.end(); }
static int DelayOf(int i) { return ShownDelay(g_out[i].id); }   // how long this speaker waits; the slowest shows 0
static bool HasDelayChip(int i) { return SpeakersInUse() > 1 && InUse(i) && (DelayOf(i) > 0 || g_delayOpen == i); }
static bool NeedsSync() {   // several speakers, and one of them was never measured
    if (SpeakersInUse() < 2) return false;
    int di = DefaultOut();
    for (auto& id : UsedSpeakers()) if ((di < 0 || g_out[di].id != id) && !g_delay.count(id)) return true;
    return false;
}
static void NudgeDelay(int i, int ms) {   // −/+ in the delay popup: going below 0 holds the other speakers back instead
    if (i < 0 || i >= (int)g_out.size()) return;
    if (g_out[i].isDefault) { for (auto& id : UsedSpeakers()) if (id != g_out[i].id) g_delay[id] = std::max(-2000, std::min(2000, DelayFor(id) - ms)); }
    else g_delay[g_out[i].id] = std::max(-2000, std::min(2000, DelayFor(g_out[i].id) + ms));
}

static bool InRect(const RectF& r, float x, float y) { return x >= r.X && x < r.X + r.Width && y >= r.Y && y < r.Y + r.Height; }

// ---- Display tab controls and their lists (in-panel popups, styled like the panel)
static const wchar_t* ORIENT_NAMES[4] = {L"Landscape", L"Portrait", L"Landscape (flipped)", L"Portrait (flipped)"};
static RectF OffExt(const El& e) { float w = S(18) + MeasureW(L"Extend", g_fSmall); return RectF(e.r.X + e.r.Width - S(10) - w, e.r.Y + S(2), w, S(30)); }
static RectF DdcLink(const El& e) { float w = MeasureW(L"Try anyway", g_fSmall) + S(6); return RectF(e.r.X + S(42), e.r.Y + S(34), w, S(20)); }
static RectF DdcYes(const El& e) { return RectF(e.r.X + S(42), e.r.Y + S(33), S(48), S(22)); }
static RectF DdcNo(const El& e) { return RectF(e.r.X + S(98), e.r.Y + S(33), S(48), S(22)); }
static RectF OffDup(const El& e) { float w = S(18) + MeasureW(L"Duplicate", g_fSmall); RectF x = OffExt(e); return RectF(x.X - S(6) - w, e.r.Y + S(2), w, S(30)); }
static RectF DTopParty(const El& e) { float w = S(12) + S(14) + S(6) + MeasureW(L"Party", g_fSmall) + S(12); return RectF(e.r.X + e.r.Width - S(10) - w, e.r.Y, w, S(32)); }
static RectF DTopOff(const El& e) {   // "Turn off"
    float w = S(12) + S(14) + S(6) + MeasureW(L"Turn off", g_fSmall) + S(12);
    RectF p = DTopParty(e); return RectF(p.X - S(8) - w, e.r.Y, w, S(32));
}
static RectF DTopProfile(const El& e) { RectF o = DTopOff(e); return RectF(e.r.X + S(10), e.r.Y, o.X - S(8) - e.r.X - S(10), S(32)); }
static bool HasRates(int i) { return i >= 0 && i < (int)g_mons.size() && g_mons[i].rates.size() >= 2; }
// header pills, right to left: night light, HDR (screens that can), refresh rate
static float MeasureW(const wchar_t* s, Font* f);
static RectF MoonPill(const El& e) { return RectF(e.r.X + e.r.Width - S(6) - S(30), e.r.Y + e.r.Height / 2 - S(10), S(30), S(20)); }
static RectF HdrPill(const El& e) { RectF m = MoonPill(e); return RectF(m.X - S(6) - S(42), m.Y, S(42), m.Height); }
static RectF RateBtn(const El& e) {
    RectF l = g_mons[e.idx].hdrOk ? HdrPill(e) : MoonPill(e);
    std::wstring t = std::to_wstring(g_mons[e.idx].rate) + L" Hz"; float w = S(9) + MeasureW(t.c_str(), g_f11s) + S(22);
    return RectF(l.X - S(6) - w, e.r.Y + e.r.Height / 2 - S(11), w, S(22));
}
// bottom row, full width: orientation · input · extend / duplicate
static bool HasInputs(int i) { return i >= 0 && i < (int)g_mons.size() && !g_mons[i].inputs.empty(); }
static bool HasMode(int i) { return i >= 0 && i < (int)g_mons.size() && (g_mons.size() > 1 || g_connScreens > 1); }
static RectF MonoBtn(const El& e, int which) {   // 0 orientation, 1 input, 2 extend/duplicate; empty if not shown
    float wts[3] = {1.24f, HasInputs(e.idx) ? 0.88f : 0, HasMode(e.idx) ? 1.04f : 0};   // the widths the design ends up with
    if (!wts[which]) return RectF();
    int n = (wts[1] > 0) + (wts[2] > 0) + 1;
    float gap = S(8), avail = e.r.Width - S(14) - gap * (n - 1), sum = wts[0] + wts[1] + wts[2], x = e.r.X + S(8);
    for (int k = 0; k < which; k++) if (wts[k]) x += avail * wts[k] / sum + gap;
    return RectF(x, e.r.Y + S(2), avail * wts[which] / sum, S(32));
}
static RectF OrientBtn(const El& e) { return MonoBtn(e, 0); }
static RectF InputBtn(const El& e) { return MonoBtn(e, 1); }
static std::vector<int> g_ddModeMap;   // Extend / Duplicate list row -> screen (-1 extend)
static bool ProfileActive(int p);
static void ApplyProfile(int p);
static std::vector<int> g_ddProfMap;   // list row -> profile index (-1 new, -2 manage)
static std::vector<std::wstring> DropdownOptions(int& cur) {
    std::vector<std::wstring> o; cur = -1;
    if (g_ddKind == 3) {
        g_ddProfMap.clear();
        for (int i = 0; i < (int)g_prof.size(); i++) if (!g_prof[i].v.empty()) { o.push_back(g_prof[i].name); g_ddProfMap.push_back(i); if (ProfileActive(i)) cur = (int)o.size() - 1; }
        o.push_back(L"Save current as new profile"); g_ddProfMap.push_back(-1);
        o.push_back(L"Manage profiles\u2026"); g_ddProfMap.push_back(-2);
        return o;
    }
    if (g_ddKind == 4) {   // where an app plays: ticks, not a single choice (Windows 11 can copy an app to several speakers)
        if (g_ddOpen < 0 || g_ddOpen >= (int)g_apps.size()) return o;
        o.push_back(L"Default speaker");
        for (size_t i = 0; i < g_out.size(); i++) o.push_back(OutLabel(g_out[i]));
        return o;
    }
    if (g_ddOpen < 0 || g_ddOpen >= (int)g_mons.size()) return o;
    MonUI& m = g_mons[g_ddOpen];
    if (g_ddKind == 5) {   // extend, show the same picture as another screen, or this screen only
        g_ddModeMap = {-1}; o.push_back(L"Extend"); cur = (g_mons.size() == 1 && g_connScreens > 1) ? -1 : 0;
        for (int k = 0; k < (int)g_mons.size(); k++) {
            if (k == g_ddOpen) continue;
            o.push_back(g_mons[k].name); g_ddModeMap.push_back(k);
            if (m.cloneOf == k || (g_mons[k].cloneOf >= 0 && g_mons[k].cloneOf == m.cloneOf && m.cloneOf >= 0)) cur = (int)o.size() - 1;
        }
        o.push_back(L"Only this screen"); g_ddModeMap.push_back(-2); if (g_mons.size() == 1 && g_connScreens > 1) cur = (int)o.size() - 1;
        return o;
    }
    if (g_ddKind == 0) { for (int i = 0; i < 4; i++) o.push_back(ORIENT_NAMES[i]); cur = m.orient; }
    else if (g_ddKind == 1) { for (size_t i = 0; i < m.rates.size(); i++) { o.push_back(std::to_wstring(m.rates[i]) + L" Hz"); if (m.rates[i] == m.rate) cur = (int)i; } }
    else if (g_ddKind == 2) { for (size_t i = 0; i < m.inputs.size(); i++) { o.push_back(InputName(m.inputs[i], m.inputs)); if (m.inputs[i] == m.input) cur = (int)i; } }
    return o;
}
static bool DropdownRect(RectF& btn) {
    if (g_ddOpen < 0) return false;
    for (auto& e : g_els) {
        if (g_ddKind == 3 && e.k == E_DTOP) { btn = DTopProfile(e); return true; }
        if (g_ddKind == 4) { if (e.k == E_APP && e.idx == g_ddOpen) { btn = AppDdAnchor(e); return true; } continue; }
        if (e.idx != g_ddOpen) continue;
        if (g_ddKind == 0 && e.k == E_MONO) { btn = OrientBtn(e); return true; }
        if (g_ddKind == 1 && e.k == E_MONHEAD) { btn = RateBtn(e); return true; }
        if (g_ddKind == 2 && e.k == E_MONO) { btn = InputBtn(e); return true; }
        if (g_ddKind == 5 && e.k == E_MONO) { btn = MonoBtn(e, 2); return true; }
    }
    return false;
}
static float DdExtraBefore(int i) {   // a line (and a "Duplicate" heading) inside some lists, as in the design
    if (g_ddKind == 5 && i < (int)g_ddModeMap.size() && g_ddModeMap[i] == -2) return S(9);   // line above "Only this screen"
    if (g_ddKind == 5 && i == 1) return S(9) + S(19);
    if (g_ddKind == 4 && i == 1) return S(9);
    if (g_ddKind == 3 && i < (int)g_ddProfMap.size() && g_ddProfMap[i] == -1 && i > 0) return S(9);
    return 0;
}
static float MeasureW(const wchar_t* s, Font* f);
static RectF DropdownPopup(const RectF& btn) {
    int cur; auto opts = DropdownOptions(cur); int n = (int)opts.size();
    float h = S(4) * 2 + S(32) * n; for (int i = 0; i < n; i++) h += DdExtraBefore(i);
    float content = 0;   // as wide as the longest item ("max-content"), never narrower than its button
    for (int i = 0; i < n; i++) content = std::max(content, MeasureW(opts[i].c_str(), g_fName) + S(24) + (g_ddKind == 5 && i > 0 && g_ddModeMap[i] >= 0 ? S(26) : 0) + (g_ddKind == 3 && g_ddProfMap[i] == -1 ? S(19) : 0));
    content += S(8);
    float w = g_ddKind == 1 ? S(110) : g_ddKind == 4 ? S(244) : g_ddKind == 3 ? std::max(S(230), content) : std::max(btn.Width, content);
    w = std::min(w, PaneW());
    bool right = g_ddKind == 1 || g_ddKind == 4 || g_ddKind == 5;   // lists that hang from the right edge of their button
    float x = right ? btn.X + btn.Width - w : btn.X;
    x = std::max(PaneX(), std::min(x, PaneX() + PaneW() - w));
    float below = btn.Y + btn.Height + S(4), above = btn.Y - S(4) - h;
    bool up = g_ddKind == 0 || g_ddKind == 2 || g_ddKind == 5;   // the bottom row of a screen opens upwards
    if (g_ddKind == 4) up = (btn.Y - PaneTop()) > (PaneBottom() - btn.Y - btn.Height);   // the side with more room
    float y = up ? above : below;
    if (up && y < PaneTop() + S(4)) y = below;
    if (!up && y + h > PaneBottom() - S(4)) y = above >= PaneTop() + S(4) ? above : std::max(PaneTop() + S(4), PaneBottom() - S(4) - h);
    return RectF(x, y, w, h);
}
static RectF DropdownOption(const RectF& pop, int i) {
    float y = pop.Y + S(4); for (int k = 0; k <= i; k++) y += DdExtraBefore(k);
    return RectF(pop.X + S(4), y + i * S(32), pop.Width - S(8), S(32));
}

static RectF CalCard();
static RectF CalBtn(int which);   // 0 Cancel / Stop, 1 Start / Done
static Hit HitTest(float x, float y) {
    Hit h;
    if (g_calShow && g_tab == T_SOUND && InRect(CalCard(), x, y)) {
        h.h = InRect(CalBtn(0), x, y) ? H_CALCANCEL : InRect(CalBtn(1), x, y) ? (g_calAsk ? H_CALSTART : H_CALDONE) : H_MENUBG;
        return h;
    }
    RectF dchip;
    if (g_delayOpen >= 0 && DelayAnchor(dchip)) {
        RectF pop = DelayPopup(dchip);
        if (InRect(pop, x, y)) {
            h.h = InRect(DlMinus(pop), x, y) ? H_DLMINUS : InRect(DlPlus(pop), x, y) ? H_DLPLUS : InRect(DlReset(pop), x, y) ? H_DLRESET : InRect(DlZero(pop), x, y) ? H_DLZERO : H_MENUBG;
            return h;
        }
    }
    RectF btn;
    if (DropdownRect(btn)) {
        RectF pop = DropdownPopup(btn);
        if (InRect(pop, x, y)) {
            int cur; int n = (int)DropdownOptions(cur).size();
            for (int i = 0; i < n; i++) if (InRect(DropdownOption(pop, i), x, y)) { h.h = H_DDOPT; h.idx = i; return h; }
            h.h = H_MENUBG; return h;
        }
    }
    for (int i = 0; i < 3; i++) if (InRect(TabRect(i), x, y)) { h.h = H_TAB; h.idx = i; return h; }
    if (InRect(GearRect(), x, y)) { h.h = H_GEAR; return h; }
    if (IdentShown() && InRect(IdentRect(), x, y)) { h.h = H_IDENT; return h; }
    if (InRect(RefreshRect(), x, y)) { h.h = H_REFRESH; return h; }
    if (InRect(MicAllRect(), x, y)) { h.h = H_MICALL; return h; }
    if (InRect(BtSetRect(), x, y)) { h.h = H_BTSET; return h; }
    if (InRect(AwakeRect(), x, y)) { h.h = H_AWAKE; return h; }
    if (g_updState == UPD_AVAILABLE || g_updState == UPD_FAILED) { if (InRect(g_verRect, x, y)) { h.h = H_UPDATE; return h; } }
    if (g_updState == UPD_NONE && InRect(g_verClick, x, y)) { h.h = H_VERSION; return h; }
    if (y < PaneTop() || y >= PaneBottom()) return h;
    for (int i = 0; i < (int)g_els.size(); i++) {
        El& e = g_els[i];
        if (e.k == E_H3 && e.text == L"APPS" && AppRouteReady() && InRect(ResetOutRect(e), x, y)) { h.h = H_RESETOUT; h.el = i; return h; }
        if (e.k == E_H3 && e.text == L"OUTPUT" && InRect(RoutingRect(e), x, y)) { h.h = H_ROUTING; h.el = i; return h; }
        if (e.k == E_H3 && e.text == L"OUTPUT" && ShowSyncBtns() && InRect(OneRect(e), x, y)) { h.h = H_ONESPK; h.el = i; return h; }
        if (!InRect(e.r, x, y)) continue;
        h.el = i; h.idx = e.idx;
        if (e.k == E_BTOFF) { h.h = H_BTCONN; return h; }
        if (e.k == E_OUT && BtDiscCan(e.idx) && InRect(BtDiscRect(e), x, y)) { h.h = H_BTDISC; return h; }
        if (e.k == E_OUT && CtlFor(e.idx) && InRect(BudsPill(e), x, y)) { h.h = H_BUDSWIN; return h; }   // earbuds Knob can talk to: their own window
        if (e.k == E_OUT && OutOpen(e.idx) < 0.5f) { h.h = H_ROW; return h; }   // only its name: a click plays there
        if (IsRowKind(e.k)) {
            float cy2 = RowCy2(e);
            RectF sl = CtlSlider(e, cy2); sl.X -= S(10); sl.Width += S(20);
            if (e.k == E_OUT && HasDelayChip(e.idx) && InRect(DelayChip(e), x, y)) h.h = H_DELAYCHIP;
            else if (e.k == E_APP && !g_apps[e.idx].system && (AppRouteReady() || g_demo) && InRect(AppOutChip(e), x, y)) h.h = H_APPOUT;
            else if (InRect(CtlMute(e, cy2), x, y)) h.h = H_MUTE;
            else if (InRect(RectF(sl.X, cy2 - S(18), sl.Width, S(36)), x, y)) h.h = H_SLIDER;
            else h.h = (e.k == E_OUT || e.k == E_IN) ? H_ROW : H_NONE;
        } else if (e.k == E_MONOFF) {
            if (InRect(OffExt(e), x, y)) h.h = H_OFFEXT;
            else if (InRect(OffDup(e), x, y)) h.h = H_OFFDUP;
        } else if (e.k == E_MONB || e.k == E_MONC || e.k == E_MONDIM) {
            RectF sl = CtlSlider(e, SliderCy(e)); sl.X -= S(10); sl.Width += S(20);
            const MonUI& hm = g_mons[e.idx];
            if (e.k == E_MONB && !hm.ok && hm.canTry) {
                bool mine = g_tryKey == hm.key;
                if (mine && g_tryPhase == 2) { if (InRect(DdcYes(e), x, y)) h.h = H_DDCYES; else if (InRect(DdcNo(e), x, y)) h.h = H_DDCNO; }
                else if (!mine || g_tryPhase == 0) { if (hm.state != ST_CHECKING && InRect(DdcLink(e), x, y)) h.h = H_DDCTRY; }
            }
            else if (InRect(sl, x, y) && (hm.ok || e.k == E_MONDIM)) h.h = H_SLIDER;
        } else if (e.k == E_MONO) {
            if (InRect(OrientBtn(e), x, y)) h.h = H_DROPDOWN;
            else if (HasInputs(e.idx) && InRect(InputBtn(e), x, y)) h.h = H_INPUTDD;
            else if (HasMode(e.idx) && InRect(MonoBtn(e, 2), x, y)) h.h = H_MODEDD;
        } else if (e.k == E_MONHEAD) {
            if (InRect(MoonPill(e), x, y)) h.h = H_NIGHT;
            else if (g_mons[e.idx].hdrOk && InRect(HdrPill(e), x, y)) h.h = H_HDR;
            else if (HasRates(e.idx) && InRect(RateBtn(e), x, y)) h.h = H_RATEDD;
        } else if (e.k == E_DTOP) {
            if (InRect(DTopProfile(e), x, y)) h.h = H_PROFDD;
            else if (InRect(DTopOff(e), x, y)) h.h = H_SCREENOFF;
            else if (InRect(DTopParty(e), x, y)) h.h = H_PARTY;
        }
        return h;
    }
    return h;
}

// ---------------------------------------------------------------- values
static float ElValue(const El& e) {
    switch (e.k) {
    case E_OUT: return g_out[e.idx].level;
    case E_IN: return g_in[e.idx].level;
    case E_APP: return g_apps[e.idx].level;
    case E_MASTER: { int d = DefaultOut(); return d >= 0 ? g_out[d].level : 0; }
    case E_MONB: return g_mons[e.idx].pct / 100.f;
    case E_MONDIM: { auto it = g_dim.find(g_mons[e.idx].name); float d = it == g_dim.end() ? 0.f : it->second / 80.f; return g_mons[e.idx].wireless ? 1 - d : d; }   // a wireless screen: its brightness slider, full when not dimmed
    case E_MONC: return g_mons[e.idx].con / 100.f;
    default: return 0;
    }
}
static bool ElMuted(const El& e) {
    switch (e.k) {
    case E_OUT: return g_out[e.idx].mute || (!g_out[e.idx].isDefault && CopyMuted(g_out[e.idx].id));
    case E_IN: return g_in[e.idx].mute;
    case E_APP: return g_apps[e.idx].mute;
    case E_MASTER: { int d = DefaultOut(); return d >= 0 && g_out[d].mute; }
    default: return false;
    }
}

static void UpdateTrayTip();

static DWORD g_panelVolT = 0;   // when Knob's own panel last moved or muted a volume: its flyout isn't needed then, the slider is right there
static void SetEndpointLevel(Endpoint& e, float v) {
    v = std::max(0.f, std::min(1.f, v));
    if (e.vol) { e.vol->SetMasterVolumeLevelScalar(v, nullptr); if (e.mute) { e.vol->SetMute(FALSE, nullptr); e.mute = FALSE; } }
    e.level = v;
}

static void SetElValue(const El& e, float v) {
    g_panelVolT = GetTickCount();
    v = std::max(0.f, std::min(1.f, v));
    switch (e.k) {
    case E_OUT: SetEndpointLevel(g_out[e.idx], v); UpdateTrayTip(); break;
    case E_IN: SetEndpointLevel(g_in[e.idx], v); break;
    case E_MASTER: {   // move every selected output by the same amount
        int d = DefaultOut(); if (d < 0) break;
        float delta = v - g_out[d].level;
        for (int i = 0; i < (int)g_out.size(); i++) if (OutSelected(i)) SetEndpointLevel(g_out[i], g_out[i].level + delta);
        UpdateTrayTip();
        break;
    }
    case E_APP: {
        AppGroup& a = g_apps[e.idx];
        for (auto* sv : a.vols) { sv->SetMasterVolume(v, nullptr); if (a.mute) sv->SetMute(FALSE, nullptr); }
        a.level = v; a.mute = FALSE;
        break;
    }
    case E_MONB: { int p = (int)lround(v * 100); if (p != g_mons[e.idx].pct) { g_mons[e.idx].pct = p; MonSet(e.idx, 0, p); }
                   if (p > 0 && g_dim.count(g_mons[e.idx].name)) { g_dim.erase(g_mons[e.idx].name); ApplyDim(); }   // brighter again: no extra dimming
                   break; }
    case E_MONDIM: { g_dim[g_mons[e.idx].name] = (int)lround((g_mons[e.idx].wireless ? 1 - v : v) * 80); ApplyDim(); break; }
    case E_MONC: { int p = (int)lround(v * 100); if (p != g_mons[e.idx].con) { g_mons[e.idx].con = p; MonSet(e.idx, 1, p); } break; }
    default: break;
    }
}

static void ToggleMute(const El& e) {
    g_panelVolT = GetTickCount();
    switch (e.k) {
    case E_OUT: case E_IN: { Endpoint& p = (e.k == E_OUT ? g_out : g_in)[e.idx];
        if (e.k == E_OUT && !p.isDefault && !p.mute) {   // a speaker playing a copy: Knob silences its copy (no Windows mute: see CopyMuted)
            bool m = !CopyMuted(p.id); CopyMuteSet(p.id, m);
            KLog(L"AUDIO", L"%s %s in Knob (its copy)", m ? L"muted" : L"unmuted", p.name.c_str());
            break;
        }
        if (p.vol) { p.mute = !p.mute; p.vol->SetMute(p.mute, nullptr); }
        if (e.k == E_OUT) {   // what got muted, and where everything was playing at that moment (to find out why muting one speaker silenced another)
            std::wstring st; for (auto& o : g_out) { if (!st.empty()) st += L", "; st += o.name + (o.isDefault ? L" [default]" : L"") + (g_mirror.count(o.id) ? L" [copy]" : L"") + (o.mute ? L" [muted]" : L""); }
            std::wstring ap; for (auto& a : g_apps) if (!a.outId.empty()) { for (auto& o : g_out) if (o.id == a.outId) ap += L" an app->" + o.name; }   // which speakers apps were sent to, never which apps
            KLog(L"AUDIO", L"%s %s. Outputs: %s.%s%s", p.mute ? L"muted" : L"unmuted", p.name.c_str(), st.c_str(), ap.empty() ? L"" : L" Apps sent:", ap.c_str());
        }
        break; }
    case E_MASTER: {
        int d = DefaultOut(); if (d < 0) break;
        BOOL m = !g_out[d].mute;
        for (int i = 0; i < (int)g_out.size(); i++) if (OutSelected(i) && g_out[i].vol) { g_out[i].mute = m; g_out[i].vol->SetMute(m, nullptr); }
        break;
    }
    case E_APP: { AppGroup& a = g_apps[e.idx]; a.mute = !a.mute; for (auto* sv : a.vols) sv->SetMute(a.mute, nullptr); break; }
    default: break;
    }
    UpdateTrayTip();
}

static float SliderValueAt(const El& e, float x) {
    RectF sl = CtlSlider(e, SliderCy(e));
    return (x - sl.X) / std::max(1.f, sl.Width);
}

// ---------------------------------------------------------------- shortcut actions + profiles
static bool AllMicsMuted() { if (g_in.empty()) return false; for (auto& e : g_in) if (!e.mute) return false; return true; }
static void PopLockKey(int k, bool on);
static void MicIndSync(bool force = false);
static int g_micSeen = -1; static std::wstring g_micSeenId;   // the default mic's mute as last shown (or seen at start), so one change shows once
static void MicMuteCheck(bool show) {   // the default mic's mute changed (Teams, a headset button, anything): the lock-key card shows it
    MicIndSync();
    int d = -1; for (int i = 0; i < (int)g_in.size(); i++) if (g_in[i].isDefault) d = i;
    if (d < 0) { g_micSeen = -1; g_micSeenId.clear(); return; }
    int m = g_in[d].mute ? 1 : 0;
    if (g_in[d].id != g_micSeenId) { g_micSeenId = g_in[d].id; g_micSeen = m; return; }   // first look, or another mic became the default: nothing changed
    if (m == g_micSeen) return;
    g_micSeen = m;
    if (show && !(g_panelVolT && GetTickCount() - g_panelVolT < 1200)) PopLockKey(4, !m);   // Knob's own panel did it: no card, the button is right there
}
static void MicToggleMute(bool show = false) {   // mutes every microphone, not just the default one; show: the shortcut, so the card shows at once
    BOOL m = !AllMicsMuted();
    for (auto& e : g_in) if (e.vol) { e.mute = m; e.vol->SetMute(m, nullptr); }
    if (!show) { MicMuteCheck(false); return; }
    for (auto& e : g_in) if (e.isDefault) { g_micSeenId = e.id; g_micSeen = m ? 1 : 0; }   // the callback that follows then sees nothing new
    MicIndSync();
    PopLockKey(4, !m);
}
static bool ProfileEmpty(int p) { return g_prof[p].v.empty(); }
static bool ProfileActive(int p) {
    if (ProfileEmpty(p)) return false;
    int matched = 0;
    for (auto& m : g_mons) {
        auto it = g_prof[p].v.find(m.name);
        if (it == g_prof[p].v.end() || !m.ok) continue;
        if (std::abs(m.pct - it->second.first) > 1) return false;
        if (m.hasCon && it->second.second >= 0 && std::abs(m.con - it->second.second) > 1) return false;
        matched++;
    }
    return matched > 0;
}
static void SaveProfile(int p) {
    g_prof[p].v.clear();
    for (auto& m : g_mons) if (m.ok) g_prof[p].v[m.name] = {m.pct, m.hasCon ? m.con : -1};
    SaveSettings();
}
static void ApplyProfile(int p) {
    for (int i = 0; i < (int)g_mons.size(); i++) {
        auto it = g_prof[p].v.find(g_mons[i].name);
        if (it == g_prof[p].v.end() || !g_mons[i].ok) continue;
        g_mons[i].pct = it->second.first; MonSet(i, 0, it->second.first);
        if (g_mons[i].hasCon && it->second.second >= 0) { g_mons[i].con = it->second.second; MonSet(i, 1, it->second.second); }
    }
}
static std::wstring KeyName(UINT vk) {
    switch (vk) {
    case VK_UP: return L"Up"; case VK_DOWN: return L"Down"; case VK_LEFT: return L"Left"; case VK_RIGHT: return L"Right";
    case VK_PRIOR: return L"Page Up"; case VK_NEXT: return L"Page Down"; case VK_HOME: return L"Home"; case VK_END: return L"End";
    case VK_INSERT: return L"Insert"; case VK_DELETE: return L"Delete"; case VK_SPACE: return L"Space";
    }
    if (vk >= VK_F1 && vk <= VK_F24) return L"F" + std::to_wstring(vk - VK_F1 + 1);
    UINT sc = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    wchar_t b[64];
    if (sc && GetKeyNameTextW((LONG)(sc << 16), b, 64)) return b;
    return L"Key " + std::to_wstring(vk);
}
static std::wstring ComboName(const HotKey& h) {
    if (!h.vk) return L"Not set";
    std::wstring s;
    if (h.mods & MOD_CONTROL) s += L"Ctrl + ";
    if (h.mods & MOD_ALT) s += L"Alt + ";
    if (h.mods & MOD_SHIFT) s += L"Shift + ";
    if (h.mods & MOD_WIN) s += L"Win + ";
    return s + KeyName(h.vk);
}
static bool HkRepeats(int a) { return a == HK_VOLUP || a == HK_VOLDOWN || a == HK_BRIUP || a == HK_BRIDOWN; }
static int g_scRegistered = 0;
static void UnregisterHotkeys() { for (int i = 0; i < g_scRegistered; i++) UnregisterHotKey(g_hwnd, 100 + i); g_scRegistered = 0; }
static bool HkSameKeys(int i) {   // another row has the same keys
    for (int j = 0; j < (int)g_sc.size(); j++) if (j != i && g_sc[i].k.vk && g_sc[j].k.vk == g_sc[i].k.vk && g_sc[j].k.mods == g_sc[i].k.mods) return true;
    return false;
}
static void RegisterHotkeys() {
    UnregisterHotkeys();
    for (int i = 0; i < (int)g_sc.size() && i < 200; i++) {
        HotKey& k = g_sc[i].k; k.ok = false;
        if (k.vk) k.ok = RegisterHotKey(g_hwnd, 100 + i, k.mods | (HkRepeats(g_sc[i].act) ? 0 : MOD_NOREPEAT), k.vk) != 0;
    }
    g_scRegistered = (int)std::min<size_t>(g_sc.size(), 200);
}

// ---------------------------------------------------------------- tray
static HICON MakeGlyphIcon(Color c, int sz, bool micOff = false);
static HICON MakeTrayIcon() {
    UINT dpi = GetDpiForSystem();
    return MakeGlyphIcon(T.taskbarLight ? Color(255, 28, 28, 28) : Color(255, 255, 255, 255), GetSystemMetricsForDpi(SM_CXSMICON, dpi), g_micMutedNow && (g_micInd & 1));
}
static HICON MakeGlyphIcon(Color c, int sz, bool micOff) {   // the mixer mark, one colour (tray and Settings title bar); micOff: a red "off" badge in the corner
    Bitmap bmp(sz, sz, PixelFormat32bppARGB);
    {
        Graphics g(&bmp);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.Clear(Color(0, 0, 0, 0));
        float s = sz / 16.f;
        Pen line(c, 1.3f * s); line.SetStartCap(LineCapRound); line.SetEndCap(LineCapRound);
        SolidBrush br(c);
        float xs[3] = {3.5f, 8.f, 12.5f}, ks[3] = {10.f, 5.f, 8.5f};
        for (int i = 0; i < 3; i++) {
            g.DrawLine(&line, xs[i] * s, 2.f * s, xs[i] * s, 14.f * s);
            float r = 2.2f * s;
            g.FillEllipse(&br, xs[i] * s - r, ks[i] * s - r, 2 * r, 2 * r);
        }
        if (micOff) {   // a red disc with a white microphone (capsule, cradle, stem) crossed out, bottom right, cut out of the mark so it reads at 16 px
            float br2 = 4.4f * s, bx = 16 * s - br2 - 0.1f * s, by = 16 * s - br2 - 0.1f * s;
            g.SetCompositingMode(CompositingModeSourceCopy);
            SolidBrush clear(Color(0, 0, 0, 0)); g.FillEllipse(&clear, bx - br2 - 1.1f * s, by - br2 - 1.1f * s, 2 * (br2 + 1.1f * s), 2 * (br2 + 1.1f * s));
            g.SetCompositingMode(CompositingModeSourceOver);
            SolidBrush red(Color(255, 232, 64, 52)); g.FillEllipse(&red, bx - br2, by - br2, 2 * br2, 2 * br2);
            SolidBrush wh(Color(255, 255, 255, 255));
            float cw = 2.2f * s, ch = 3.4f * s, ct = by - br2 * 0.62f;   // the capsule
            { GraphicsPath cap; float r = cw / 2; cap.AddArc(bx - r, ct, cw, cw, 180, 180); cap.AddArc(bx - r, ct + ch - cw, cw, cw, 0, 180); cap.CloseFigure(); g.FillPath(&wh, &cap); }
            Pen cr(Color(255, 255, 255, 255), 0.75f * s); cr.SetStartCap(LineCapRound); cr.SetEndCap(LineCapRound);
            g.DrawArc(&cr, bx - 2.0f * s, ct + 0.9f * s, 4.0f * s, 3.2f * s, 0, 180);   // the cradle
            g.DrawLine(&cr, bx, ct + 4.1f * s, bx, ct + 5.0f * s);   // the stem
            Pen sr(Color(255, 232, 64, 52), 2.4f * s); sr.SetStartCap(LineCapRound); sr.SetEndCap(LineCapRound);
            Pen sl(Color(255, 255, 255, 255), 1.1f * s); sl.SetStartCap(LineCapRound); sl.SetEndCap(LineCapRound);
            float d = br2 * 0.62f;   // the slash, with a red edge so it stands off the microphone
            g.DrawLine(&sr, bx - d, by + d, bx + d, by - d); g.DrawLine(&sl, bx - d, by + d, bx + d, by - d);
        }
    }
    HICON h = nullptr;
    bmp.GetHICON(&h);
    return h;
}
// Keep the tray icon on the taskbar across updates. Windows 11 keeps "show on taskbar" per icon in
// HKCU\Control Panel\NotifyIconSettings\<id> (IsPromoted); a rebuilt exe can get a fresh, hidden entry.
static void SaveTrayPinned() {
    wchar_t v[8]; swprintf(v, 8, L"%d", g_trayPinned);
    WritePrivateProfileStringW(L"main", L"traypinned", v, g_iniPath.c_str());
}
static void TrayAdd();
static void UpdateTrayTip();
static void TrayReAdd() { Shell_NotifyIconW(NIM_DELETE, &g_nid); TrayAdd(); UpdateTrayTip(); }
static void TrayPinSync(bool enforce) {
    HKEY root;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\NotifyIconSettings", 0, KEY_READ | KEY_WRITE, &root) != ERROR_SUCCESS) return;
    std::vector<std::wstring> mine; std::vector<DWORD> vals;
    wchar_t name[256];
    for (DWORD i = 0;; i++) {
        DWORD nl = 256;
        if (RegEnumKeyExW(root, i, name, &nl, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        wchar_t path[1024] = {}; DWORD pl = sizeof(path);
        if (RegGetValueW(root, name, L"ExecutablePath", RRF_RT_REG_SZ, nullptr, path, &pl) != ERROR_SUCCESS) continue;
        size_t L = wcslen(path);
        if (L < 9 || _wcsicmp(path + L - 9, L"\\Knob.exe") != 0) continue;
        DWORD pr = 0, sz = sizeof(pr);
        RegGetValueW(root, name, L"IsPromoted", RRF_RT_REG_DWORD, nullptr, &pr, &sz);
        mine.push_back(name); vals.push_back(pr ? 1 : 0);
    }
    if (!mine.empty()) {
        bool anyOn = false, allSame = true;
        for (DWORD v : vals) { anyOn |= v != 0; allSame &= v == vals[0]; }
        if (g_trayPinned < 0) { g_trayPinned = anyOn ? 1 : 0; SaveTrayPinned(); }
        else if (!enforce && allSame && (int)vals[0] != g_trayPinned) { g_trayPinned = (int)vals[0]; SaveTrayPinned(); }   // you changed it
        else if (g_trayPinned == 1) {   // just started, or a new hidden entry appeared: put it back on the taskbar
            bool changed = false;
            for (size_t i = 0; i < mine.size(); i++) if (!vals[i]) {
                DWORD one = 1;
                if (RegSetKeyValueW(root, mine[i].c_str(), L"IsPromoted", REG_DWORD, &one, sizeof(one)) == ERROR_SUCCESS) changed = true;
            }
            if (changed) { RegCloseKey(root); TrayReAdd(); return; }   // Windows reads the setting when the icon is added
        }
    }
    RegCloseKey(root);
}
static void TrayAdd() {
    if (g_trayIcon) DestroyIcon(g_trayIcon);
    g_trayIcon = MakeTrayIcon();
    ZeroMemory(&g_nid, sizeof(g_nid));
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP | (g_trayGuidOk ? NIF_GUID : 0);
    g_nid.guidItem = KNOB_TRAY_GUID;   // same id across updates, so Windows keeps "show on taskbar"
    g_nid.uCallbackMessage = WM_APP_TRAY;
    g_nid.hIcon = g_trayIcon;
    lstrcpynW(g_nid.szTip, APP_NAME, ARRAYSIZE(g_nid.szTip));
    if (!Shell_NotifyIconW(NIM_ADD, &g_nid) && g_trayGuidOk) {
        Shell_NotifyIconW(NIM_DELETE, &g_nid);   // a stale icon with our id: clear it and try again
        if (!Shell_NotifyIconW(NIM_ADD, &g_nid)) {   // Windows won't take the id: plain icon
            g_trayGuidOk = false;
            g_nid.uFlags &= ~NIF_GUID;
            Shell_NotifyIconW(NIM_ADD, &g_nid);
        }
    }
    g_nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &g_nid);
}
static void UpdateTrayTip() {
    std::wstring tip = APP_NAME;
    int d = DefaultOut();
    if (d >= 0) {   // one fact per line: the speaker, its volume, its battery when it reports one
        tip += L"\n" + g_out[d].name;
        tip += g_out[d].mute ? std::wstring(L"\nVolume muted") : L"\nVolume " + std::to_wstring((int)lround(g_out[d].level * 100)) + L"%";
        if (g_out[d].battery >= 0) tip += L"\nBattery " + std::to_wstring(g_out[d].battery) + L"%";
    }
    int n = SelectedOutCount();
    if (n > 1) tip += L"\nPlaying on " + std::to_wstring(n) + L" outputs";
    if (g_micMutedNow && g_micInd) tip += L"\nMic muted";
    if (g_keepAwake) tip += L"\nKeeping awake";
    g_nid.uFlags = NIF_TIP | NIF_SHOWTIP | (g_trayGuidOk ? NIF_GUID : 0);
    lstrcpynW(g_nid.szTip, tip.c_str(), ARRAYSIZE(g_nid.szTip));
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}
static void UpdateTrayIcon() {
    HICON old = g_trayIcon;
    g_trayIcon = MakeTrayIcon();
    g_nid.uFlags = NIF_ICON | (g_trayGuidOk ? NIF_GUID : 0); g_nid.hIcon = g_trayIcon;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
    if (old) DestroyIcon(old);
}

// Listening, on a thread of its own. The tray icon never gets the mouse wheel, and the flyouts need the media, volume and lock
// keys without taking them, so Knob listens to raw mouse and keyboard input (INPUTSINK, listen only). That's every mouse movement
// in Windows (125-1000 a second) and every key press, so it's heard here, on a small thread with a message-only window, and only
// what matters goes on to the main thread: a wheel turn over the tray icon (WM_APP_TRAYWHEEL) or a key the flyouts use
// (WM_APP_FLYKEY). The main thread, which draws the flyouts, never sees plain mouse movement.
static DWORD g_inTid = 0; static HANDLE g_inThread = nullptr; static bool g_inMouse = false, g_inKeys = false;
enum { IN_SET = WM_APP + 1, IN_QUIT, IN_OSDHOOK };
static bool TrayIconHas(POINT pt) {
    NOTIFYICONIDENTIFIER id = {}; id.cbSize = sizeof(id);
    if (g_trayGuidOk) id.guidItem = KNOB_TRAY_GUID; else { id.hWnd = g_hwnd; id.uID = 1; }
    RECT r; return SUCCEEDED(Shell_NotifyIconGetRect(&id, &r)) && PtInRect(&r, pt);
}
// Windows' own bar, parked: the shell still shows it there on every brightness or volume key, and never for the light sensor.
// A narrow hook (Explorer's process only, out of context, on this thread) notes when it does: "that change was a key".
static HWND volatile g_osdHookWnd = nullptr;   // the parked bar the hook looks for (set by the main thread)
static volatile DWORD g_osdShownT = 0;         // when Windows last tried to show it
static void CALLBACK OsdShowHook(HWINEVENTHOOK, DWORD ev, HWND w, LONG obj, LONG, DWORD, DWORD) {
    HWND isl = g_osdHookWnd;
    if (!isl || !w || obj != OBJID_WINDOW) return;
    if (w != isl && GetAncestor(w, GA_ROOT) != isl) return;
    g_osdShownT = GetTickCount();
    if (g_hwnd) PostMessageW(g_hwnd, WM_APP_OSDSHOWN, ev, 0);
}
static LRESULT CALLBACK InputProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg != WM_INPUT) return DefWindowProcW(h, msg, wp, lp);
    RAWINPUT ri; UINT sz = sizeof(ri);
    if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &ri, &sz, sizeof(RAWINPUTHEADER)) == (UINT)-1) return DefWindowProcW(h, msg, wp, lp);
    if (ri.header.dwType == RIM_TYPEMOUSE) {   // only a wheel turn, and only over the icon
        POINT pt;
        if ((ri.data.mouse.usButtonFlags & RI_MOUSE_WHEEL) && GetCursorPos(&pt) && TrayIconHas(pt) && g_hwnd)
            PostMessageW(g_hwnd, WM_APP_TRAYWHEEL, (WPARAM)(INT_PTR)(SHORT)ri.data.mouse.usButtonData, 0);
    } else if (ri.header.dwType == RIM_TYPEKEYBOARD) {
        static std::map<USHORT, DWORD> down;   // held keys repeat: only the first press counts (a key whose release was never heard counts again after a moment)
        USHORT vk = ri.data.keyboard.VKey; DWORD now = GetTickCount();
        bool vol = vk >= VK_VOLUME_MUTE && vk <= VK_VOLUME_UP, media = vk >= VK_MEDIA_NEXT_TRACK && vk <= VK_MEDIA_PLAY_PAUSE;
        bool lock = vk == VK_CAPITAL || vk == VK_NUMLOCK || vk == VK_SCROLL || vk == VK_INSERT;
        if (ri.data.keyboard.Flags & RI_KEY_BREAK) down.erase(vk);
        else if (vol) { if (g_hwnd) PostMessageW(g_hwnd, WM_APP_FLYKEY, vk, 0); }   // volume keys: every press and repeat keeps the card up
        else if (media || lock) { auto it = down.find(vk); if (it == down.end() || now - it->second > 700) { down[vk] = now; if (g_hwnd) PostMessageW(g_hwnd, WM_APP_FLYKEY, vk, 0); } }
    }
    return DefWindowProcW(h, msg, wp, lp);
}
static DWORD WINAPI InputThread(LPVOID) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    WNDCLASSW wc = {}; wc.lpfnWndProc = InputProc; wc.hInstance = g_inst; wc.lpszClassName = L"KnobInput"; RegisterClassW(&wc);
    HWND w = CreateWindowExW(0, L"KnobInput", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, g_inst, nullptr);
    bool mouse = false, keys = false;
    HWINEVENTHOOK hShow = nullptr, hUncloak = nullptr; DWORD hookPid = 0;
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (m.hwnd == nullptr && m.message == IN_QUIT) break;
        if (m.hwnd == nullptr && m.message == IN_OSDHOOK) {   // the parked bar's process (0: not parked); a new Explorer means a new hook
            DWORD pid = (DWORD)m.wParam;
            if (pid != hookPid) {
                if (hShow) UnhookWinEvent(hShow); if (hUncloak) UnhookWinEvent(hUncloak); hShow = hUncloak = nullptr; hookPid = 0;
                if (pid) {
                    hShow = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, OsdShowHook, pid, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
                    hUncloak = SetWinEventHook(0x8018 /* EVENT_OBJECT_UNCLOAKED */, 0x8018, nullptr, OsdShowHook, pid, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
                    hookPid = pid;
                    LogLine(L"APP", hShow || hUncloak ? L"watching Windows' parked bar (key presses vs. the light sensor)" : L"watching Windows' parked bar FAILED");
                }
            }
            continue;
        }
        if (m.hwnd == nullptr && m.message == IN_SET && w) {   // what to listen to: mouse (only while there's a tray icon) and keys (while a flyout or the cards are on)
            bool wm = m.wParam != 0, wk = m.lParam != 0;
            if (wm != mouse) { RAWINPUTDEVICE rid = {0x01, 0x02, wm ? (DWORD)RIDEV_INPUTSINK : (DWORD)RIDEV_REMOVE, wm ? w : nullptr}; if (RegisterRawInputDevices(&rid, 1, sizeof(rid))) mouse = wm; }
            if (wk != keys) { RAWINPUTDEVICE rid = {0x01, 0x06, wk ? (DWORD)RIDEV_INPUTSINK : (DWORD)RIDEV_REMOVE, wk ? w : nullptr}; if (RegisterRawInputDevices(&rid, 1, sizeof(rid))) keys = wk; }
            continue;
        }
        DispatchMessageW(&m);
    }
    if (hShow) UnhookWinEvent(hShow);
    if (hUncloak) UnhookWinEvent(hUncloak);
    if (w) DestroyWindow(w);
    return 0;
}
static void InputSync() {
    if (!g_inThread) {
        HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        g_inThread = CreateThread(nullptr, 0, [](LPVOID r) -> DWORD { MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE); SetEvent((HANDLE)r); return InputThread(nullptr); }, ready, 0, &g_inTid);
        if (g_inThread) WaitForSingleObject(ready, 2000);   // its message queue exists before anything is posted to it
        CloseHandle(ready);
    }
    if (g_inTid) PostThreadMessageW(g_inTid, IN_SET, g_inMouse, g_inKeys);
}
static void TrayWheelListen() { g_inMouse = true; InputSync(); }
// A brightness change from Windows (WMI or the power setting) shows the card only if it was a key: Windows tried to show its
// parked bar within 400 ms of it. When the bar comes a moment later, the change waits for it; with no bar it was the light sensor.
static int g_briPendPct = -1; static std::wstring g_briPendName; static DWORD g_briPendT = 0;
static bool LevelCardUp();
static DWORD g_osdBarT = 0;   // Windows' bar is (as far as we can tell) still up: its last show, kept going by every key change that follows while it's up
static bool BriFromKey() {   // the bar was shown for this change (within 400 ms); or it's still up from a key a moment ago, volume or brightness:
    // the shell doesn't show its bar again while it's showing, so a brightness key right after (or during) a held volume key brings no new show
    DWORD now = GetTickCount();
    return (g_osdShownT && now - g_osdShownT <= 400) || (g_osdBarT && now - g_osdBarT <= 3000 && LevelCardUp());
}
static void PopLevel(bool bri, int pct, bool mute, const std::wstring& name);
static bool BriGateOn();
static void BriCardMaybe(int pct, const std::wstring& name) {
    if (!BriGateOn() || BriFromKey()) { KLog(L"FLY", L"brightness changed -> brightness card"); g_briPendPct = -1; KillTimer(g_hwnd, TIMER_BRIWAIT); PopLevel(true, pct, false, name); return; }
    g_briPendPct = pct; g_briPendName = name; g_briPendT = GetTickCount();   // no bar yet: wait a moment for it
    SetTimer(g_hwnd, TIMER_BRIWAIT, 400, nullptr);
}
static void OsdHookSync(HWND parked) {   // the hook follows the parked bar: on with it, off when it's given back
    g_osdHookWnd = parked;
    DWORD pid = 0; if (parked) GetWindowThreadProcessId(parked, &pid);
    if (!g_inThread) { if (!pid) return; InputSync(); }
    if (g_inTid) PostThreadMessageW(g_inTid, IN_OSDHOOK, pid, 0);
}
static void PopVolumeChanged(bool own = false);
static void PopBrightnessShortcut();
static DWORD g_volOwnT = 0;   // Knob's own volume shortcut, tray wheel or mute just moved it
static void TrayMuteToggle() {   // the default speaker's mute (middle-click on the icon, the Mute shortcut)
    int d = DefaultOut();
    if (d >= 0 && g_out[d].vol) { BOOL m = !g_out[d].mute; g_out[d].vol->SetMute(m, nullptr); g_out[d].mute = m; UpdateTrayTip(); g_volOwnT = GetTickCount(); PopVolumeChanged(true); }
}
static void TrayWheel(int delta) {   // a wheel turn over the icon: 2% per notch on the default speaker, like the volume keys
    NOTIFYICONIDENTIFIER id = {}; id.cbSize = sizeof(id);
    if (g_trayGuidOk) id.guidItem = KNOB_TRAY_GUID; else { id.hWnd = g_hwnd; id.uID = 1; }
    RECT r; POINT pt;
    if (!GetCursorPos(&pt) || FAILED(Shell_NotifyIconGetRect(&id, &r)) || !PtInRect(&r, pt)) return;
    static int acc = 0; static DWORD lastT = 0;   // fine-scrolling wheels send small steps: add them up to whole notches
    DWORD now = GetTickCount(); if (now - lastT > 400) acc = 0; lastT = now;
    acc += delta;
    int notches = acc / WHEEL_DELTA; if (!notches) return;
    acc -= notches * WHEEL_DELTA;
    int d = DefaultOut(); if (d < 0 || !g_out[d].vol) return;
    int pct = (int)lround(g_out[d].level * 100) + notches * 2;
    SetEndpointLevel(g_out[d], std::max(0, std::min(100, pct)) / 100.f);
    UpdateTrayTip();
    g_volOwnT = GetTickCount(); PopVolumeChanged(true);   // the volume card, also at 0 or 100 where nothing changes
}

// ---------------------------------------------------------------- painting
static void AddRound(GraphicsPath& p, RectF r, float rad) {
    float d = std::min(rad * 2, std::min(r.Width, r.Height));
    if (d <= 0.5f) { p.AddRectangle(r); return; }
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    p.CloseFigure();
}
static void FillRound(Graphics& g, Color c, RectF r, float rad) { if (!c.GetA()) return; SolidBrush b(c); GraphicsPath p; AddRound(p, r, rad); g.FillPath(&b, &p); }

static void Text(Graphics& g, const wchar_t* s, Font* f, Color c, RectF r, StringAlignment h = StringAlignmentNear) {
    StringFormat sf;
    sf.SetAlignment(h);
    sf.SetLineAlignment(StringAlignmentCenter);
    sf.SetTrimming(StringTrimmingEllipsisCharacter);
    sf.SetFormatFlags(StringFormatFlagsNoWrap);
    SolidBrush b(c);
    g.DrawString(s, -1, f, r, &sf, &b);
}
static void TextWrap(Graphics& g, const wchar_t* s, Font* f, Color c, RectF r) {   // top-aligned, wraps, ellipsis on overflow
    StringFormat sf;
    sf.SetTrimming(StringTrimmingEllipsisWord);
    sf.SetFormatFlags(StringFormatFlagsLineLimit);
    SolidBrush b(c);
    g.DrawString(s, -1, f, r, &sf, &b);
}
static void PillText(Graphics& g, const wchar_t* s, Font* f, Color c, RectF r, StringAlignment h = StringAlignmentNear) { Text(g, s, f, c, RectF(r.X, r.Y - S(1), r.Width, r.Height), h); }
static float TextW(Graphics& g, const wchar_t* s, Font* f) { RectF out; g.MeasureString(s, -1, f, PointF(0, 0), &out); return out.Width; }
// ---------------------------------------------------------------- line icons
// The same 20-unit SVG icon set as the Knob UI design, parsed once and drawn with GDI+,
// so the app looks like the design and doesn't depend on which icon font Windows has.
static const struct { const char* n; const char* s; } ICONS[] = {
    {"sunLow", "<circle cx=\"10\" cy=\"10\" r=\"3\"/><path d=\"M10 4.5v.5M10 15v.5M4.5 10h.5M15 10h.5M6.1 6.1l.4.4M13.5 13.5l.4.4M6.1 13.9l.4-.4M13.5 6.5l.4-.4\"/>"},
    {"moon", "<path d=\"M15.5 12.5A6.5 6.5 0 0 1 7.5 4.5a6.5 6.5 0 1 0 8 8z\"/>"},
    {"speaker", "<path d=\"M3 7.5h2.5L9.5 4v12l-4-3.5H3z\"/><path d=\"M12.5 7.5a3.5 3.5 0 0 1 0 5\"/><path d=\"M14.8 5.2a6.8 6.8 0 0 1 0 9.6\"/>"},
    {"speaker0", "<path d=\"M3 7.5h2.5L9.5 4v12l-4-3.5H3z\"/>"},
    {"speaker1", "<path d=\"M3 7.5h2.5L9.5 4v12l-4-3.5H3z\"/><path d=\"M12.5 7.5a3.5 3.5 0 0 1 0 5\"/>"},
    {"speakerOff", "<path d=\"M3 7.5h2.5L9.5 4v12l-4-3.5H3z\"/><path d=\"M13 8l4 4M17 8l-4 4\"/>"},
    {"headphones", "<path d=\"M3.5 13.5V10a6.5 6.5 0 0 1 13 0v3.5\"/><path d=\"M3.5 12.5h2v4h-1a1 1 0 0 1-1-1zM16.5 12.5h-2v4h1a1 1 0 0 0 1-1z\"/>"},
    {"mic", "<rect x=\"7.5\" y=\"2.5\" width=\"5\" height=\"9\" rx=\"2.5\"/><path d=\"M4.5 9.5a5.5 5.5 0 0 0 11 0M10 15v2.5\"/>"},
    {"micOff", "<rect x=\"7.5\" y=\"2.5\" width=\"5\" height=\"9\" rx=\"2.5\"/><path d=\"M4.5 9.5a5.5 5.5 0 0 0 11 0M10 15v2.5M3 3l14 14\"/>"},
    {"sun", "<circle cx=\"10\" cy=\"10\" r=\"3\"/><path d=\"M10 2.5v1.5M10 16v1.5M2.5 10H4M16 10h1.5M4.7 4.7l1 1M14.3 14.3l1 1M4.7 15.3l1-1M14.3 5.7l1-1\"/>"},
    {"contrast", "<circle cx=\"10\" cy=\"10\" r=\"6.5\"/><path d=\"M10 3.5a6.5 6.5 0 0 1 0 13z\" fill=\"currentColor\"/>"},
    {"rotate", "<path d=\"M4 10a6 6 0 1 0 1.8-4.3\"/><path d=\"M4.5 3v3.5H8\"/>"},
    {"monitor", "<rect x=\"2.5\" y=\"3.5\" width=\"15\" height=\"10\" rx=\"1.5\"/><path d=\"M7 16.5h6M10 13.5v3\"/>"},
    {"apps", "<rect x=\"3\" y=\"3\" width=\"5.5\" height=\"5.5\" rx=\"1.2\"/><rect x=\"11.5\" y=\"3\" width=\"5.5\" height=\"5.5\" rx=\"1.2\"/><rect x=\"3\" y=\"11.5\" width=\"5.5\" height=\"5.5\" rx=\"1.2\"/><rect x=\"11.5\" y=\"11.5\" width=\"5.5\" height=\"5.5\" rx=\"1.2\"/>"},
    {"chevron", "<path d=\"M6 8l4 4 4-4\"/>"},
    {"gear", "<circle cx=\"10\" cy=\"10\" r=\"2.5\"/><path d=\"M8.6 2.6h2.8l.4 2 1.4.8 1.9-.7 1.4 2.4-1.5 1.3v1.6l1.5 1.3-1.4 2.4-1.9-.7-1.4.8-.4 2H8.6l-.4-2-1.4-.8-1.9.7-1.4-2.4L5 10.8V9.2L3.5 7.9l1.4-2.4 1.9.7 1.4-.8z\"/>"},
    {"bell", "<path d=\"M5.5 13.5v-4a4.5 4.5 0 0 1 9 0v4l1.5 1.5h-12z\"/><path d=\"M8.5 17h3\"/>"},
    {"eye", "<path d=\"M2 10s3-5.5 8-5.5S18 10 18 10s-3 5.5-8 5.5S2 10 2 10z\"/><circle cx=\"10\" cy=\"10\" r=\"2.2\"/>"},
    {"power", "<path d=\"M10 2.5v6.5\"/><path d=\"M14.5 5.2a6.5 6.5 0 1 1-9 0\"/>"},
    {"open", "<path d=\"M11 3.5h5.5V9M16.5 3.5L9.5 10.5\"/><path d=\"M14 12v3.5a1 1 0 0 1-1 1H4.5a1 1 0 0 1-1-1V7a1 1 0 0 1 1-1H8\"/>"},
    {"exit", "<path d=\"M5 5l10 10M15 5L5 15\"/>"},
    {"timer", "<circle cx=\"10\" cy=\"11\" r=\"6\"/><path d=\"M10 8v3l2 1.5M8 2.5h4\"/>"},
    {"plus", "<path d=\"M10 4v12M4 10h12\"/>"},
    {"check", "<path d=\"M4 10.5l3.5 3.5L16 6\"/>"},
    {"save", "<path d=\"M4 4h9l3 3v9H4z\"/><path d=\"M7 4v4h5V4M7 16v-5h6v5\"/>"},
    {"pencil", "<path d=\"M13.5 4.5l2 2L8 14l-3 1 1-3z\"/>"},
    {"trash", "<path d=\"M4.5 6h11M8 6V4h4v2M6 6l.8 10h6.4L14 6\"/>"},
    {"keyboard", "<rect x=\"2.5\" y=\"5\" width=\"15\" height=\"10\" rx=\"1.5\"/><path d=\"M5.5 8h1M8.5 8h1M11.5 8h1M14 8h.5M6 12h8\"/>"},
    {"palette", "<path d=\"M10 3a7 7 0 1 0 0 14c1 0 1.5-.8 1.2-1.6-.4-1 .2-1.9 1.3-1.9H14a3 3 0 0 0 3-3C17 6 14 3 10 3z\"/><circle cx=\"6.5\" cy=\"9.5\" r=\"1\"/><circle cx=\"9\" cy=\"6.5\" r=\"1\"/><circle cx=\"12.5\" cy=\"7\" r=\"1\"/>"},
    {"info", "<circle cx=\"10\" cy=\"10\" r=\"7\"/><path d=\"M10 9v4.5M10 6.5v.2\"/>"},
    {"refresh", "<path d=\"M16 10a6 6 0 1 1-1.8-4.3\"/><path d=\"M16 3.5V7h-3.5\"/>"},
    {"identify", "<rect x=\"2.5\" y=\"3.5\" width=\"15\" height=\"10\" rx=\"1.5\"/><path d=\"M9 6.8l1.2-.8v5\"/><path d=\"M7 16.5h6\"/>"},
    {"laptop", "<rect x=\"4\" y=\"4.5\" width=\"12\" height=\"8\" rx=\"1.2\"/><path d=\"M2.5 15.5h15\"/>"},
    {"earbuds", "<path d=\"M6.5 4.5A2.5 2.5 0 0 1 9 7v1a2.5 2.5 0 0 1-2 2.45V15a1 1 0 0 1-2 0V9.2A2.5 2.5 0 0 1 4 7a2.5 2.5 0 0 1 2.5-2.5z\"/><path d=\"M13.5 4.5A2.5 2.5 0 0 0 11 7v1a2.5 2.5 0 0 0 2 2.45V15a1 1 0 0 0 2 0V9.2A2.5 2.5 0 0 0 16 7a2.5 2.5 0 0 0-2.5-2.5z\"/>"},
    {"speakerBox", "<rect x=\"5\" y=\"2.5\" width=\"10\" height=\"15\" rx=\"2\"/><circle cx=\"10\" cy=\"11.5\" r=\"3\"/><circle cx=\"10\" cy=\"6\" r=\".9\" fill=\"currentColor\" stroke=\"none\"/>"},
    {"usb", "<path d=\"M10 3v11\"/><path d=\"M8 5l2-2 2 2\"/><path d=\"M10 11.5L6.5 9.5V7.5M10 10l3.5-2V6.5\"/><circle cx=\"10\" cy=\"15.8\" r=\"1.6\"/>"},
    {"wave", "<path d=\"M2.5 10h2.2l2-5 3 10 3-8 1.8 3h3\"/>"},
    {"bt", "<path d=\"M7 7l6 6-3 3V4l3 3-6 6\"/>"},
    {"awake", "<path d=\"M4 8.5h10v3.5a4 4 0 0 1-4 4H8a4 4 0 0 1-4-4z\"/><path d=\"M14 9.5h1a2 2 0 0 1 0 4h-1\"/><path d=\"M7.5 3.5v2.5\"/><path d=\"M10.5 3.5v2.5\"/>"},
    {"mixer", "<path d=\"M5 3v14M10 3v14M15 3v14\"/><circle cx=\"5\" cy=\"12\" r=\"1.8\" fill=\"currentColor\" stroke=\"none\"/><circle cx=\"10\" cy=\"7\" r=\"1.8\" fill=\"currentColor\" stroke=\"none\"/><circle cx=\"15\" cy=\"10.5\" r=\"1.8\" fill=\"currentColor\" stroke=\"none\"/>"},
};
static const struct { const char* n; const char* s; } ICONS_EXTRA[] = {
    {"budL", "<path d=\"M12.8 7.2C12.8 4.7 11 3 8.6 3 6 3 4.2 4.9 4.2 7.1c0 2.3 1.7 4 3.9 4 .7 0 1.3-.2 1.8-.5v5a1.45 1.45 0 0 0 2.9 0z\"/><path d=\"M7 6.2v1.8\"/>"},
    {"budR", "<path d=\"M7.2 7.2C7.2 4.7 9 3 11.4 3 14 3 15.8 4.9 15.8 7.1c0 2.3-1.7 4-3.9 4-.7 0-1.3-.2-1.8-.5v5a1.45 1.45 0 0 1-2.9 0z\"/><path d=\"M13 6.2v1.8\"/>"},
    {"budCase", "<rect x=\"3.5\" y=\"4\" width=\"13\" height=\"12\" rx=\"3\"/><path d=\"M3.5 8.5h13M9 11.5h2\"/>"},
    {"image", "<rect x=\"3\" y=\"4\" width=\"14\" height=\"12\" rx=\"2\"/><circle cx=\"7.5\" cy=\"8.5\" r=\"1.3\"/><path d=\"M3.5 14l4-4 3 3 2-2 4 4\"/>"},
    {"back", "<path d=\"M12 5l-5 5 5 5\"/>"},
    {"chevRight", "<path d=\"M8 6l4 4-4 4\"/>"},
    {"chevUp", "<path d=\"M6 12l4-4 4 4\"/>"},
    {"mFlyout", "<rect x=\"3\" y=\"11\" width=\"14\" height=\"6\" rx=\"2\"/><path d=\"M6 14h5\"/><path d=\"M3 4.5h14M3 7.5h9\"/>"},
    {"mShuf", "<path d=\"M3 6h3c3 0 5 8 8 8h3\"/><path d=\"M3 14h3c1.3 0 2.4-1.5 3.4-3.2M11.6 9.2C12.6 7.5 13.7 6 15 6h2\"/><path d=\"M15.5 4l2 2-2 2M15.5 12l2 2-2 2\"/>"},
    {"mRep", "<path d=\"M4 9V8a2 2 0 0 1 2-2h10\"/><path d=\"M14 4l2 2-2 2\"/><path d=\"M16 11v1a2 2 0 0 1-2 2H4\"/><path d=\"M6 16l-2-2 2-2\"/>"},
    {"mPlay", "<path d=\"M7 5.2v9.6l7.6-4.8z\" fill=\"currentColor\" stroke=\"none\"/>"},
    {"mPause", "<rect x=\"6\" y=\"5\" width=\"2.6\" height=\"10\" rx=\".8\" fill=\"currentColor\" stroke=\"none\"/><rect x=\"11.4\" y=\"5\" width=\"2.6\" height=\"10\" rx=\".8\" fill=\"currentColor\" stroke=\"none\"/>"},
    {"mPrev", "<path d=\"M5.5 5v10\"/><path d=\"M15 5.4v9.2L8 10z\" fill=\"currentColor\" stroke=\"none\"/>"},
    {"mouse", "<rect x=\"6\" y=\"3\" width=\"8\" height=\"14\" rx=\"4\"/><path d=\"M10 3v4\"/>"},
    {"gamepad", "<path d=\"M6.5 6.5h7a3.5 3.5 0 0 1 3.4 2.7l.9 4a2 2 0 0 1-3.4 1.8L12.5 13h-5l-1.9 2a2 2 0 0 1-3.4-1.8l.9-4a3.5 3.5 0 0 1 3.4-2.7z\"/><path d=\"M6.5 9v2.5M5.25 10.25h2.5M13 9.5h.01M14.5 11h.01\"/>"},
    {"phone", "<rect x=\"6\" y=\"2.5\" width=\"8\" height=\"15\" rx=\"1.8\"/><path d=\"M9 15h2\"/>"},
    {"sliders", "<path d=\"M3 7h6.2M13.8 7H17M3 13h2.2M9.8 13H17\"/><circle cx=\"11.5\" cy=\"7\" r=\"2.1\"/><circle cx=\"7.5\" cy=\"13\" r=\"2.1\"/>"},
    {"btOff", "<path d=\"M7 7l6 6-3 3V4l3 3-6 6\"/><path d=\"M4 3.5l12 13\"/>"},
    {"mNext", "<path d=\"M14.5 5v10\"/><path d=\"M5 5.4v9.2L12 10z\" fill=\"currentColor\" stroke=\"none\"/>"},
};
struct IcoPart { GraphicsPath* path; bool fill, stroke; };
static std::map<std::string, std::vector<IcoPart>> g_icoCache;
static std::string IcoAttr(const std::string& tag, const char* name) {
    std::string key = std::string(" ") + name + "=\"";
    size_t a = tag.find(key); if (a == std::string::npos) return "";
    a += key.size(); size_t b = tag.find('"', a);
    return b == std::string::npos ? "" : tag.substr(a, b - a);
}
static float IcoNum(const std::string& s, size_t& i, bool* ok = nullptr) {   // SVG number: "1.2", "-.8", ".4.4" is two numbers
    while (i < s.size() && (s[i] == ' ' || s[i] == ',')) i++;
    size_t st = i; bool dot = false;
    if (i < s.size() && (s[i] == '-' || s[i] == '+')) i++;
    while (i < s.size() && (isdigit((unsigned char)s[i]) || (s[i] == '.' && !dot))) { if (s[i] == '.') dot = true; i++; }
    if (ok) *ok = i > st;
    return i > st ? (float)atof(s.substr(st, i - st).c_str()) : 0.f;
}
static void IcoArc(GraphicsPath& p, float x1, float y1, float rx, float ry, int fa, int fs, float x2, float y2) {
    if (rx <= 0 || ry <= 0 || (x1 == x2 && y1 == y2)) { p.AddLine(x1, y1, x2, y2); return; }
    double xp = (x1 - x2) / 2.0, yp = (y1 - y2) / 2.0;
    double lam = xp * xp / (rx * rx) + yp * yp / (ry * ry);
    if (lam > 1) { rx = (float)(rx * sqrt(lam)); ry = (float)(ry * sqrt(lam)); }
    double num = (double)rx * rx * ry * ry - (double)rx * rx * yp * yp - (double)ry * ry * xp * xp;
    double den = (double)rx * rx * yp * yp + (double)ry * ry * xp * xp;
    double co = (fa != fs ? 1 : -1) * sqrt(std::max(0.0, num / den));
    double cxp = co * rx * yp / ry, cyp = -co * ry * xp / rx;
    double cx = cxp + (x1 + x2) / 2.0, cy = cyp + (y1 + y2) / 2.0;
    double t1 = atan2((yp - cyp) / ry, (xp - cxp) / rx), t2 = atan2((-yp - cyp) / ry, (-xp - cxp) / rx);
    double dt = t2 - t1;
    if (fs && dt < 0) dt += 2 * 3.14159265358979; else if (!fs && dt > 0) dt -= 2 * 3.14159265358979;
    p.AddArc((REAL)(cx - rx), (REAL)(cy - ry), 2 * rx, 2 * ry, (REAL)(t1 * 180 / 3.14159265358979), (REAL)(dt * 180 / 3.14159265358979));
}
static GraphicsPath* IcoParsePath(const std::string& d) {
    GraphicsPath* p = new GraphicsPath();
    float cx = 0, cy = 0, sx = 0, sy = 0, lcx = 0, lcy = 0; char cmd = 0; size_t i = 0; bool open = false;
    auto lineTo = [&](float x, float y) { p->AddLine(cx, cy, x, y); cx = x; cy = y; open = true; };
    while (i < d.size()) {
        while (i < d.size() && (d[i] == ' ' || d[i] == ',')) i++;
        if (i >= d.size()) break;
        if (isalpha((unsigned char)d[i])) cmd = d[i++];
        bool rel = islower((unsigned char)cmd) != 0; char C = (char)toupper((unsigned char)cmd);
        if (C == 'Z') { p->CloseFigure(); cx = sx; cy = sy; open = false; continue; }
        bool ok = true;
        if (C == 'M') {
            float x = IcoNum(d, i, &ok), y = IcoNum(d, i); if (!ok) break;
            if (rel) { x += cx; y += cy; }
            p->StartFigure(); cx = sx = x; cy = sy = y; open = false;
            cmd = rel ? 'l' : 'L';   // extra pairs after a move are lines
        } else if (C == 'L') { float x = IcoNum(d, i, &ok), y = IcoNum(d, i); if (!ok) break; if (rel) { x += cx; y += cy; } lineTo(x, y); }
        else if (C == 'H') { float x = IcoNum(d, i, &ok); if (!ok) break; lineTo(rel ? cx + x : x, cy); }
        else if (C == 'V') { float y = IcoNum(d, i, &ok); if (!ok) break; lineTo(cx, rel ? cy + y : y); }
        else if (C == 'C') {
            float v[6]; for (float& x : v) { x = IcoNum(d, i, &ok); if (!ok) break; } if (!ok) break;
            if (rel) for (int k = 0; k < 6; k++) v[k] += k % 2 ? cy : cx;
            p->AddBezier(cx, cy, v[0], v[1], v[2], v[3], v[4], v[5]); lcx = v[2]; lcy = v[3]; cx = v[4]; cy = v[5]; open = true; continue;
        } else if (C == 'S') {   // smooth curve: first control point mirrors the previous one
            float v[4]; for (float& x : v) { x = IcoNum(d, i, &ok); if (!ok) break; } if (!ok) break;
            if (rel) for (int k = 0; k < 4; k++) v[k] += k % 2 ? cy : cx;
            float c1x = 2 * cx - lcx, c1y = 2 * cy - lcy;
            p->AddBezier(cx, cy, c1x, c1y, v[0], v[1], v[2], v[3]); lcx = v[0]; lcy = v[1]; cx = v[2]; cy = v[3]; open = true; continue;
        } else if (C == 'A') {
            float rx = IcoNum(d, i, &ok); if (!ok) break; float ry = IcoNum(d, i); IcoNum(d, i);
            int fa = (int)IcoNum(d, i), fs = (int)IcoNum(d, i); float x = IcoNum(d, i), y = IcoNum(d, i);
            if (rel) { x += cx; y += cy; }
            IcoArc(*p, cx, cy, rx, ry, fa, fs, x, y); cx = x; cy = y; open = true;
        } else { i++; }
        lcx = cx; lcy = cy;
    }
    (void)open;
    return p;
}
static const std::vector<IcoPart>& IcoGet(const char* name) {
    auto it = g_icoCache.find(name);
    if (it != g_icoCache.end()) return it->second;
    const char* src = nullptr;
    for (auto& x : ICONS) if (!strcmp(x.n, name)) src = x.s;
    for (auto& x : ICONS_EXTRA) if (!strcmp(x.n, name)) src = x.s;
    std::vector<IcoPart> parts;
    std::string s = src ? src : "";
    size_t a = 0;
    while ((a = s.find('<', a)) != std::string::npos) {
        size_t b = s.find('>', a); if (b == std::string::npos) break;
        std::string tag = s.substr(a, b - a + 1); a = b + 1;
        IcoPart pt{nullptr, IcoAttr(tag, "fill") == "currentColor", IcoAttr(tag, "stroke") != "none"};
        if (!tag.compare(0, 5, "<path")) pt.path = IcoParsePath(IcoAttr(tag, "d"));
        else if (!tag.compare(0, 7, "<circle")) {
            float x = (float)atof(IcoAttr(tag, "cx").c_str()), y = (float)atof(IcoAttr(tag, "cy").c_str()), r = (float)atof(IcoAttr(tag, "r").c_str());
            pt.path = new GraphicsPath(); pt.path->AddEllipse(x - r, y - r, 2 * r, 2 * r);
        } else if (!tag.compare(0, 5, "<rect")) {
            float x = (float)atof(IcoAttr(tag, "x").c_str()), y = (float)atof(IcoAttr(tag, "y").c_str());
            float w = (float)atof(IcoAttr(tag, "width").c_str()), h = (float)atof(IcoAttr(tag, "height").c_str()), r = (float)atof(IcoAttr(tag, "rx").c_str());
            pt.path = new GraphicsPath();
            if (r <= 0) pt.path->AddRectangle(RectF(x, y, w, h));
            else { float d2 = 2 * r; pt.path->AddArc(x, y, d2, d2, 180, 90); pt.path->AddArc(x + w - d2, y, d2, d2, 270, 90);
                   pt.path->AddArc(x + w - d2, y + h - d2, d2, d2, 0, 90); pt.path->AddArc(x, y + h - d2, d2, d2, 90, 90); pt.path->CloseFigure(); }
        }
        if (pt.path) parts.push_back(pt);
    }
    return g_icoCache[name] = parts;
}
// draws a design icon centred on (cx, cy); size in pixels (already scaled), like the design's ic(name, size)
static void IconVec(Graphics& g, const char* name, float size, Color c, float cx, float cy, float rot) {
    const auto& parts = IcoGet(name);
    float k = size / 20.f;
    Matrix m; m.Translate(cx, cy); if (rot) m.Rotate(rot); m.Scale(k, k); m.Translate(-10, -10);   // points go to pixels first, so curves stay smooth
    Pen pen(c, 1.5f * k); pen.SetStartCap(LineCapRound); pen.SetEndCap(LineCapRound); pen.SetLineJoin(LineJoinRound);
    SolidBrush br(c);
    for (auto& p : parts) {
        GraphicsPath* q = p.path->Clone(); q->Transform(&m);
        if (p.fill) g.FillPath(&br, q);
        if (p.stroke) g.DrawPath(&pen, q);
        delete q;
    }
}
// Icons are drawn 4x larger and averaged down, so thin strokes look the same as in a browser; results are cached.
static std::map<std::string, Bitmap*> g_icoBmp;
static void Icon(Graphics& g, const char* name, float size, Color c, float cx, float cy, float rot = 0) {
    int box = (int)ceilf(size) + 4; const int SS = 4;
    char key[160]; snprintf(key, sizeof key, "%s|%.2f|%08x|%.0f", name, size, (unsigned)c.GetValue(), rot);
    Bitmap*& bm = g_icoBmp[key];
    if (!bm) {
        if (g_icoBmp.size() > 600) { for (auto& x : g_icoBmp) if (x.second && x.second != bm) delete x.second; g_icoBmp.clear(); return Icon(g, name, size, c, cx, cy, rot); }
        Bitmap big(box * SS, box * SS, PixelFormat32bppPARGB);
        { Graphics bg(&big); bg.Clear(Color(0, 0, 0, 0)); bg.SetSmoothingMode(SmoothingModeAntiAlias); bg.SetPixelOffsetMode(PixelOffsetModeHalf);
          IconVec(bg, name, size * SS, Color(255, c.GetR(), c.GetG(), c.GetB()), box * SS / 2.f, box * SS / 2.f, rot); }
        bm = new Bitmap(box, box, PixelFormat32bppPARGB);
        BitmapData sd, dd; Rect rs(0, 0, box * SS, box * SS), rd(0, 0, box, box);
        big.LockBits(&rs, ImageLockModeRead, PixelFormat32bppPARGB, &sd); bm->LockBits(&rd, ImageLockModeWrite, PixelFormat32bppPARGB, &dd);
        for (int y = 0; y < box; y++) for (int x = 0; x < box; x++) {
            unsigned a = 0, r = 0, gg = 0, b = 0;
            for (int j = 0; j < SS; j++) { const BYTE* p = (const BYTE*)sd.Scan0 + (y * SS + j) * sd.Stride + x * SS * 4;
                for (int i = 0; i < SS; i++, p += 4) { b += p[0]; gg += p[1]; r += p[2]; a += p[3]; } }
            const unsigned n = SS * SS, al = c.GetA();
            BYTE* q = (BYTE*)dd.Scan0 + y * dd.Stride + x * 4;
            q[0] = (BYTE)(b / n * al / 255); q[1] = (BYTE)(gg / n * al / 255); q[2] = (BYTE)(r / n * al / 255); q[3] = (BYTE)(a / n * al / 255);
        }
        big.UnlockBits(&sd); bm->UnlockBits(&dd);
    }
    float x = floorf(cx - box / 2.f + 0.5f), y = floorf(cy - box / 2.f + 0.5f);
    InterpolationMode im = g.GetInterpolationMode(); PixelOffsetMode po = g.GetPixelOffsetMode();
    Matrix wm; g.GetTransform(&wm);
    g.SetInterpolationMode(wm.IsIdentity() ? InterpolationModeNearestNeighbor : InterpolationModeHighQualityBilinear); g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.DrawImage(bm, x, y, (REAL)box, (REAL)box);
    g.SetInterpolationMode(im); g.SetPixelOffsetMode(po);
}
static const char* GlyphIcon(wchar_t ch) {   // the old Segoe glyph codes, mapped onto the design's icons
    switch (ch) {
    case 0xE767: return "speaker"; case 0xE74F: return "speakerOff"; case 0xE720: return "mic"; case 0xEC54: return "micOff";
    case 0xE7F5: return "speakerBox"; case 0xE7F6: return "headphones"; case 0xE7F4: return "monitor"; case 0xE706: return "sun";
    case 0xE793: return "contrast"; case 0xE7AD: return "rotate"; case 0xE71D: return "apps"; case 0xE70D: return "chevron";
    case 0xE70E: return "chevUp"; case 0xE713: return "gear"; case 0xEA8F: return "bell"; case 0xE9E9: return "mixer";
    case 0xE72C: return "refresh"; case 0xE890: return "eye"; case 0xE7E8: return "power"; case 0xE711: return "exit";
    case 0xE8A7: return "open"; case 0xE916: return "timer"; case 0xE74E: return "save"; case 0xE708: return "moon";
    case 0xEC8A: return "sunLow"; case 0xE73E: return "check"; case 0xE710: return "plus"; case 0xE76C: return "chevRight";
    case 0xE72B: return "back"; case 0xE70F: return "pencil"; case 0xE74D: return "trash"; case 0xE765: return "keyboard";
    case 0xE790: return "palette"; case 0xE946: return "info";
    }
    return nullptr;
}
static void Glyph(Graphics& g, wchar_t ch, Font* f, Color c, float cx, float cy) {
    if (const char* n = GlyphIcon(ch)) { Icon(g, n, f->GetSize(), c, cx, cy); return; }
    wchar_t s[2] = {ch, 0};
    Text(g, s, f, c, RectF(cx - S(16), cy - S(16), S(32), S(32)), StringAlignmentCenter);
}
static void SpacedText(Graphics& g, const wchar_t* s, Font* f, Color c, float x, float cy, float spacing) {   // uppercase section labels
    StringFormat sf(StringFormat::GenericTypographic());
    sf.SetLineAlignment(StringAlignmentCenter);
    SolidBrush b(c);
    for (const wchar_t* p = s; *p; p++) {
        wchar_t ch[2] = {*p, 0};
        RectF m; g.MeasureString(ch, 1, f, PointF(0, 0), &sf, &m);
        g.DrawString(ch, 1, f, RectF(x, cy - S(8), m.Width + S(2), S(16)), &sf, &b);
        x += (*p == L' ' ? S(3) : m.Width) + spacing;
    }
}
static void Shadow(Graphics& g, RectF r, float rad) {
    for (int i = 3; i >= 1; i--) {
        float o = S(i * 3.f);
        FillRound(g, Color((BYTE)(T.dark ? 22 : 12), 0, 0, 0), RectF(r.X - o * 0.5f, r.Y - o * 0.2f + S(4), r.Width + o, r.Height + o), rad + o * 0.5f);
    }
}

static void DrawSlider(Graphics& g, RectF r, float v, bool dim, int state /*0 rest,1 hover,2 drag*/, bool win11 = false) {   // win11: the Settings window's slider
    v = std::max(0.f, std::min(1.f, v));
    float cy = r.Y + r.Height / 2;
    float fx = r.X + r.Width * v;
    Color ac = dim ? T.t3 : T.accent;
    if (!win11) {   // thin rail + white handle with a soft accent halo
        float th = S(3);
        FillRound(g, T.rail, RectF(r.X, cy - th / 2, r.Width, th), th / 2);
        if (fx > r.X + 1) FillRound(g, ac, RectF(r.X, cy - th / 2, fx - r.X, th), th / 2);
        float R = S(7), halo = state == 2 ? S(8) : state == 1 ? S(6) : S(4);
        if (!dim) { SolidBrush hb(WithAlpha(T.accent, state == 2 ? 46 : state == 1 ? 56 : 61)); g.FillEllipse(&hb, fx - R - halo, cy - R - halo, 2 * (R + halo), 2 * (R + halo)); }
        SolidBrush sh(Color(90, 0, 0, 0)); g.FillEllipse(&sh, fx - R, cy - R + S(1), 2 * R, 2 * R);
        SolidBrush wb(Color(255, 255, 255, 255)); g.FillEllipse(&wb, fx - R, cy - R, 2 * R, 2 * R);
        return;
    }
    float th = S(4);   // Windows 11 slider
    FillRound(g, T.track, RectF(r.X, cy - th / 2, r.Width, th), th / 2);
    if (fx > r.X + 1) FillRound(g, ac, RectF(r.X, cy - th / 2, fx - r.X, th), th / 2);
    float R = S(10);
    SolidBrush shadow(Color(50, 0, 0, 0));
    g.FillEllipse(&shadow, fx - R, cy - R + S(1), 2 * R, 2 * R);
    SolidBrush thumb(T.thumb);
    g.FillEllipse(&thumb, fx - R, cy - R, 2 * R, 2 * R);
    Pen ring(T.subtle2, S(1));
    g.DrawEllipse(&ring, fx - R, cy - R, 2 * R, 2 * R);
    float r2 = state == 2 ? S(4) : state == 1 ? S(6) : S(5);
    SolidBrush ab(ac);
    g.FillEllipse(&ab, fx - r2, cy - r2, 2 * r2, 2 * r2);
}
static void DrawValue(Graphics& g, RectF r, int v) {
    wchar_t pct[8]; swprintf(pct, 8, L"%d", v);
    FillRound(g, T.valBg, r, S(8)); PillText(g, pct, g_f11, T.t2, r, StringAlignmentCenter);
}
static void DrawIconBtn(Graphics& g, RectF r, wchar_t glyph, Color c, bool hover) {
    if (hover) FillRound(g, T.hover, r, S(6));
    Glyph(g, glyph, g_fIcon, c, r.X + r.Width / 2, r.Y + r.Height / 2);
}
static void DrawSwitch(Graphics& g, float x, float cy, bool on, float k = 1.f) {   // Windows-style toggle; k scales it
    RectF r(x, cy - S(10 * k), S(40 * k), S(20 * k));
    if (on) FillRound(g, T.accent, r, S(10 * k));
    else { GraphicsPath p; AddRound(p, RectF(r.X + S(0.5f), r.Y + S(0.5f), r.Width - S(1), r.Height - S(1)), S(10 * k)); Pen pen(T.t2, S(1)); g.DrawPath(&pen, &p); }
    float kx = on ? r.X + r.Width - S(16 * k) : r.X + S(4 * k);
    SolidBrush kb(on ? T.onAccent : T.t2);
    g.FillEllipse(&kb, kx, cy - S(6 * k), S(12 * k), S(12 * k));
}

static const char* DevIconName(int icon) {
    switch (icon) { case DI_LAPTOP: return "laptop"; case DI_DISPLAY: return "monitor"; case DI_HEADPHONES: return "headphones"; case DI_EARBUDS: return "earbuds";
    case DI_USB: return "usb"; case DI_VIRTUAL: return "wave"; case DI_MIC: return "mic";
    case DI_MOUSE: return "mouse"; case DI_KEYBOARD: return "keyboard"; case DI_GAMEPAD: return "gamepad"; case DI_PHONE: return "phone"; case DI_BTDEV: return "bt"; default: return "speakerBox"; }
}
static void DrawDevIcon(Graphics& g, int icon, float cx, float cy, Color c, float size = 18) { Icon(g, DevIconName(icon), S(size), c, cx, cy); }
static wchar_t KindGlyph(int k) { return k == DK_HEADPHONES ? G_HEADPHONE : k == DK_MIC ? G_MIC : k == DK_DISPLAY ? G_TV : G_SPEAKERS; }

enum { TIMER_POP = 12 };
static void KickAnim() { if (g_hwnd) SetTimer(g_hwnd, TIMER_POP, 15, nullptr); }
static void DrawEl(Graphics& g, int index) {
    El& e = g_els[index];
    if (e.r.Y + e.r.Height < PaneTop() || e.r.Y > PaneBottom()) return;
    bool hovEl = g_hover.el == index;
    if (e.k == E_H3) {
        SpacedText(g, e.text.c_str(), g_fH3, T.t3, e.r.X, e.r.Y + e.r.Height / 2, S(1));
        if (e.text == L"APPS") {   // put every app back with everything else; always there so nothing jumps, faded when there's nothing to reset
            RectF r = ResetOutRect(e); bool can = AnyAppRouted(), hov = g_hover.h == H_RESETOUT && can;
            if (hov) FillRound(g, T.subtle, r, S(6));
            Text(g, L"Reset outputs", g_fSmall, can ? T.accent : WithAlpha(T.accent, 89), r, StringAlignmentCenter);
        }
        if (e.text == L"OUTPUT") {   // how many speakers play, the way to Settings › Sound, and Auto sync
            RectF rr = RoutingRect(e);
            if (g_hover.h == H_ROUTING) FillRound(g, T.subtle, rr, S(6));
            Text(g, L"Routing", g_fSmall, T.accent, rr, StringAlignmentCenter);
            if (ShowSyncBtns()) {
                RectF op = OneRect(e); bool hov = g_hover.h == H_ONESPK;   // "3 speakers ×": click to go back to one speaker
                FillRound(g, hov ? T.subtle3 : T.subtle2, op, op.Height / 2);
                PillText(g, OneLabel().c_str(), g_f11, T.t1, RectF(op.X + S(10), op.Y, op.Width - S(10), op.Height));
                Icon(g, "exit", S(11), WithAlpha(T.t1, 179), op.X + op.Width - S(9) - S(5.5f), op.Y + op.Height / 2);
            }
        }
        return;
    }
    if (e.k == E_BTDEV) {   // another Bluetooth device: its icon, its name, its battery
        const BtOther& b = g_btOthers[e.idx];
        float lx = e.r.X + S(10) + S(16), cy = e.r.Y + e.r.Height / 2;
        DrawDevIcon(g, b.icon, lx, cy, T.t2);
        int pc = b.battery; std::wstring pt = std::to_wstring(pc) + L"%";
        Color bc = pc <= 20 ? Color(255, 226, 74, 63) : T.t2;
        float tw = TextW(g, pt.c_str(), g_fSmall), right = e.r.X + e.r.Width - S(14);
        float bw = S(15), bh = S(8), bx0 = right - tw - S(5) - bw - S(3), by0 = cy - bh / 2;
        Pen bp(bc, S(1.2f)); GraphicsPath bpth; AddRound(bpth, RectF(bx0, by0, bw, bh), S(2.2f)); g.DrawPath(&bp, &bpth);
        SolidBrush tip(bc); g.FillRectangle(&tip, bx0 + bw + S(1), cy - S(1.8f), S(1.5f), S(3.6f));
        FillRound(g, bc, RectF(bx0 + S(1.6f), by0 + S(1.6f), std::max(S(1.5f), (bw - S(3.2f)) * pc / 100.f), bh - S(3.2f)), S(1));
        Text(g, pt.c_str(), g_fSmall, bc, RectF(right - tw - S(1), cy - S(9), tw + S(2), S(18)));
        float nx = e.r.X + S(52);
        Text(g, b.name.c_str(), g_fName, T.t1, RectF(nx, cy - S(10), std::max(0.f, bx0 - S(10) - nx), S(20)));
        return;
    }
    if (e.k == E_BTOFF) {   // just disconnected: faded, a click takes it back
        const BtOff& b = g_btOff; auto bi = g_btBusy.find(b.cont); int st = bi == g_btBusy.end() ? 1 : bi->second.state;   // 1 idle, 0 connecting, -1 didn't work
        if (hovEl) FillRound(g, T.hover, e.r, S(12));
        float lx = e.r.X + S(10) + S(16), cy = e.r.Y + S(22);
        FillRound(g, WithAlpha(T.badge, T.badge.GetA() / 2), RectF(lx - S(16), cy - S(16), S(32), S(32)), S(10)); DrawDevIcon(g, b.icon, lx, cy, hovEl ? T.t2 : T.t3);
        const wchar_t* lbl = st == 0 ? L"Connecting\u2026" : st < 0 ? L"Didn't connect" : L"Connect"; float pw = S(24) + TextW(g, lbl, g_f11);
        RectF pill(e.r.X + e.r.Width - S(8) - pw, cy - S(13), pw, S(26)); FillRound(g, hovEl ? T.subtle3 : T.subtle2, pill, pill.Height / 2);
        PillText(g, lbl, g_f11, st < 0 ? Color(255, 226, 74, 63) : T.accent, pill, StringAlignmentCenter);
        float nx = e.r.X + S(52); Text(g, b.name.c_str(), g_fName, hovEl ? T.t2 : T.t3, RectF(nx, cy - S(10), std::max(0.f, pill.X - S(10) - nx), S(20)));
        return;
    }
    if (e.k == E_NOTE) {
        StringFormat sf; sf.SetLineAlignment(StringAlignmentNear); SolidBrush b(T.t3);
        g.DrawString(e.text.c_str(), -1, g_fSmall, e.r, &sf, &b); return;
    }

    if (IsRowKind(e.k)) {
        bool sel = (e.k == E_OUT && OutPlays(e.idx)) || (e.k == E_IN && g_in[e.idx].isDefault);
        bool playing = e.k == E_APP && AppPlaying(g_apps[e.idx]) && !g_apps[e.idx].mute;
        bool pickable = e.k == E_OUT || e.k == E_IN;
        bool rowHover = hovEl && g_hover.h == H_ROW;
        float rr = S(12);
        // full-row, flat highlights (the design: selected = a light accent wash, playing = a faint one)
        float so = e.k == E_OUT ? OutOpen(e.idx) : (sel ? 1.f : 0.f);   // a speaker's highlight and accent icon fade with its row opening or closing
        if (e.k == E_MASTER) FillRound(g, T.master, e.r, rr);
        else if (e.k == E_OUT && so > 0.001f && so < 0.999f) {
            if (rowHover) FillRound(g, WithAlpha(T.hover, (int)(T.hover.GetA() * (1 - so))), e.r, rr);
            Color sc = T.selRow[rowHover ? 1 : 0]; FillRound(g, WithAlpha(sc, (int)(sc.GetA() * so)), e.r, rr);
        }
        else if (e.k == E_OUT ? so >= 0.999f : sel) FillRound(g, T.selRow[rowHover ? 1 : 0], e.r, rr);
        else if (playing) FillRound(g, WithAlpha(T.accent, 10), e.r, rr);
        else if (pickable && rowHover) FillRound(g, T.hover, e.r, rr);

        float cy1 = RowCy1(e), cy2 = RowCy2(e), lx = e.r.X + S(10) + S(16);
        std::wstring name, detail; wchar_t muteG = G_VOLUME;
        bool muted = ElMuted(e), calDetail = false;
        if (e.k == E_APP) {
            AppGroup& a = g_apps[e.idx];
            name = a.name;
            Gdiplus::Bitmap* icn = a.path.empty() ? nullptr : GetProcInfo(a.path).icon;
            float isz = S(24);
            if (a.system) { FillRound(g, T.badge, RectF(lx - S(11), cy1 - S(11), S(22), S(22)), S(10)); Icon(g, "bell", S(14), T.t1, lx, cy1); }
            else if (icn) DrawAppIcon(g, icn, RectF(lx - isz / 2, cy1 - isz / 2, isz, isz));
            else {   // no icon: a tile with the app's first letter, like the design
                static const DWORD tint[6] = {0xd9532b, 0x5865f2, 0x1a9f48, 0x2a7de1, 0xe07a10, 0x8e44ad};
                unsigned hsh = 0; for (wchar_t ch : a.name) hsh = hsh * 31 + ch;
                RectF tr(lx - S(12), cy1 - S(12), S(24), S(24)); FillRound(g, Hex(tint[hsh % 6]), tr, S(7));
                std::wstring l = a.name.substr(0, 1); Text(g, l.c_str(), g_fSmall600, Color(255, 255, 255, 255), tr, StringAlignmentCenter);
            }
            muteG = muted ? G_MUTE : G_VOLUME;
        } else {
            wchar_t lg = G_VOLUME; int devIcon = -1; bool devBt = false;
            if (e.k == E_MASTER) { name = L"Master volume"; muteG = muted ? G_MUTE : G_VOLUME; }
            else {
                Endpoint& d = (e.k == E_OUT ? g_out : g_in)[e.idx];
                name = d.name; detail = d.detail; lg = KindGlyph(d.kind); devIcon = d.icon; devBt = d.bt;
                muteG = e.k == E_IN ? (muted ? G_MICOFF : G_MIC) : (muted ? G_MUTE : G_VOLUME);
            }
            if (e.k == E_OUT && g_calibrating) {   // Auto sync: which speaker is chirping, and what each one measured
                const std::wstring& oid = g_out[e.idx].id;
                int pos = (int)(std::find(g_calIds.begin(), g_calIds.end(), oid) - g_calIds.begin());
                if (pos < (int)g_calIds.size() && pos == g_calK && !g_calHeard.count(oid)) {
                    detail = L"Chirp\u2026"; calDetail = true;
                    float t = (GetTickCount() % 900) / 900.f, grow = S(4) + t * S(4);
                    Pen rp(WithAlpha(T.accent, (int)(255 * (1 - t))), S(2)); GraphicsPath gp; AddRound(gp, RectF(lx - S(16) - grow, cy1 - S(16) - grow, S(32) + 2 * grow, S(32) + 2 * grow), S(13)); g.DrawPath(&rp, &gp);
                    g_animating = true; KickAnim();
                } else if (g_calHeard.count(oid)) { detail = L"\u2713 " + std::to_wstring(g_calHeard[oid]) + L" ms"; calDetail = true; }
            }
            FillRound(g, LerpColor(T.badge, T.accent, so), RectF(lx - S(16), cy1 - S(16), S(32), S(32)), S(10));   // rounded-square badge
            if (devIcon >= 0 && devIcon != DI_MIC) DrawDevIcon(g, devIcon, lx, cy1, LerpColor(T.t1, T.onAccent, so));
            else Glyph(g, lg, g_fIcon, LerpColor(T.t1, T.onAccent, so), lx, cy1);
            if (devBt) {   // Bluetooth: one clear blue circle on the corner of the icon
                float bx = lx + S(13.5f), by = cy1 + S(13.5f), br = S(8.5f);
                SolidBrush bb(Color(255, 31, 111, 235)); g.FillEllipse(&bb, bx - br, by - br, 2 * br, 2 * br);
                Icon(g, "bt", S(11), Color(255, 255, 255, 255), bx, by);
            }
        }
        float nx = e.r.X + S(52), maxW = e.r.X + e.r.Width - S(8) - nx;
        if (e.k == E_APP && !g_apps[e.idx].system) {   // where it plays: always shown, like Windows' volume mixer
            auto routes = AppRoutes(g_apps[e.idx]);
            bool on = !routes.empty();
            std::wstring lbl = on ? OutName(routes[0]) + (routes.size() > 1 ? L" + " + std::to_wstring(routes.size() - 1) : L"") : L"Default speaker";
            g_appChipW[e.idx] = std::min(S(170), S(9) + S(13) + S(7) + TextW(g, lbl.c_str(), g_f11) + S(11));
            RectF c = AppOutChip(e);
            maxW = c.X - S(8) - nx;
            bool hov = hovEl && g_hover.h == H_APPOUT, open = g_ddOpen == e.idx && g_ddKind == 4;
            FillRound(g, hov || open ? T.subtle2 : T.subtle, c, c.Height / 2);
            Icon(g, "speaker", S(13), on ? T.accent : (hov ? T.t1 : T.t3), c.X + S(9) + S(6.5f), c.Y + c.Height / 2);
            PillText(g, lbl.c_str(), g_f11, on || hov ? T.t1 : T.t3, RectF(c.X + S(29), c.Y, c.Width - S(29) - S(9), c.Height));
        }
        if (e.k == E_OUT && HasDelayChip(e.idx)) {
            wchar_t t[32]; swprintf(t, 32, L"+%d ms", DelayOf(e.idx));
            g_delayChipW = S(9) + S(14) + S(7) + TextW(g, t, g_f11s) + S(11);
            RectF c = DelayChip(e);
            maxW = c.X - S(8) - nx;
            bool hov = hovEl && g_hover.h == H_DELAYCHIP, open = g_delayOpen == e.idx;
            FillRound(g, hov || open ? T.subtle3 : T.subtle2, c, c.Height / 2);   // neutral pill; only the icon and time in the accent
            Icon(g, "timer", S(14), T.accent, c.X + S(9) + S(7), c.Y + c.Height / 2);
            PillText(g, t, g_f11s, T.accent, RectF(c.X + S(30), c.Y, c.Width - S(30), c.Height));
        }
        float appsEnd = e.r.X + e.r.Width - S(14);   // which apps play here: small icons at the end of the name line, each covering a fifth of the next
        if (e.k == E_OUT && HasDelayChip(e.idx)) appsEnd = DelayChip(e).X - S(10);
        if (e.k == E_OUT && CtlFor(e.idx)) {
            RectF c = BudsPill(e); bool hov = hovEl && g_hover.h == H_BUDSWIN, open = BudsWinOpen() == CtlFor(e.idx);   // in the accent while its window is open
            FillRound(g, open ? T.accent : hov ? T.subtle3 : T.subtle2, c, c.Height / 2);
            Icon(g, "sliders", S(15), open ? T.onAccent : hov ? T.t1 : T.t2, c.X + c.Width / 2, c.Y + c.Height / 2);
            appsEnd = c.X - S(8); maxW = std::min(maxW, c.X - S(8) - nx); detail.clear();   // the name and its battery, then the button
        }
        if (e.k == E_OUT && BtDiscCan(e.idx)) {   // Bluetooth: Disconnect, shown while the row is hovered (or while it's letting go)
            auto bi = g_btBusy.find(g_out[e.idx].cont);
            bool busy = bi != g_btBusy.end() && !bi->second.connect, failed = busy && bi->second.state < 0;
            if (hovEl || busy) {
                RectF dr = BtDiscRect(e); bool hov = g_hover.h == H_BTDISC && hovEl;
                FillRound(g, hov ? T.subtle3 : T.subtle2, dr, dr.Height / 2);
                Icon(g, "btOff", S(15), failed ? Color(255, 226, 74, 63) : busy || hov ? T.accent : T.t2, dr.X + dr.Width / 2, dr.Y + dr.Height / 2);
                if (busy && !failed) { g_animating = true; KickAnim(); }
                appsEnd = dr.X - S(8); maxW = std::min(maxW, dr.X - S(8) - nx);
            }
        }
        if (e.k == E_OUT && OutHasApps(e.idx)) {
            float isz = S(18), iy = cy1 - isz / 2;
            std::vector<AppGroup*> here;
            for (auto& a : g_apps) { if (a.system) continue; auto r = AppRoutes(a); if (std::find(r.begin(), r.end(), g_out[e.idx].id) != r.end()) here.push_back(&a); }
            float gw = here.empty() ? 0.f : isz + (here.size() - 1) * (isz - S(4)), ix = appsEnd - gw;
            maxW = std::min(maxW, ix - S(10) - nx); appsEnd = ix - S(10);   // the name and its details stop before them
            for (int k = (int)here.size() - 1; k >= 0; k--) {   // right to left, so each icon sits on top of the one after it
                RectF ir(ix + k * (isz - S(4)), iy, isz, isz);
                Gdiplus::Bitmap* icn = here[k]->path.empty() ? nullptr : GetProcInfo(here[k]->path).icon;
                if (!icn) FillRound(g, Color(T.dark ? 100 : 56, 0, 0, 0), RectF(ir.X + S(1.5f), ir.Y, ir.Width, ir.Height), S(5));   // small shadow, only behind the solid letter tiles (it showed as a dark box behind real icons)
                if (icn) DrawAppIcon(g, icn, ir);
                else {
                    static const DWORD tint[6] = {0xd9532b, 0x5865f2, 0x1a9f48, 0x2a7de1, 0xe07a10, 0x8e44ad};
                    unsigned hsh = 0; for (wchar_t ch : here[k]->name) hsh = hsh * 31 + ch;
                    FillRound(g, Hex(tint[hsh % 6]), ir, S(5)); std::wstring l = here[k]->name.substr(0, 1); Text(g, l.c_str(), g_fNum, Color(255, 255, 255, 255), ir, StringAlignmentCenter);
                }
            }
        }
        Font* nf = e.k == E_MASTER ? g_fName600 : g_fName;
        float nw = std::min(TextW(g, name.c_str(), nf), maxW * (detail.empty() ? 1.f : 0.7f));
        Text(g, name.c_str(), nf, T.t1, RectF(nx, cy1 - S(10), nw + S(2), S(20)));
        float after = nx + nw + S(10);
        if (!detail.empty()) Text(g, detail.c_str(), g_fSmall, calDetail ? T.accent : T.t3, RectF(after, cy1 - S(9), std::max(0.f, maxW - nw - S(10)), S(18)));
        if (e.k == E_OUT && g_out[e.idx].battery >= 0 && !calDetail) {   // Bluetooth battery: a small battery and the percent, after the name
            int pc = g_out[e.idx].battery;
            float dw = detail.empty() ? 0.f : std::min(TextW(g, detail.c_str(), g_fSmall), std::max(0.f, maxW - nw - S(10))) + S(9);
            std::wstring pt = std::to_wstring(pc) + L"%";
            float bx0 = after + dw, bw = S(15), bh = S(8), by0 = cy1 - bh / 2;
            if (bx0 + bw + S(4) + TextW(g, pt.c_str(), g_fSmall) <= appsEnd) {
                Color bc = pc <= 15 ? Color(255, 226, 74, 63) : T.t3;
                Pen bp(bc, S(1.2f)); GraphicsPath bpth; AddRound(bpth, RectF(bx0, by0, bw, bh), S(2.2f)); g.DrawPath(&bp, &bpth);
                SolidBrush tip(bc); g.FillRectangle(&tip, bx0 + bw + S(1), cy1 - S(1.8f), S(1.5f), S(3.6f));
                float fw = std::max(S(1.5f), (bw - S(3.2f)) * pc / 100.f); FillRound(g, bc, RectF(bx0 + S(1.6f), by0 + S(1.6f), fw, bh - S(3.2f)), S(1));
                Text(g, pt.c_str(), g_fSmall, bc, RectF(bx0 + bw + S(5), cy1 - S(9), S(40), S(18)));
            }
        }
        if (playing) {   // live bars driven by the app's real peak level
            float lvl = std::min(1.f, g_live[g_apps[e.idx].key].smooth * 4.f);
            DWORD t = GetTickCount();
            float bx = nx + nw - S(2) + S(8);
            for (int b = 0; b < 3; b++) {
                float wob = 0.5f + 0.5f * sinf(t / (110.f + b * 35.f) + b * 2.1f);
                float amp = 0.45f + 0.55f * lvl;
                float hgt = S(3) + (S(10) - S(3)) * (0.15f + 0.85f * wob * amp);
                FillRound(g, T.accent, RectF(bx + b * S(4.5f), cy1 + S(5) - hgt, S(2.5f), hgt), S(1));
            }
        }
        if (e.k == E_OUT && OutOpen(e.idx) < 0.02f) return;   // nothing plays here: no volume or mute
        // A speaker row opening or closing: the controls line stays where it sits in the open row (only drifting a few px) and the
        // row's edge uncovers or covers it, so it never rides up over the name. It fades in over the last part of opening and out over the
        // first part of closing, so a half-open row never shows half a slider.
        float op = e.k == E_OUT ? OutOpen(e.idx) : 1.f;
        float fa = std::max(0.f, std::min(1.f, (op - 0.4f) / 0.55f)); fa = fa * fa * (3 - 2 * fa);
        if (fa <= 0.01f) return;
        float cyC = e.k == E_OUT ? e.r.Y + S(ROWH) - S(23) - (1 - op) * S(6) : cy2;
        GraphicsState cs0 = g.Save(); g.SetClip(RectF(e.r.X, e.r.Y + S(32), e.r.Width, std::max(0.f, e.r.Height - S(32))), CombineModeIntersect);   // only inside the row
        auto controls = [&](Graphics& gc) {
            RectF mr = CtlMute(e, cyC);
            DrawIconBtn(gc, mr, muteG, muted ? T.t3 : T.t1, hovEl && g_hover.h == H_MUTE);
            int st = g_dragEl == index ? 2 : (hovEl && g_hover.h == H_SLIDER ? 1 : 0);
            float v = ElValue(e);
            DrawSlider(gc, CtlSlider(e, cyC), v, muted, st);
            DrawValue(gc, CtlVal(e, cyC), (int)lround(v * 100));
        };
        if (fa >= 0.99f) controls(g);
        else {   // drawn aside, then laid on with the fade
            int bw = (int)ceilf(e.r.Width) + 2, bh = (int)ceilf(std::max(e.r.Height, S(ROWH))) + 2;
            Gdiplus::Bitmap layer(bw, bh, PixelFormat32bppPARGB);
            { Graphics gl(&layer); gl.SetSmoothingMode(SmoothingModeAntiAlias); gl.SetPixelOffsetMode(g.GetPixelOffsetMode()); gl.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
              gl.TranslateTransform(-floorf(e.r.X), -floorf(e.r.Y)); controls(gl); }
            ColorMatrix cm = {{{1,0,0,0,0},{0,1,0,0,0},{0,0,1,0,0},{0,0,0,fa,0},{0,0,0,0,1}}};
            ImageAttributes ia; ia.SetColorMatrix(&cm);
            g.DrawImage(&layer, RectF(floorf(e.r.X), floorf(e.r.Y), (REAL)bw, (REAL)bh), 0, 0, (REAL)bw, (REAL)bh, UnitPixel, &ia);
        }
        g.Restore(cs0);
        return;
    }

    if (e.k == E_DTOP) {
        RectF pb = DTopProfile(e), ob = DTopOff(e);
        bool open = g_ddOpen >= 0 && g_ddKind == 3;
        FillRound(g, open || (hovEl && g_hover.h == H_PROFDD) ? T.ddBtnHover : T.ddBtn, pb, S(9));
        int act = -1; for (int i = 0; i < (int)g_prof.size(); i++) if (ProfileActive(i)) { act = i; break; }
        Icon(g, "save", S(13), T.t2, pb.X + S(11) + S(6.5f), pb.Y + pb.Height / 2);
        PillText(g, act >= 0 ? g_prof[act].name.c_str() : L"Profile", g_fName, T.t1, RectF(pb.X + S(32), pb.Y, pb.Width - S(60), pb.Height));
        Icon(g, "chevron", S(14), T.t1, pb.X + pb.Width - S(19), pb.Y + pb.Height / 2, open ? 180.f : 0.f);
        bool ho = hovEl && g_hover.h == H_SCREENOFF, hp = hovEl && g_hover.h == H_PARTY;
        FillRound(g, ho ? T.subtle3 : T.subtle2, ob, S(8));
        Icon(g, "power", S(14), ho ? T.t1 : T.t2, ob.X + S(12) + S(7), ob.Y + ob.Height / 2);
        PillText(g, L"Turn off", g_fSmall, ho ? T.t1 : T.t2, RectF(ob.X + S(32), ob.Y, ob.Width - S(32), ob.Height));
        RectF pr = DTopParty(e);
        FillRound(g, hp ? T.subtle3 : T.subtle2, pr, S(8));
        Icon(g, "wave", S(14), hp ? T.t1 : T.t2, pr.X + S(12) + S(7), pr.Y + pr.Height / 2);
        PillText(g, L"Party", g_fSmall, hp ? T.t1 : T.t2, RectF(pr.X + S(32), pr.Y, pr.Width - S(32), pr.Height));
        return;
    }
    if (e.k == E_MONOFF) {   // a screen that is off: dimmed number and name, then the ways to turn it back on
        const OffScreen& o = g_offScreens[e.idx];
        float cy0 = e.r.Y + e.r.Height / 2, lx0 = e.r.X + S(8) + S(16);
        RectF nb(lx0 - S(10), cy0 - S(7.5f), S(20), S(15));
        GraphicsPath p; AddRound(p, RectF(nb.X + S(0.75f), nb.Y + S(0.75f), nb.Width - S(1.5f), nb.Height - S(1.5f)), S(3.5f));
        Pen pen(T.t3, S(1.5f)); g.DrawPath(&pen, &p);
        wchar_t num[4]; swprintf(num, 4, L"%d", (int)g_mons.size() + e.idx + 1);
        Text(g, num, g_fNum, T.t3, nb, StringAlignmentCenter);
        auto btn = [&](RectF b, const wchar_t* label, bool hov) { FillRound(g, hov ? T.ddBtnHover : T.ddBtn, b, S(9)); PillText(g, label, g_fSmall, T.t1, b, StringAlignmentCenter); };
        btn(OffDup(e), L"Duplicate", hovEl && g_hover.h == H_OFFDUP);
        btn(OffExt(e), L"Extend", hovEl && g_hover.h == H_OFFEXT);
        float nx = e.r.X + S(50), maxW = OffDup(e).X - S(8) - nx;
        std::wstring nm = o.name + L"  \u00B7  off";
        Text(g, nm.c_str(), g_fName, T.t3, RectF(nx, cy0 - S(10), maxW, S(20)));
        return;
    }
    MonUI& m = g_mons[e.idx];
    float cy = e.r.Y + e.r.Height / 2, lx = e.r.X + S(8) + S(16);
    if (e.k == E_MONHEAD) {
        RectF nb(lx - S(10), cy - S(7.5f), S(20), S(15));
        GraphicsPath p; AddRound(p, RectF(nb.X + S(0.75f), nb.Y + S(0.75f), nb.Width - S(1.5f), nb.Height - S(1.5f)), S(3.5f));
        Pen pen(T.t1, S(1.5f)); g.DrawPath(&pen, &p);
        wchar_t num[4]; swprintf(num, 4, L"%d", e.idx + 1);
        Text(g, num, g_fNum, T.t1, nb, StringAlignmentCenter);
        float nx = e.r.X + S(50);
        auto pill = [&](RectF r, bool on, bool hov) {   // small outlined pill; filled with the accent when on
            if (on) FillRound(g, T.accent, r, r.Height / 2);
            else { if (hov) FillRound(g, T.subtle, r, r.Height / 2); Pen op(WithAlpha(T.t1, 64), S(1)); GraphicsPath gp; AddRound(gp, RectF(r.X + S(0.5f), r.Y + S(0.5f), r.Width - S(1), r.Height - S(1)), r.Height / 2 - S(0.5f)); g.DrawPath(&op, &gp); }
        };
        bool nOn = WinNight() == 1;   // Windows' own night light
        RectF mp = MoonPill(e); bool mh = hovEl && g_hover.h == H_NIGHT; pill(mp, nOn, false);
        Icon(g, "moon", S(12), nOn ? T.onAccent : mh ? T.t1 : T.t3, mp.X + mp.Width / 2, mp.Y + mp.Height / 2);
        float left = mp.X;
        if (m.hdrOk) {
            RectF hp = HdrPill(e); bool hh = hovEl && g_hover.h == H_HDR; pill(hp, m.hdr, false);
            Text(g, L"HDR", g_fH3, m.hdr ? T.onAccent : hh ? T.t1 : T.t3, RectF(hp.X, hp.Y, hp.Width, hp.Height), StringAlignmentCenter);   // centred, equal gaps
            left = hp.X;
        }
        if (HasRates(e.idx)) {
            RectF rp = RateBtn(e); bool open = g_ddOpen == e.idx && g_ddKind == 1, rh = open || (hovEl && g_hover.h == H_RATEDD);
            pill(rp, false, rh);
            std::wstring r = std::to_wstring(m.rate) + L" Hz";
            PillText(g, r.c_str(), g_f11s, rh ? T.t1 : T.t2, RectF(rp.X + S(9), rp.Y, rp.Width - S(9), rp.Height));
            Icon(g, "chevron", S(11), rh ? T.t1 : T.t2, rp.X + rp.Width - S(7) - S(5.5f), rp.Y + rp.Height / 2, open ? 180.f : 0.f);
            left = rp.X;
        }
        float maxW = left - S(8) - nx;
        Text(g, m.name.c_str(), g_fName, T.t1, RectF(nx, cy - S(10), maxW, S(20)));   // the connection is on the input button below
        return;
    }
    if (e.k == E_MONO) {   // orientation · input · extend / duplicate, across the whole row
        auto ddBtn = [&](RectF b, const std::wstring& label, bool open, bool hov, int badge, bool input) {
            float bcy = b.Y + b.Height / 2;
            FillRound(g, hov || open ? T.ddBtnHover : input ? T.subtle2 : T.ddBtn, b, S(9));
            float tx = b.X + S(9);
            if (badge > 0) {   // the screen it copies, by its number
                RectF nb(tx, bcy - S(8), S(18), S(16)); GraphicsPath gp; AddRound(gp, RectF(nb.X + S(0.75f), nb.Y + S(0.75f), nb.Width - S(1.5f), nb.Height - S(1.5f)), S(3.5f));
                Pen pp(WithAlpha(T.t1, 217), S(1.5f)); g.DrawPath(&pp, &gp);
                wchar_t num[4]; swprintf(num, 4, L"%d", badge); Text(g, num, g_fNum, WithAlpha(T.t1, 217), nb, StringAlignmentCenter); tx += S(26);
            }
            PillText(g, label.c_str(), g_fSmall, T.t1, RectF(tx, b.Y, b.X + b.Width - S(26) - tx, b.Height));
            Icon(g, "chevron", S(input ? 12 : 14), T.t1, b.X + b.Width - S(14), bcy, open ? 180.f : 0.f);
        };
        int o = std::max(0, std::min(3, m.orient));
        ddBtn(OrientBtn(e), ORIENT_NAMES[o], g_ddOpen == e.idx && g_ddKind == 0, hovEl && g_hover.h == H_DROPDOWN, 0, false);
        if (HasInputs(e.idx)) ddBtn(InputBtn(e), m.input >= 0 ? InputName(m.input, m.inputs) : L"Input", g_ddOpen == e.idx && g_ddKind == 2, hovEl && g_hover.h == H_INPUTDD, 0, true);
        if (HasMode(e.idx)) {
            bool dup = m.cloneOf >= 0 && m.cloneOf < (int)g_mons.size(), only = g_mons.size() == 1 && g_connScreens > 1;
            ddBtn(MonoBtn(e, 2), dup ? g_mons[m.cloneOf].name : only ? L"Only this screen" : L"Extend", g_ddOpen == e.idx && g_ddKind == 5, hovEl && g_hover.h == H_MODEDD, dup ? m.cloneOf + 1 : 0, false);
        }
        return;
    }
    float icx = e.r.X + S(6) + S(16);
    if (e.k == E_MONC) Icon(g, "contrast", S(18), T.t1, icx, cy);
    else if (e.k == E_MONDIM && !m.wireless) Icon(g, "sunLow", S(18), T.t1, icx, cy);              // dim further
    else Icon(g, "sun", S(18), T.t1, icx, cy);
    RectF sl = CtlSlider(e, cy);
    if (e.k == E_MONDIM) {   // Knob's own control: always available
        float v = ElValue(e);
        int st = g_dragEl == index ? 2 : (hovEl && g_hover.h == H_SLIDER ? 1 : 0);
        DrawSlider(g, sl, v, false, st);
        RectF vr = CtlVal(e, cy);
        if (m.wireless) DrawValue(g, vr, 20 + (int)lround(v * 80));   // a wireless screen: Knob's dim as its brightness, 100% down to 20%
        else if (e.k == E_MONDIM) {   // "Off", or how much darker, in the accent
            wchar_t t[8]; int dv = (int)lround(v * 80); if (dv > 0) swprintf(t, 8, L"%d", dv); else wcscpy(t, L"Off");
            FillRound(g, T.valBg, vr, S(8)); PillText(g, t, g_f11, dv > 0 ? T.accent : T.t2, vr, StringAlignmentCenter);
        } else DrawValue(g, vr, (int)lround(v * 100));
        return;
    }
    if (!m.ok) {
        bool mine = g_tryKey == m.key && g_tryPhase > 0;
        const wchar_t* msg;
        if (m.state == ST_CHECKING) msg = L"Checking brightness control\u2026";
        else if (mine && g_tryPhase == 1) msg = L"Watch the monitor\u2026";
        else if (mine && g_tryPhase == 2) msg = L"Did the screen brightness change?";
        else if (mine && g_tryPhase == 3) msg = L"This connection doesn't pass brightness control";
        else if (m.worked && m.state != ST_DRIVER_REFUSED) msg = L"This monitor worked before \u2014 the hub or port may be blocking brightness control";
        else if (m.state == ST_NO_ANSWER) msg = L"Monitor not answering \u2014 DDC/CI may be off in the monitor menu";
        else if (m.state == ST_GARBLED) msg = L"Brightness control isn't getting through this connection";
        else if (m.state == ST_DRIVER_REFUSED) msg = L"Can't read this monitor on this port";
        else msg = L"Brightness control isn't available on this connection";
        RectF mr(e.r.X + S(42), e.r.Y + (m.state == ST_CHECKING ? 0.f : S(3)), e.r.Width - S(52), m.state == ST_CHECKING ? e.r.Height : S(32));
        if (m.state == ST_CHECKING) Text(g, msg, g_fSmall, T.t3, mr); else TextWrap(g, msg, g_fSmall, T.t3, mr);
        if (m.canTry && m.state != ST_CHECKING) {
            if (mine && g_tryPhase == 2) {
                RectF yb = DdcYes(e), nb = DdcNo(e);
                FillRound(g, hovEl && g_hover.h == H_DDCYES ? T.ddBtnHover : T.valBg, yb, S(8)); PillText(g, L"Yes", g_fSmall, T.accent, yb, StringAlignmentCenter);
                FillRound(g, hovEl && g_hover.h == H_DDCNO ? T.ddBtnHover : T.valBg, nb, S(8)); PillText(g, L"No", g_fSmall, T.t1, nb, StringAlignmentCenter);
            } else if (!mine) {
                bool hv = hovEl && g_hover.h == H_DDCTRY;
                Text(g, L"Try anyway", g_fSmall, hv ? T.t1 : (m.state == ST_NO_ANSWER && !m.worked ? T.t3 : T.accent), DdcLink(e));
            }
        }
        return;
    }
    if (m.sendOnly) {   // can't be read: a small dot by the value, so it's clear the number is what Knob last sent
        RectF vr = CtlVal(e, cy); FillRound(g, T.accent, RectF(vr.X - S(7), vr.Y + vr.Height / 2 - S(2), S(4), S(4)), S(2));
    }
    float v = ElValue(e);
    int st = g_dragEl == index ? 2 : (hovEl && g_hover.h == H_SLIDER ? 1 : 0);
    DrawSlider(g, sl, v, false, st);
    DrawValue(g, CtlVal(e, cy), (int)lround(v * 100));
}

// ---- small motion: popups open with a short fade + slide, the tab pill glides between tabs
static const DWORD POP_MS = 170, TAB_MS = 240;
struct PopAnim { long long key = LLONG_MIN; DWORD start = 0; Bitmap* snap = nullptr; RectF box; float m = 0; bool up = false, closing = false; DWORD closeStart = 0; };
static const DWORD CLOSE_MS = 130;
static PopAnim g_paDD, g_paDelay, g_paSetDD;
static DWORD g_tabStart = 0; static float g_tabFrom = 0, g_tabTo = 0;

static float PopT(PopAnim& a, long long key) {
    if (key != a.key) { a.key = key; a.start = GetTickCount(); a.closing = false; KickAnim(); }
    float t = (GetTickCount() - a.start) / (float)POP_MS;
    if (t < 1) { g_animating = true; return t; }
    return 1.f;
}
static float TabPos() {
    if (!g_tabStart) return (float)g_tab;
    float t = (GetTickCount() - g_tabStart) / (float)TAB_MS;
    if (t >= 1) return g_tabTo;
    g_animating = true;
    float e = t < 0.5f ? 4 * t * t * t : 1 - powf(-2 * t + 2, 3) / 2;   // ease in-out
    return g_tabFrom + (g_tabTo - g_tabFrom) * e;
}
static void BlitPop(Graphics& g, Bitmap* bmp, RectF box, float m, bool opensUp, float e) {
    float bw = (float)bmp->GetWidth(), bh = (float)bmp->GetHeight();
    ColorMatrix cm = {{{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 1, 0, 0}, {0, 0, 0, e, 0}, {0, 0, 0, 0, 1}}};
    ImageAttributes ia; ia.SetColorMatrix(&cm);
    float sc = 0.95f + 0.05f * e, slide = (1 - e) * S(8) * (opensUp ? 1 : -1);
    float dw = bw * sc, dh = bh * sc;
    float ax = box.X - m + bw / 2.f, ay = opensUp ? box.Y - m + bh : box.Y - m;   // grows from the edge next to its button
    g.DrawImage(bmp, RectF(ax - dw / 2, (opensUp ? ay - dh : ay) + slide, dw, dh), 0, 0, bw, bh, UnitPixel, &ia);
}
template <class F> static void DrawPopAnimated(Graphics& g, PopAnim& a, RectF box, float t, bool opensUp, F draw) {
    float m = S(20);
    int bw = (int)ceilf(box.Width + 2 * m), bh = (int)ceilf(box.Height + 2 * m);
    Bitmap* bmp = new Bitmap(bw, bh, PixelFormat32bppPARGB);   // snapshot: used while opening and kept for the closing fade
    {
        Graphics bg(bmp);
        bg.SetSmoothingMode(SmoothingModeAntiAlias);
        bg.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        bg.TranslateTransform(m - box.X, m - box.Y);
        draw(bg);
    }
    delete a.snap; a.snap = bmp; a.box = box; a.m = m; a.up = opensUp;
    if (t >= 1) { draw(g); return; }
    BlitPop(g, bmp, box, m, opensUp, 1 - (1 - t) * (1 - t) * (1 - t));
}
static void ClosePop(Graphics& g, PopAnim& a) {   // call when the popup is not open: starts / runs the closing fade
    if (a.key != LLONG_MIN) { a.key = LLONG_MIN; if (a.snap) { a.closing = true; a.closeStart = GetTickCount(); KickAnim(); } }
    if (!a.closing || !a.snap) return;
    float t = (GetTickCount() - a.closeStart) / (float)CLOSE_MS;
    if (t >= 1) { a.closing = false; delete a.snap; a.snap = nullptr; return; }
    g_animating = true;
    float e = (1 - t) * (1 - t);   // ease in on the way out
    BlitPop(g, a.snap, a.box, a.m, a.up, e);
}

static void DrawDropdownBody(Graphics& g) {
    RectF btn;
    if (!DropdownRect(btn)) return;
    RectF pop = DropdownPopup(btn);
    float rad = S(12);
    Shadow(g, pop, rad);
    FillRound(g, T.popup, pop, rad);
    int curIdx; auto opts = DropdownOptions(curIdx);
    std::vector<std::wstring> routes;
    if (g_ddKind == 4 && g_ddOpen >= 0 && g_ddOpen < (int)g_apps.size()) routes = AppRoutes(g_apps[g_ddOpen]);
    for (int i = 0; i < (int)opts.size(); i++) {
        RectF r = DropdownOption(pop, i);
        float ex = DdExtraBefore(i);
        if (ex > 0) {   // the line (and heading) above this item
            float ly = r.Y - ex + S(4);
            SolidBrush lb(T.subtle2); g.FillRectangle(&lb, pop.X + S(10), ly, pop.Width - S(20), S(1));
            if (g_ddKind == 5 && i == 1 && g_ddModeMap[i] >= 0) Text(g, L"Duplicate", g_f11, T.t3, RectF(r.X + S(12), ly + S(4), r.Width, S(19)));
        }
        bool cur = curIdx == i && g_ddKind != 4, hov = g_hover.h == H_DDOPT && g_hover.idx == i;
        if (cur) FillRound(g, WithAlpha(T.accent, 36), r, S(8));
        else if (hov) FillRound(g, T.subtle, r, S(8));
        float tx = r.X + S(12);
        if (g_ddKind == 4) {   // a tick box per speaker (Windows 11 can copy an app to several)
            bool tick = i == 0 ? routes.empty() : (i - 1 < (int)g_out.size() && std::find(routes.begin(), routes.end(), g_out[i - 1].id) != routes.end());
            RectF bx(r.X + S(12), r.Y + r.Height / 2 - S(8), S(16), S(16));
            if (tick) FillRound(g, T.accent, bx, S(4));
            else {
                FillRound(g, WithAlpha(T.t1, hov ? 23 : 10), bx, S(4));
                Pen bp(WithAlpha(T.t1, 140), S(1)); GraphicsPath gp; AddRound(gp, RectF(bx.X + S(0.5f), bx.Y + S(0.5f), bx.Width - S(1), bx.Height - S(1)), S(3.5f)); g.DrawPath(&bp, &gp);
            }
            if (tick) { Pen cp(T.onAccent, S(1.5f)); cp.SetStartCap(LineCapRound); cp.SetEndCap(LineCapRound); cp.SetLineJoin(LineJoinRound);
                        float k = S(10) / 20.f, ox = bx.X + S(3), oy = bx.Y + S(3); PointF pts[3] = {PointF(ox + 4 * k, oy + 10.5f * k), PointF(ox + 7.5f * k, oy + 14 * k), PointF(ox + 16 * k, oy + 6 * k)};
                        g.DrawLines(&cp, pts, 3); }
            tx = bx.X + bx.Width + S(10);
        }
        if (g_ddKind == 5 && i > 0 && i < (int)g_ddModeMap.size() && g_ddModeMap[i] >= 0) {   // the screen's number in a small box
            RectF nb(tx, r.Y + r.Height / 2 - S(8), S(18), S(16)); GraphicsPath gp; AddRound(gp, RectF(nb.X + S(0.75f), nb.Y + S(0.75f), nb.Width - S(1.5f), nb.Height - S(1.5f)), S(3.5f));
            Pen pp(WithAlpha(T.t1, 217), S(1.5f)); g.DrawPath(&pp, &gp);
            wchar_t num[4]; swprintf(num, 4, L"%d", g_ddModeMap[i] + 1); Text(g, num, g_fNum, WithAlpha(T.t1, 217), nb, StringAlignmentCenter);
            tx += S(26);
        }
        if (g_ddKind == 3 && i < (int)g_ddProfMap.size() && g_ddProfMap[i] == -1) { Icon(g, "plus", S(13), T.t1, tx + S(6.5f), r.Y + r.Height / 2); tx += S(19); }
        Text(g, opts[i].c_str(), g_fName, T.t1, RectF(tx, r.Y, r.X + r.Width - S(6) - tx, r.Height));
    }
}

static void GhostBtn(Graphics& g, RectF b, const wchar_t* t, bool hov, bool accent = false, bool enabled = true) {   // the design's small round buttons
    FillRound(g, accent && enabled ? (hov ? WithAlpha(T.accent, 225) : T.accent) : (hov && enabled ? T.subtle3 : T.subtle2), b, b.Height / 2);
    Text(g, t, g_f11s, accent && enabled ? T.onAccent : enabled ? T.t1 : T.t3, b, StringAlignmentCenter);
}
// ---- Auto sync card (the design's "bpop"): ask first, then which speaker is chirping, then what each one waits
static bool CalFailed() { return !g_calibrating && !g_calAsk && !g_calStatus.empty() && g_calStatus.rfind(L"In sync", 0) != 0; }
struct RichWord { std::wstring w; bool bold; };
static std::vector<std::vector<RichWord>> CalText(float width) {   // the card's sentence, wrapped; some words bold
    std::vector<RichWord> words;
    auto addWords = [&](const std::wstring& s, bool b) { std::wstring cur; for (wchar_t c : s + L" ") { if (c == L' ') { if (!cur.empty()) words.push_back({cur, b}); cur.clear(); } else cur += c; } };
    if (g_calAsk) { addWords(L"Knob plays a short chirp on each speaker and listens with your microphone.", false); addWords(L"Pause music and keep the room quiet.", true); }
    else if (g_calibrating) { addWords(L"Listening for", false); addWords((g_calK < (int)g_calNames.size() ? g_calNames[g_calK] : std::wstring(L"the speakers")) + L"…", true); }
    else if (CalFailed()) addWords(g_calStatus, false);
    std::vector<std::vector<RichWord>> lines(1);
    float x = 0, sp = MeasureW(L"a b", g_fSmall) - MeasureW(L"ab", g_fSmall);
    for (auto& w : words) {
        float ww = MeasureW(w.w.c_str(), g_fSmall) - S(2);
        if (x > 0 && x + ww > width) { lines.push_back({}); x = 0; }
        lines.back().push_back(w); x += ww + sp;
    }
    if (lines.back().empty()) lines.pop_back();
    return lines;
}
static float CalBodyH() {
    float w = PaneW() - S(28);
    if (!g_calAsk && !g_calibrating && !CalFailed()) return S(4) + (float)UsedSpeakers().size() * S(21) - S(5) + S(12);   // the list
    float h = CalText(w).size() * S(17.25f) + S(10);
    if (g_calibrating) h += S(2) + S(4) + S(12);   // progress bar
    return h;
}
static RectF CalCard() {
    float h = S(14) + S(17) + S(4) + CalBodyH() + S(24) + S(14);
    return RectF(S(12), PaneBottom() - S(14) - h, g_W - S(24), h);
}
static RectF CalBtn(int which) {
    RectF c = CalCard(); float y = c.Y + c.Height - S(14) - S(24);
    const wchar_t* primary = g_calAsk ? L"Start" : g_calibrating ? nullptr : L"Done";
    const wchar_t* second = g_calAsk ? L"Cancel" : g_calibrating ? L"Stop" : nullptr;
    float pw = primary ? S(22) + MeasureW(primary, g_f11s) : 0, x = c.X + c.Width - S(14);
    if (which == 1) return primary ? RectF(x - pw, y, pw, S(24)) : RectF();
    if (!second) return RectF();
    float sw = S(22) + MeasureW(second, g_f11s);
    return RectF(x - (primary ? pw + S(6) : 0) - sw, y, sw, S(24));
}
static void DrawCalCard(Graphics& g) {
    if (!g_calShow) return;
    RectF c = CalCard(); float rad = S(12);
    Shadow(g, c, rad); FillRound(g, T.popup, c, rad);
    Font f13(g_famSemi, S(13), FontStyleRegular, UnitPixel), fB(g_famSemi, S(11.5f), FontStyleRegular, UnitPixel);
    bool done = !g_calAsk && !g_calibrating && !CalFailed();
    std::wstring title = g_calAsk ? L"Auto sync" : g_calibrating ? L"Measuring " + std::to_wstring(std::min(g_calK + 1, (int)std::max<size_t>(1, g_calIds.size()))) + L" of " + std::to_wstring(std::max<size_t>(1, g_calIds.size()))
                       : done ? L"Synced" : L"Couldn't sync";
    float tx = c.X + S(14), ty = c.Y + S(14) + S(8.5f);
    Icon(g, done ? "check" : "timer", S(15), T.accent, tx + S(7.5f), ty);
    Text(g, title.c_str(), &f13, T.t1, RectF(tx + S(23), ty - S(10), c.Width - S(50), S(20)));
    float y = c.Y + S(14) + S(17) + S(4);
    if (done) {   // what each speaker waits; the slowest waits nothing
        y += S(4);
        for (auto& id : UsedSpeakers()) {
            int d = ShownDelay(id);
            Text(g, OutName(id).c_str(), g_fSmall, T.t1, RectF(tx, y, c.Width - S(140), S(16)));
            if (g_calMissed.count(id)) Text(g, L"not heard", &fB, Color(255, 232, 72, 72), RectF(c.X + c.Width - S(14) - S(120), y, S(120), S(16)), StringAlignmentFar);
            else if (d) { wchar_t t[24]; swprintf(t, 24, L"+%d ms", d); Text(g, t, &fB, T.accent, RectF(c.X + c.Width - S(14) - S(120), y, S(120), S(16)), StringAlignmentFar); }
            else Text(g, L"slowest · 0 ms", g_fSmall, T.t3, RectF(c.X + c.Width - S(14) - S(120), y, S(120), S(16)), StringAlignmentFar);
            y += S(21);
        }
    } else {
        auto lines = CalText(c.Width - S(28));
        float sp = MeasureW(L"a b", g_fSmall) - MeasureW(L"ab", g_fSmall);
        for (auto& ln : lines) {
            float x = tx;
            for (auto& w : ln) { Font* f = w.bold ? &fB : g_fSmall; Text(g, w.w.c_str(), f, w.bold ? T.t1 : T.t3, RectF(x - S(1), y, S(400), S(17.25f))); x += TextW(g, w.w.c_str(), f) - S(2) + sp; }
            y += S(17.25f);
        }
        y += S(10);
        if (g_calibrating) {   // how far along
            RectF bar(tx, y + S(2), c.Width - S(28), S(4));
            FillRound(g, T.subtle2, bar, S(2));
            float f = g_calIds.empty() ? 0.f : (float)g_calK / g_calIds.size();
            if (f > 0) FillRound(g, T.accent, RectF(bar.X, bar.Y, bar.Width * f, bar.Height), S(2));
        }
    }
    RectF b0 = CalBtn(0), b1 = CalBtn(1);
    if (b0.Width > 0) GhostBtn(g, b0, g_calAsk ? L"Cancel" : L"Stop", g_hover.h == H_CALCANCEL);
    if (b1.Width > 0) GhostBtn(g, b1, g_calAsk ? L"Start" : L"Done", g_hover.h == H_CALSTART || g_hover.h == H_CALDONE, true);
}
static int MeasuredShown(const std::wstring& id) {   // what Auto sync measured, shown the same way as the chip (slowest 0)
    auto it = g_delayMeasured.find(id); if (it == g_delayMeasured.end()) return ShownDelay(id);
    int m = 0; bool first = true;
    for (auto& u : UsedSpeakers()) { auto f = g_delayMeasured.find(u); int d = f != g_delayMeasured.end() ? f->second : DelayFor(u); if (first || d < m) m = d; first = false; }
    bool isDef = false; for (auto& o : g_out) if (o.id == id && o.isDefault) isDef = true;
    return (isDef ? 0 : it->second) - m;
}
static std::wstring DelayNote(int i, bool*) {
    if (i < 0 || i >= (int)g_out.size()) return L"";
    int base = MeasuredShown(g_out[i].id), now = DelayOf(i), tweak = now - base;
    std::wstring s = L"Auto sync measured +" + std::to_wstring(base) + L" ms";
    if (tweak) s += L". Your tweak: " + std::wstring(tweak > 0 ? L"+" : L"−") + std::to_wstring(abs(tweak)) + L" ms";
    return s + L".";
}
static Graphics* MeasureG();
static float DelayNoteLines() {
    StringFormat sf; RectF out; INT chars = 0, lines = 0;
    std::wstring t = DelayNote(g_delayOpen);
    MeasureG()->MeasureString(t.c_str(), -1, g_fSmall, RectF(0, 0, S(228), 1000), &sf, &out, &chars, &lines);
    return (float)std::max(1, (int)lines);
}
static void DrawDelayPopupBody(Graphics& g) {
    RectF chip;
    if (g_delayOpen < 0 || !DelayAnchor(chip)) return;
    RectF pop = DelayPopup(chip);
    float rad = S(10);
    Shadow(g, pop, rad);
    FillRound(g, T.popup, pop, rad);
    Font f13(g_famSemi, S(13), FontStyleRegular, UnitPixel);
    Text(g, OutLabel(g_out[g_delayOpen]).c_str(), &f13, T.t1, RectF(pop.X + S(14), pop.Y + S(12), pop.Width - S(28), S(17)));
    for (int k = 0; k < 2; k++) {
        RectF b = k ? DlPlus(pop) : DlMinus(pop); bool hv = g_hover.h == (k ? H_DLPLUS : H_DLMINUS);
        FillRound(g, hv ? T.subtle3 : T.subtle2, b, S(8));
        Font f18(g_famText, S(18), FontStyleRegular, UnitPixel);
        Text(g, k ? L"+" : L"−", &f18, T.t1, b, StringAlignmentCenter);
    }
    {   // "+200 ms", big, in the accent
        Font f21(g_famSemi, S(21), FontStyleRegular, UnitPixel);
        wchar_t t[16]; swprintf(t, 16, L"+%d", DelayOf(g_delayOpen));
        float w1 = TextW(g, t, &f21), w2 = TextW(g, L"ms", g_fSmall), cx = pop.X + pop.Width / 2, x = cx - (w1 + S(2) + w2) / 2, cy = pop.Y + S(37) + S(17);
        Text(g, t, &f21, T.accent, RectF(x, cy - S(14), w1 + S(4), S(28)));
        Text(g, L"ms", g_fSmall, T.t3, RectF(x + w1 + S(2) - S(2), cy - S(7), w2 + S(6), S(18)));
    }
    std::wstring note = DelayNote(g_delayOpen);
    TextWrap(g, note.c_str(), g_fSmall, T.t3, RectF(pop.X + S(14), pop.Y + S(79), pop.Width - S(28), DelayNoteLines() * S(17.25f) + S(4)));
    bool canReset = DelayOf(g_delayOpen) != MeasuredShown(g_out[g_delayOpen].id);
    GhostBtn(g, DlReset(pop), L"Reset", g_hover.h == H_DLRESET, false, canReset);
    GhostBtn(g, DlZero(pop), L"0 ms", g_hover.h == H_DLZERO, false, DelayOf(g_delayOpen) != 0);
}

static void DrawDropdown(Graphics& g) {
    RectF btn;
    if (!DropdownRect(btn)) { ClosePop(g, g_paDD); return; }
    RectF pop = DropdownPopup(btn);
    float t = PopT(g_paDD, (long long)g_ddKind * 100000 + g_ddOpen);
    DrawPopAnimated(g, g_paDD, pop, t, pop.Y < btn.Y, [&](Graphics& gg) { DrawDropdownBody(gg); });
}
static void DrawDelayPopup(Graphics& g) {
    RectF chip;
    if (g_delayOpen < 0 || !DelayAnchor(chip)) { ClosePop(g, g_paDelay); return; }
    RectF pop = DelayPopup(chip);
    float t = PopT(g_paDelay, g_delayOpen);
    DrawPopAnimated(g, g_paDelay, pop, t, pop.Y < chip.Y, [&](Graphics& gg) { DrawDelayPopupBody(gg); });
}

static bool g_dwmRound = false;

// Smooth changes: when the theme, style or accent changes, both windows fade from the old look to the new one.
struct Fade { std::vector<BYTE> last, from, scratch; int w = 0, h = 0; DWORD start = 0, armed = 0, ms = 380; float t = 1; bool on = false; int top = 0; };   // start = 0: the clock begins at the first frame painted in the new look
static Fade g_fadeFly, g_fadeSet;
static const DWORD FADE_THEME_MS = 380, FADE_PANE_MS = 200;
static float EaseInOut(float t) { return t < .5f ? 4 * t * t * t : 1 - powf(-2 * t + 2, 3) / 2; }
enum { TIMER_FADE = 11 };
static void FadeApply(Fade& f, void* bitsV, int w, int h) {   // call after drawing, before showing
    BYTE* bits = (BYTE*)bitsV; size_t n = (size_t)w * h * 4;
    f.t = 1;
    if (f.on && !f.start && GetTickCount() - f.armed > 1500) f.on = false;   // never painted in the new look: don't replay it later
    if (!f.on) { f.last.assign(bits, bits + n); f.w = w; f.h = h; return; }   // reuses its memory
    if (!f.start) f.start = GetTickCount();   // the restyle itself takes a moment; time the fade from the first new frame, not from the click
    std::vector<BYTE>& fresh = f.scratch; fresh.assign(bits, bits + n);
    {
        float t = (GetTickCount() - f.start) / (float)f.ms;
        if (t >= 1 || f.w != w || f.h != h || f.from.size() != n) f.on = false;
        else {
            t = EaseInOut(t); f.t = t;
            int a = (int)(t * 256);
            for (size_t i = (size_t)std::max(0, std::min(h, f.top)) * w * 4; i < n; i++) bits[i] = (BYTE)(f.from[i] + (((int)bits[i] - (int)f.from[i]) * a >> 8));
        }
    }
    f.last.swap(fresh); f.w = w; f.h = h;
}
static void FadeFree(Fade& f) { std::vector<BYTE>().swap(f.last); std::vector<BYTE>().swap(f.from); std::vector<BYTE>().swap(f.scratch); f.on = false; }
static void StartFade() {
    for (Fade* f : {&g_fadeFly, &g_fadeSet}) {
        if (f == &g_fadeFly && !g_visible) { f->on = false; continue; }   // hidden: nothing to fade, and it must not replay when it opens
        if (!f->last.empty()) { f->from = f->last; f->start = 0; f->armed = GetTickCount(); f->ms = FADE_THEME_MS; f->on = true; f->top = 0; }
    }
    if (g_hwnd) SetTimer(g_hwnd, TIMER_FADE, 15, nullptr);
}
static void StartPaneFade() {   // tab switch: cross-fade the content under the tabs only
    if (g_fadeFly.last.empty()) return;
    g_fadeFly.from = g_fadeFly.last; g_fadeFly.start = 0; g_fadeFly.armed = GetTickCount(); g_fadeFly.ms = FADE_PANE_MS; g_fadeFly.on = true; g_fadeFly.top = (int)S(54);
    if (g_hwnd) SetTimer(g_hwnd, TIMER_FADE, 15, nullptr);
}
// One 32-bit drawing surface per window, kept between frames (animations paint ~60 times a second)
struct Canvas { HBITMAP dib = nullptr; void* bits = nullptr; int w = 0, h = 0; };
static Canvas g_cvFly, g_cvSet;
static HBITMAP CanvasFor(Canvas& c, HDC hdc, int w, int h, void** bits) {
    if (!c.dib || c.w != w || c.h != h) {
        if (c.dib) DeleteObject(c.dib);
        BITMAPINFO bi = {}; bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
        c.bits = nullptr; c.dib = CreateDIBSection(hdc, &bi, DIB_RGB_COLORS, &c.bits, nullptr, 0); c.w = w; c.h = h;
        if (!c.dib) { c.w = c.h = 0; c.bits = nullptr; }
    }
    *bits = c.bits; return c.dib;
}
static void CanvasFree(Canvas& c) { if (c.dib) DeleteObject(c.dib); c = Canvas(); }
static void Paint(HDC hdc) {
    if (g_W <= 0 || g_H <= 0) return;
    // 32-bit premultiplied canvas: alpha is honoured by DWM when Glass (acrylic) is on
    void* bits = nullptr;
    HBITMAP dib = CanvasFor(g_cvFly, hdc, g_W, g_H, &bits);
    if (!dib) return;
    HDC mdc = CreateCompatibleDC(hdc);
    HGDIOBJ old = SelectObject(mdc, dib);
    {
        Bitmap canvas(g_W, g_H, g_W * 4, PixelFormat32bppPARGB, (BYTE*)bits);
        Graphics g(&canvas);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(T.glass ? TextRenderingHintAntiAliasGridFit : TextRenderingHintClearTypeGridFit);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetCompositingMode(CompositingModeSourceCopy);
        { SolidBrush clr(T.surface); g.FillRectangle(&clr, 0, 0, g_W, g_H); }
        g.SetCompositingMode(CompositingModeSourceOver);
        Layout(); ClampScroll(); Layout();

        // pane
        g.SetClip(RectF(0, PaneTop(), (float)g_W, PaneBottom() - PaneTop()));
        for (int i = 0; i < (int)g_els.size(); i++) {   // a screen with night light on gets a faint warm wash, as in the design
            if (g_els[i].k != E_MONHEAD) continue;
            int mi = g_els[i].idx; if (mi < 0 || mi >= (int)g_mons.size() || WinNight() != 1) continue;
            float bottom = g_els[i].r.Y + g_els[i].r.Height;
            for (auto& e2 : g_els) if (e2.idx == mi && (e2.k == E_MONB || e2.k == E_MONC || e2.k == E_MONDIM || e2.k == E_MONO)) bottom = std::max(bottom, e2.r.Y + e2.r.Height);
            FillRound(g, Color(18, 255, 138, 42), RectF(g_els[i].r.X, g_els[i].r.Y - S(4), g_els[i].r.Width, bottom + S(2) - g_els[i].r.Y + S(4)), S(10));
        }
        for (int i = 0; i < (int)g_els.size(); i++) DrawEl(g, i);
        float view = PaneBottom() - PaneTop();
        if (g_contentH > view + 1) {
            float th = std::max(S(28), view * view / g_contentH);
            float ty = PaneTop() + S(4) + (view - th - S(8)) * (g_scroll[SI()] / (g_contentH - view));
            FillRound(g, T.t3, RectF(g_W - S(6), ty, S(3), th), S(1.5f));
        }
        g.ResetClip();

        // header strip: repaint the surface so scrolled rows never show behind the tabs
        g.SetCompositingMode(CompositingModeSourceCopy);
        { SolidBrush sb(T.surface); g.FillRectangle(&sb, RectF(0, 0, (float)g_W, PaneTop())); g.FillRectangle(&sb, RectF(0, PaneBottom(), (float)g_W, S(FTR))); }
        g.SetCompositingMode(CompositingModeSourceOver);

        {
        // tabs
        FillRound(g, T.tabsBg, RectF(S(12), S(12), g_W - S(24), S(38)), S(8));
        const wchar_t* names[3] = {L"Sound", L"Apps", L"Display"};
        {   // the selected pill glides from tab to tab
            RectF r0 = TabRect(0), r1 = TabRect(1);
            RectF pr(r0.X + TabPos() * (r1.X - r0.X), r0.Y, r0.Width, r0.Height);
            FillRound(g, T.tabSel, pr, S(6));
        }
        for (int i = 0; i < 3; i++) {
            RectF r = TabRect(i);
            bool sel = g_tab == i, hov = g_hover.h == H_TAB && g_hover.idx == i;
            if (!sel && hov && fabsf(TabPos() - i) > 0.5f) FillRound(g, T.hover, r, S(6));
            Font* f = sel ? g_fTab600 : g_fTab;
            float tw = TextW(g, names[i], f), total = S(17) + S(8) + tw, sx = r.X + (r.Width - total) / 2;
            Icon(g, i == 0 ? "speaker" : i == 1 ? "apps" : "sun", S(17), T.t1, sx + S(8.5f), r.Y + r.Height / 2);
            Text(g, names[i], f, T.t1, RectF(sx + S(17) + S(8), r.Y, tw + S(4), r.Height));
        }
        }

        // footer (same surface as the panel: no separate band)
        float fy = PaneBottom() + S(FTR) / 2;
        Icon(g, "mixer", S(14), T.t1, S(16) + S(7), fy);
        {   // "Knob" with the version (or the update pill) underneath
            float nx = S(16) + S(14) + S(10);
            bool upd = g_updState != UPD_NONE; Color red(255, 240, 90, 90);   // an update is waiting: the name and the version turn red, and a click on either one updates
            Text(g, APP_NAME, g_fSmall600, upd ? red : T.t1, RectF(nx, fy - S(14), S(120), S(15)));
            std::wstring vt = L"v" APP_VERSION;
            if (g_updState == UPD_AVAILABLE) vt = L"Update to v" + g_updVersion;
            else if (g_updState == UPD_DOWNLOADING) vt = L"Updating\u2026";
            else if (g_updState == UPD_FAILED) vt = L"Update failed \u00B7 retry";
            else if (g_updChecking) vt = L"Checking\u2026";
            float vw = TextW(g, vt.c_str(), g_fSmall);
            if (upd) {
                g_verRect = RectF(nx - S(6), fy - S(17), std::max(S(130), vw + S(12)), S(35)); g_verClick = RectF();
                if (g_hover.h == H_UPDATE) FillRound(g, T.subtle2, g_verRect, S(6));
                Text(g, vt.c_str(), g_f11, red, RectF(nx, fy + S(1), vw + S(8), S(14)));
            } else {
                g_verRect = RectF();
                g_verClick = RectF(nx - S(6), fy - S(17), S(130), S(35));
                if (g_hover.h == H_VERSION) FillRound(g, T.subtle2, g_verClick, S(6));
                Text(g, vt.c_str(), g_f11, T.t3, RectF(nx, fy + S(1), vw + S(8), S(14)));
            }
        }
        {   // Keep awake: a cup, in the accent on a tinted square while it's on
            RectF r = AwakeRect();
            if (g_keepAwake) FillRound(g, WithAlpha(T.accent, g_hover.h == H_AWAKE ? 70 : 48), r, S(6));
            else if (g_hover.h == H_AWAKE) FillRound(g, T.hover, r, S(6));
            Icon(g, "awake", S(20), g_keepAwake ? T.accent : T.t1, r.X + r.Width / 2, r.Y + r.Height / 2);
        }
        {   // Bluetooth: straight to Windows' Bluetooth & devices page (pairing, connecting a speaker)
            RectF r = BtSetRect();
            if (g_hover.h == H_BTSET) FillRound(g, T.hover, r, S(6));
            Icon(g, "bt", S(20), T.t1, r.X + r.Width / 2, r.Y + r.Height / 2);   // Knob's own drawing: the icon font has no Bluetooth sign (it showed an empty box)
        }
        {   // mute every microphone
            RectF r = MicAllRect();
            bool muted = AllMicsMuted();
            if (muted) FillRound(g, Color(60, 232, 72, 72), r, S(6));
            else if (g_hover.h == H_MICALL) FillRound(g, T.hover, r, S(6));
            Glyph(g, muted ? G_MICOFF : G_MIC, g_fIcon, muted ? Color(255, 232, 72, 72) : T.t1, r.X + r.Width / 2, r.Y + r.Height / 2);
        }
        {   // refresh (spins while rescanning)
            RectF r = RefreshRect();
            if (g_hover.h == H_REFRESH) FillRound(g, T.hover, r, S(6));
            DWORD now = GetTickCount();
            if (now < g_spinUntil) {
                g.TranslateTransform(r.X + r.Width / 2, r.Y + r.Height / 2);
                g.RotateTransform((float)((now % 700) * 360 / 700));
                Glyph(g, G_REFRESH, g_fIcon, T.t1, 0, 0);
                g.ResetTransform();
            } else Glyph(g, G_REFRESH, g_fIcon, T.t1, r.X + r.Width / 2, r.Y + r.Height / 2);
        }
        if (IdentShown()) {
            if (g_hover.h == H_IDENT) FillRound(g, T.hover, IdentRect(), S(6));
            Icon(g, "identify", S(18), T.t1, IdentRect().X + S(16), IdentRect().Y + S(16));
        }
        DrawIconBtn(g, GearRect(), G_SETTINGS, T.t1, g_hover.h == H_GEAR);

        // popups on top
        DrawDropdown(g);
        DrawDelayPopup(g);
        if (g_tab == T_SOUND) DrawCalCard(g);
        if (!g_dwmRound) { Pen bp(T.subtle3, S(1)); g.DrawRectangle(&bp, RectF(0, 0, g_W - 1.f, g_H - 1.f)); }
    }
    FadeApply(g_fadeFly, bits, g_W, g_H);
    BitBlt(hdc, 0, 0, g_W, g_H, mdc, 0, 0, SRCCOPY);
    SelectObject(mdc, old);
    DeleteDC(mdc);
}

static void ForceForeground(HWND h) {   // Windows only lets the active app take focus; borrow the active window's input for a moment
    if (!h) return;
    HWND fg = GetForegroundWindow();
    if (fg == h) return;
    DWORD me = GetCurrentThreadId(), ft = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    bool att = ft && ft != me && AttachThreadInput(me, ft, TRUE);
    BringWindowToTop(h); SetForegroundWindow(h);
    if (att) AttachThreadInput(me, ft, FALSE);
}
static void ShowFlyout();
static void PairHide() {   // Settings lost the foreground to another app: tuck the panel away with it
    if (!g_set || !g_visible || g_pairHidden) return;
    g_pairHidden = true; BudsWinClose();
    ShowWindow(g_hwnd, SW_HIDE);
}
static void PairBack() {   // you clicked another app: panel and Settings both stay on screen, behind that app like normal windows
    if (!g_set || !g_visible || g_pairHidden) return;
    SetWindowPos(g_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(g_set, g_hwnd, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);   // Settings sits right under the panel
}
static void PairShow(bool activateSettings) {   // Settings came back: bring the panel back beside it
    if (!g_set) return;
    if (g_pairHidden) { g_pairHidden = false; ShowWindow(g_hwnd, SW_SHOWNOACTIVATE); InvalidateRect(g_hwnd, nullptr, FALSE); }
    if (g_visible) {   // like G-Helper's extra windows: both are ordinary windows (not always on top) and come forward together
        SetWindowPos(g_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);   // not always-on-top...
        SetWindowPos(g_hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);   // ...but above every other app (NOTOPMOST alone leaves it where it was)
        SetWindowPos(g_set, g_hwnd, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);   // Settings right under the panel
    }
    if (activateSettings) { if (IsIconic(g_set)) ShowWindow(g_set, SW_RESTORE); SetForegroundWindow(g_set); }
}
static void HideFlyout();
static void OpenSettings(int page, bool newProfile);


static void SetTab(int t);
static void NextOutput();
static void StartAutoSync();
static void SwitchOutput(int i);
static HMONITOR PanelMonitor() {   // the screen Knob's windows open on
    if (g_openOn == 0) { POINT o = {0, 0}; return MonitorFromPoint(o, MONITOR_DEFAULTTOPRIMARY); }
    POINT pt; GetCursorPos(&pt); return MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
}
static void EnergySaverToggle();
static void HkMedia(int a);
static void RunHotkey(int a, const std::wstring& param = L"") {
    if (a == HK_OPEN) { if (g_set && (g_visible || g_pairHidden)) PairShow(true); else if (g_visible) HideFlyout(); else ShowFlyout(); return; }
    if (a == HK_TABSOUND || a == HK_TABAPPS || a == HK_TABDISPLAY) {   // open straight on that tab
        int t = a == HK_TABSOUND ? T_SOUND : a == HK_TABAPPS ? T_APPS : T_DISPLAY;
        bool front = GetForegroundWindow() == g_hwnd;
        if (g_visible && !g_set && front && g_tab == t) { HideFlyout(); return; }   // same keys again closes it (only the panel on its own)
        if (g_pairHidden) PairShow(false);   // Settings is open behind another app: bring the panel back first
        if (!g_visible) { g_tab = t; g_tabStart = 0; ShowFlyout(); }   // g_tabStart = 0: the tab highlight jumps straight to this tab
        else {   // already open (or behind other windows): go to that tab and take focus
            LoadEndpoints(eRender, g_out); LoadEndpoints(eCapture, g_in);
            SetTab(t);
            if (t == T_APPS) { LoadApps(); UpdatePeaks(); }
            InvalidateRect(g_hwnd, nullptr, FALSE);
            if (g_set) PairShow(false);   // Settings comes forward with the panel
            ForceForeground(g_hwnd);
        }
        return;
    }
    int d = DefaultOut();
    switch (a) {
    case HK_NEXTOUT: NextOutput(); break;
    case HK_VOLUP: case HK_VOLDOWN:
        if (d >= 0) {
            float delta = (a == HK_VOLUP ? 1 : -1) * g_step / 100.f;
            for (int i = 0; i < (int)g_out.size(); i++) if (OutSelected(i)) SetEndpointLevel(g_out[i], g_out[i].level + delta);
            UpdateTrayTip();
            g_volOwnT = GetTickCount(); PopVolumeChanged(true);
        }
        break;
    case HK_MUTE: TrayMuteToggle(); break;
    case HK_MIC: MicToggleMute(true); break;
    case HK_APPMUTE: {   // the app whose window is in front
        DWORD pid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        std::wstring path = ToLower(ProcPath(pid));
        LoadApps(true);   // the app in front may be quiet right now, so look at every app Windows knows
        for (auto& ap : g_apps) {
            if (ap.system) continue;
            bool match = std::find(ap.pids.begin(), ap.pids.end(), pid) != ap.pids.end() || (!path.empty() && ap.key == path);
            if (!match) continue;
            ap.mute = !ap.mute;
            for (auto* sv : ap.vols) sv->SetMute(ap.mute, nullptr);
            break;
        }
        if (!g_visible) FreeApps(); else LoadApps();   // back to the mixer's list
        break;
    }
    case HK_BRIUP: case HK_BRIDOWN: {
        for (int i = 0; i < (int)g_mons.size(); i++) {
            if (!g_mons[i].ok) continue;
            int p = std::max(0, std::min(100, g_mons[i].pct + (a == HK_BRIUP ? g_step : -g_step)));
            g_mons[i].pct = p; MonSet(i, 0, p);
        }
        if (g_visible) InvalidateRect(g_hwnd, nullptr, FALSE);
        PopBrightnessShortcut();
        break;
    }
    case HK_INPUT: {   // that screen to that input; a screen not answering over DDC/CI is left alone, quietly
        size_t b = param.rfind(L'|'); if (b == std::wstring::npos) break;
        std::wstring nm = param.substr(0, b); int code = (int)wcstol(param.c_str() + b + 1, nullptr, 16);
        for (int i = 0; i < (int)g_mons.size(); i++) if (g_mons[i].name == nm) {
            if (g_mons[i].ok && code > 0) { KLog(L"DDC", L"shortcut: %s to input %02X", nm.c_str(), code); SetMonitorInput(i, code); if (g_visible) InvalidateRect(g_hwnd, nullptr, FALSE); }
            break;
        }
        break;
    }
    case HK_SWITCHTO: for (int i = 0; i < (int)g_out.size(); i++) if (g_out[i].name == param || OutLabel(g_out[i]) == param) { SwitchOutput(i); break; } break;
    case HK_APPLYPROF: for (int i = 0; i < (int)g_prof.size(); i++) if (g_prof[i].name == param && !g_prof[i].v.empty()) { ApplyProfile(i); break; } break;
    case HK_SCREENOFF: ScreenOffNow(); break;
    case HK_PARTY: HideFlyout(); PartyStart(); break;
    case HK_SYNC: StartAutoSync(); break;
    case HK_MEDIASHOW: case HK_PLAYPAUSE: case HK_NEXTSONG: case HK_PREVSONG: HkMedia(a); break;
    case HK_ENERGY: EnergySaverToggle(); break;
    }
}

// ---------------------------------------------------------------- style (Solid / Glass)
// Acrylic blur with our own tint (the system backdrop's built-in tint is too heavy to read as glass)
struct KnobAccentPolicy { int state; int flags; DWORD gradient; int anim; };
struct KnobWinCompAttr { int attr; PVOID data; SIZE_T size; };
typedef BOOL (WINAPI* PFN_SWCA)(HWND, KnobWinCompAttr*);
static bool SetAccent(HWND h, int state, DWORD abgr) {
    static PFN_SWCA swca = (PFN_SWCA)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute");
    if (!swca) return false;
    KnobAccentPolicy ap = {state, 0, abgr, 0};
    KnobWinCompAttr d = {19 /*WCA_ACCENT_POLICY*/, &ap, sizeof(ap)};
    return swca(h, &d) != FALSE;
}
static bool TransparencyOn() {   // Settings > Personalization > Colors > Transparency effects
    DWORD v = 1, sz = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &v, &sz);
    return v != 0;
}
static void ApplyStyle() {
    LoadTheme();   // need T.dark for the tint
    bool want = g_style == 1 && TransparencyOn();
    int none = 1; DwmSetWindowAttribute(g_hwnd, 38, &none, sizeof(none));   // no system backdrop; we blur ourselves
    // tint is AABBGGRR: dark ~45% #1C1C1C, light ~55% #F3F3F3
    DWORD tint = T.dark ? 0xA8141414 : 0x98F3F3F3;   // only a touch lighter than before (dark ~66%, was ~72%)
    T.glass = want && SetAccent(g_hwnd, 4 /*ACCENT_ENABLE_ACRYLICBLURBEHIND*/, tint);
    if (!T.glass) SetAccent(g_hwnd, 0, 0);
    MARGINS m = T.glass ? MARGINS{-1, -1, -1, -1} : MARGINS{0, 0, 0, 0};
    DwmExtendFrameIntoClientArea(g_hwnd, &m);
    BOOL dark = T.dark;
    DwmSetWindowAttribute(g_hwnd, 20, &dark, sizeof(dark));
    LoadTheme();
    if (g_visible) InvalidateRect(g_hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- identify displays
static std::vector<HWND> g_identWnds;
static LRESULT CALLBACK IdentProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        RECT rc; GetClientRect(h, &rc);
        {
            Graphics g(dc);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
            g.Clear(T.surface);
            int num = (int)GetWindowLongPtrW(h, GWLP_USERDATA);
            wchar_t s[4]; swprintf(s, 4, L"%d", num);
            Font f(g_famSemi, (REAL)(rc.bottom * 0.6), FontStyleRegular, UnitPixel);
            StringFormat sf; sf.SetAlignment(StringAlignmentCenter); sf.SetLineAlignment(StringAlignmentCenter);
            SolidBrush b(T.t1);
            g.DrawString(s, -1, &f, RectF(0, 0, (REAL)rc.right, (REAL)rc.bottom), &sf, &b);
        }
        EndPaint(h, &ps);
        return 0;
    }
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(h, msg, wp, lp);
}
static void CloseIdentify() { for (HWND w : g_identWnds) DestroyWindow(w); g_identWnds.clear(); }
static void IdentifyDisplays() {
    CloseIdentify();
    for (int i = 0; i < (int)g_mons.size(); i++) {
        RECT r = g_mons[i].rc;
        int sz = std::max(120, std::min(220, (int)(r.bottom - r.top) / 5));
        int x = r.left + (r.right - r.left - sz) / 2, y = r.top + (r.bottom - r.top - sz) / 2;
        HWND w = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                                 L"KnobIdent", L"", WS_POPUP, x, y, sz, sz, nullptr, nullptr, g_inst, nullptr);
        if (!w) continue;
        SetWindowLongPtrW(w, GWLP_USERDATA, i + 1);
        SetLayeredWindowAttributes(w, 0, 235, LWA_ALPHA);
        DWORD pref = 2; DwmSetWindowAttribute(w, 33, &pref, sizeof(pref));
        ShowWindow(w, SW_SHOWNOACTIVATE);
        g_identWnds.push_back(w);
    }
    SetTimer(g_hwnd, TIMER_IDENT, 2500, nullptr);
}

// ---------------------------------------------------------------- flyout show/hide
static void ApplyDpi(int dpi) {
    if (dpi == g_dpi && g_fName) return;
    g_dpi = dpi; g_scale = dpi / 96.f;
    InitFonts();
    ClearProcCache();
}

static void PositionFlyout() {
    HMONITOR hm = g_visible ? MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTONEAREST) : PanelMonitor();
    UINT dx = 96, dy = 96;
    GetDpiForMonitor(hm, MDT_EFFECTIVE_DPI, &dx, &dy);
    ApplyDpi((int)dx);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(hm, &mi);
    RECT wa = mi.rcWork, mr = mi.rcMonitor;
    int w = (int)S(LW);
    int maxH = (wa.bottom - wa.top) - (int)S(24);
    int h = std::min((int)(S(TABH) + S(PANEH) + S(FTR)), maxH);   // fixed size; content scrolls
    g_W = w; g_H = h;
    int m = (int)S(12);
    int x = wa.right - w - m, y = wa.bottom - h - m;
    if (wa.top > mr.top) y = wa.top + m;
    if (wa.left > mr.left) x = wa.left + m;
    SetWindowPos(g_hwnd, g_set ? HWND_NOTOPMOST : HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE); PopRaise();   // on top only as a quick flyout; next to Settings it is a normal window
}

static void StartAnim() { if (g_visible && g_tab == T_APPS) SetTimer(g_hwnd, TIMER_ANIM, 70, nullptr); else KillTimer(g_hwnd, TIMER_ANIM); }

// The panel comes in like Windows' quick settings: a short rise from the taskbar side with a fade, then it's an ordinary window again.
static DWORD g_panelInT0 = 0; static int g_panelInY = 0, g_panelInFrom = 0;
static const int PANEL_IN_MS = 220;
static void PanelInStep() {
    float t = std::min(1.f, (GetTickCount() - g_panelInT0) / (float)PANEL_IN_MS), k = 1 - powf(1 - t, 3);   // eases out, like Windows'
    RECT r; GetWindowRect(g_hwnd, &r);
    SetWindowPos(g_hwnd, nullptr, r.left, g_panelInY + (int)lroundf(g_panelInFrom * (1 - k)), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (t < 1) { SetLayeredWindowAttributes(g_hwnd, 0, (BYTE)lroundf(255 * k), LWA_ALPHA); return; }
    KillTimer(g_hwnd, TIMER_PANELIN);
    SetWindowLongPtrW(g_hwnd, GWL_EXSTYLE, GetWindowLongPtrW(g_hwnd, GWL_EXSTYLE) & ~WS_EX_LAYERED);   // in place: back to a plain window
    RedrawWindow(g_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_FRAME);
}
static void PanelInStart() {
    BOOL anim = TRUE; SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim, 0);
    if (!anim || g_set) return;   // Windows' "Animation effects" off, or the panel sits next to Settings
    RECT r; GetWindowRect(g_hwnd, &r);
    MONITORINFO mi = {sizeof(mi)}; GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi);
    g_panelInY = r.top; g_panelInFrom = (int)S(24) * (mi.rcWork.top > mi.rcMonitor.top ? -1 : 1);   // from the taskbar's side
    SetWindowLongPtrW(g_hwnd, GWL_EXSTYLE, GetWindowLongPtrW(g_hwnd, GWL_EXSTYLE) | WS_EX_LAYERED);
    SetLayeredWindowAttributes(g_hwnd, 0, 0, LWA_ALPHA);
    SetWindowPos(g_hwnd, nullptr, r.left, r.top + g_panelInFrom, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    g_panelInT0 = GetTickCount(); SetTimer(g_hwnd, TIMER_PANELIN, 8, nullptr);
}
static void PanelInStop() {   // hidden (or Settings opened) mid-way: back to a plain window where it belongs
    if (!g_panelInT0) return;
    g_panelInT0 = 0; KillTimer(g_hwnd, TIMER_PANELIN);
    if (GetWindowLongPtrW(g_hwnd, GWL_EXSTYLE) & WS_EX_LAYERED) {
        RECT r; GetWindowRect(g_hwnd, &r);
        SetWindowPos(g_hwnd, nullptr, r.left, g_panelInY, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        SetWindowLongPtrW(g_hwnd, GWL_EXSTYLE, GetWindowLongPtrW(g_hwnd, GWL_EXSTYLE) & ~WS_EX_LAYERED);
    }
}
static void ShowFlyout() {
    if (g_pairHidden) { PairShow(true); return; }   // Settings is open: bring the pair back
    KillTimer(g_hwnd, TIMER_TRIM);
    LoadEndpoints(eRender, g_out);
    LoadEndpoints(eCapture, g_in);
    BudsSync();
    if (g_budsLive && !g_demo) BudsPut(0xC007);   // earbuds Knob talks to: fresh battery for each part
    LoadApps();
    UpdatePeaks();
    UpdateTrayTip();
    BrightRequest(!g_monsLoaded, g_monsLoaded);
    PositionFlyout();
    PanelInStop(); PanelInStart();
    ShowWindow(g_hwnd, SW_SHOW);
    ForceForeground(g_hwnd);
    g_visible = true;
    g_shownTick = GetTickCount(); g_hadFocus = false; g_focusRetried = false;
    SetTimer(g_hwnd, TIMER_FOCUSWATCH, 150, nullptr);   // a safety net next to WM_ACTIVATE: not in front any more means closed
    SetTimer(g_hwnd, TIMER_REFRESH, 1000, nullptr);
    StartAnim();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

static void HideFlyout() {
    if (!g_visible) return;
    if (g_set) return;   // the panel stays while Settings is open (Esc, clicking away, tray and shortcut all wait)
    g_visible = false;
    g_dragEl = -1; g_ddOpen = -1; g_delayOpen = -1;
    SaveSettings();
    if (g_capture >= 0) { g_capture = -1; RegisterHotkeys(); }
    if (GetCapture() == g_hwnd) ReleaseCapture();
    KillTimer(g_hwnd, TIMER_REFRESH);
    KillTimer(g_hwnd, TIMER_FOCUSWATCH);
    KillTimer(g_hwnd, TIMER_ANIM);
    PanelInStop();
    ShowWindow(g_hwnd, SW_HIDE);
    BudsWinClose();   // part of the panel: they go together
    g_hideTick = GetTickCount();
    FreeApps();
    SetTimer(g_hwnd, TIMER_TRIM, 60000, nullptr);   // hidden for a minute: give back the memory used for drawing
}

static void SetTab(int t) {
    if (t == g_tab) return;
    g_tabFrom = TabPos(); g_tabTo = (float)t; g_tabStart = GetTickCount();
    g_tab = t;
    StartPaneFade(); KickAnim();
    g_hover = Hit(); g_ddOpen = -1; g_delayOpen = -1;
    if (t == T_APPS) { LoadApps(); UpdatePeaks(); }
    if (t == T_DISPLAY) BrightRequest(!g_monsLoaded, g_monsLoaded);
    SaveSettings();
    StartAnim();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- output selection
static void ToggleOutput(int i) {
    Endpoint& e = g_out[i];
    if (e.isDefault) {
        // turning off the output Windows uses: hand the role to another selected output (if any)
        for (int j = 0; j < (int)g_out.size(); j++) {
            if (j != i && g_mirror.count(g_out[j].id)) {
                std::wstring nid = g_out[j].id;
                g_mirror.erase(nid);
                SetDefaultDevice(nid);
                break;
            }
        }
    } else if (g_mirror.count(e.id)) g_mirror.erase(e.id);
    else g_mirror.insert(e.id);
    SaveSettings();
    LoadEndpoints(eRender, g_out);
    RestartRouter();
    UpdateTrayTip();
}

static bool IsCallEndpoint(const Endpoint& e) {   // Bluetooth hands-free (call quality) output
    std::wstring l = ToLower(e.rawName + L" " + e.rawIface);
    return e.bt && (ToLower(e.rawName) == L"headset" || l.find(L"hands-free") != std::wstring::npos);
}
// "Turn off displays" without locking: real screen-off sends Modern Standby laptops to sleep (and the lock screen),
// so Knob covers every screen with black and turns brightness to 0, then puts everything back on any input.
static std::vector<HWND> g_blackWnds;
static std::vector<std::pair<std::wstring, int>> g_blackPrev;   // each dimmed monitor's brightness before, by name
static std::vector<std::wstring> g_blackPowered;   // monitors told to switch their screen off (by name: the list can change while they're off)
static POINT g_blackPt; static DWORD g_blackTick;
static std::vector<std::wstring> g_wakeAgain; static int g_wakeAgainN = 0;   // monitors Knob switched off, told "on" again a few times after waking (also when they reappear)
static std::map<std::wstring, int> g_brightOwed;   // brightness owed to a monitor the black screen dimmed but that was asleep when you came back: sent when it reappears
// the black fades in over BLACK_FADE ms, then the screens' own brightness goes to 0; waking fades it back out
static const DWORD BLACK_FADE = 320;
static int g_blackDir = 0;              // 1 fading to black, -1 fading back, 0 holding
static DWORD g_blackT0; static int g_blackA = 0, g_blackA0 = 0;
static bool g_blackCursorHidden = false;
// Locked: nobody is at the screen, and Windows turns the screens off by itself there, so Knob's idle "Turn off displays" waits.
// Windows says when the session locks and unlocks (WM_WTSSESSION_CHANGE); the input desktop is checked too, for before that's set up.
static bool g_sessLocked = false;
static bool SessionLocked() {
    if (g_sessLocked) return true;
    HDESK d = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!d) return true;   // the lock screen's desktop can't be opened from the user's session
    wchar_t nm[64] = {}; DWORD n = 0; GetUserObjectInformationW(d, UOI_NAME, nm, sizeof(nm), &n); CloseDesktop(d);
    return _wcsicmp(nm, L"Default") != 0;
}
static void BlackSetAlpha(int a) { g_blackA = a; for (HWND w : g_blackWnds) SetLayeredWindowAttributes(w, 0, (BYTE)a, LWA_ALPHA); }
static void BlackDestroy() {
    for (HWND w : g_blackWnds) DestroyWindow(w);
    g_blackWnds.clear(); g_blackDir = 0; g_blackA = 0;
}
static void BlackoutEnd(bool now = false) {   // now = at exit: no fade, never leave the screens dark
    if (g_blackWnds.empty()) return;
    if (g_blackDir == -1 && !now) return;   // already ending (every mouse move while it fades out asks again)
    if (g_blackCursorHidden) { ShowCursor(TRUE); g_blackCursorHidden = false; }
    for (auto& bp : g_blackPrev) {   // brightness back first, under the black; a monitor not back yet is owed it
        bool here = false; for (int i = 0; i < (int)g_mons.size(); i++) if (g_mons[i].name == bp.first) { g_mons[i].pct = bp.second; MonSet(i, 0, bp.second); here = true; }
        if (!here) { g_brightOwed[bp.first] = bp.second; DdcLog(L"%s  not here when the black screen ended: brightness %d is sent when it reappears", bp.first.c_str(), bp.second); }
    }
    g_blackPrev.clear();
    for (auto& n : g_blackPowered) for (int i = 0; i < (int)g_mons.size(); i++) if (g_mons[i].name == n) SetMonitorPower(i, true);   // back on first, under the black
    KLog(L"OFF", L"black screen ends (%d monitor(s) to switch back on)", (int)g_blackPowered.size());
    if (!g_blackPowered.empty()) {   // and again until each monitor says it's on: one waking from deep standby can miss the first ones
        EnterCriticalSection(&g_bcs); for (auto& n : g_blackPowered) g_pwrSeen.erase(n); LeaveCriticalSection(&g_bcs);
        g_wakeAgain = g_blackPowered; g_wakeAgainN = 60; SetTimer(g_hwnd, TIMER_WAKEAGAIN, 2000, nullptr);
    }
    g_blackPowered.clear();
    if (now) { BlackDestroy(); return; }
    if (g_blackDir == -1) return;
    g_blackDir = -1; g_blackA0 = g_blackA; g_blackT0 = GetTickCount();
    SetTimer(g_blackWnds[0], 1, 15, nullptr);
}
static LRESULT CALLBACK BlackProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND: { if (GetWindowLongPtrW(h, GWLP_USERDATA) & 1) return 1; RECT r; GetClientRect(h, &r); FillRect((HDC)wp, &r, (HBRUSH)GetStockObject(BLACK_BRUSH)); return 1; }
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); if (GetWindowLongPtrW(h, GWLP_USERDATA) & 1) PaintClock(h, dc); EndPaint(h, &ps); return 0; }
    case WM_SETCURSOR: SetCursor(nullptr); return TRUE;
    case WM_TIMER: {   // one fade step; smooth start and end
        if (wp == 3) {   // Windows' own "last input" time: keyboard, mouse, touchpad, pen, whatever window they went to
            LASTINPUTINFO li = {sizeof(li)};
            if (g_blackDir != -1 && GetLastInputInfo(&li) && (int)(li.dwTime - g_blackTick) > 800) { KillTimer(h, 3); BlackoutEnd(); }   // not the click or key that started it
            return 0;
        }
        if (wp == 2) { SetWindowLongPtrW(h, GWLP_USERDATA, ((LONG_PTR)(GetTickCount() % 9409) << 1) | 1); InvalidateRect(h, nullptr, FALSE); return 0; }   // the clock: next minute, a little elsewhere
        float t = std::min(1.f, (GetTickCount() - g_blackT0) / (float)BLACK_FADE), e = t * t * (3 - 2 * t);
        int target = g_blackDir == 1 ? 255 : 0;
        BlackSetAlpha(g_blackA0 + (int)lroundf((target - g_blackA0) * e));
        if (t >= 1) {
            KillTimer(h, 1);
            if (g_blackDir == 1) {   // fully black: now dim every display we control to 0, remembering where it was
                g_blackDir = 0;
                g_blackPrev.clear();
                for (int i = 0; i < (int)g_mons.size(); i++) if (g_mons[i].ok && !IsClockScreen(g_mons[i].rc)) { g_blackPrev.push_back({g_mons[i].name, g_mons[i].pct}); MonSet(i, 0, 0, false); }   // the clock's screen keeps its brightness
                g_wakeAgain.clear(); g_wakeAgainN = 0; KillTimer(g_hwnd, TIMER_WAKEAGAIN);   // (a wake still being confirmed from last time must not switch them on now)
                KLog(L"OFF", L"black screen: brightness to 0%s", g_offFull ? L", monitors switched off" : L"");
                if (g_offFull) for (int i = 0; i < (int)g_mons.size(); i++)   // monitors: their own power-down, so the backlight goes dark too
                    if (!g_mons[i].internal && g_mons[i].cloneOf < 0 && !IsClockScreen(g_mons[i].rc)) { SetMonitorPower(i, false); g_blackPowered.push_back(g_mons[i].name); }
            } else if (g_blackDir == -1) BlackDestroy();
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (GetTickCount() - g_blackTick < 800) return 0;   // ignore the click that started it
        POINT p; GetCursorPos(&p);
        if (abs(p.x - g_blackPt.x) > 6 || abs(p.y - g_blackPt.y) > 6) BlackoutEnd();
        return 0;
    }
    case WM_KEYDOWN: case WM_SYSKEYDOWN: case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_MOUSEWHEEL:
        if (GetTickCount() - g_blackTick > 300) BlackoutEnd();
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}
static BOOL CALLBACK BlackMonProc(HMONITOR, HDC, LPRECT rc, LPARAM) {
    HWND w = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED, L"KnobBlack", L"", WS_POPUP, rc->left, rc->top, rc->right - rc->left, rc->bottom - rc->top, nullptr, nullptr, g_inst, nullptr);
    if (w && IsClockScreen(*rc)) { SetWindowLongPtrW(w, GWLP_USERDATA, ((LONG_PTR)(GetTickCount() % 9409) << 1) | 1); SetTimer(w, 2, 60000, nullptr); }
    if (w) { SetLayeredWindowAttributes(w, 0, 0, LWA_ALPHA); ShowWindow(w, SW_SHOW); g_blackWnds.push_back(w); }   // starts see-through, then fades to black
    return TRUE;
}
static void MediaStart();
static void BlackoutStart() {
    if (!g_blackWnds.empty()) return;
    static bool reg = false;
    if (!reg) { WNDCLASSW wc = {}; wc.lpfnWndProc = BlackProc; wc.hInstance = g_inst; wc.lpszClassName = L"KnobBlack"; wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH); RegisterClassW(&wc); reg = true; }
    if (g_offClock && g_ckNow) MediaStart();
    EnumDisplayMonitors(nullptr, nullptr, BlackMonProc, 0);
    if (g_blackWnds.empty()) return;
    SetForegroundWindow(g_blackWnds[0]);
    ShowCursor(FALSE); g_blackCursorHidden = true;
    GetCursorPos(&g_blackPt); g_blackTick = GetTickCount();
    g_blackDir = 1; g_blackA0 = 0; g_blackA = 0; g_blackT0 = GetTickCount();
    SetTimer(g_blackWnds[0], 1, 15, nullptr);
    SetTimer(g_blackWnds[0], 3, 100, nullptr);   // any key or mouse anywhere ends it, also when the black isn't the window in front
}
static void ClickOutput(int i);
static std::map<std::wstring, DWORD> g_outArrived;   // when each output last appeared (a default that moved to a device that just connected is Windows' doing, not yours)
static DWORD g_outPickedT = 0;   // when you last picked a speaker yourself in Knob
static void PopDevice(const std::wstring& id, bool warn = false);
static void AutoSwitchCheck() {   // headphones or earbuds just appeared: play there; gone: go back. The preferred speaker comes first
    std::set<std::wstring> now; for (auto& o : g_out) now.insert(o.id);
    bool card = g_prevOutKnown;   // Knob's first look at start-up switches quietly
    DWORD tnow = GetTickCount();
    for (auto& o : g_out) if (g_prevOutKnown && !g_prevOutIds.count(o.id)) g_outArrived[o.id] = tnow;
    int pi = -1; for (int k = 0; k < (int)g_out.size(); k++) if (!g_prefOut.empty() && g_out[k].id == g_prefOut) pi = k;
    if (pi >= 0) {   // it's here: it plays, unless you chose another speaker yourself since it connected
        int di = DefaultOut();
        bool arrived = !g_prevOutKnown || !g_prevOutIds.count(g_prefOut);   // it just connected (or Knob just started)
        bool tookOver = di >= 0 && di != pi && g_outArrived.count(g_out[di].id) && tnow - g_outArrived[g_out[di].id] < 8000;   // a device that just connected took the sound (Windows, or a headset)
        bool yours = tnow - g_outPickedT < 8000;   // you just picked it in Knob: that stays
        bool inGroup = g_mirror.count(g_prefOut) > 0;   // it already plays, together with others
        if (!g_out[pi].isDefault && !inGroup && !yours && (arrived || tookOver)) {
            KLog(L"AUDIO", L"preferred speaker %s: %s", g_out[pi].name.c_str(), arrived ? L"connected, playing there" : L"another device took over as it connected, back to it");
            g_autoTarget.clear(); g_autoPrev.clear(); g_autoPrevMirror.clear();
            std::wstring pid = g_out[pi].id;
            ClickOutput(pi);
            if (card) PopDevice(pid);
        }
        g_prevOutIds.clear(); for (auto& o : g_out) g_prevOutIds.insert(o.id);
        g_prevOutKnown = true;
        return;   // while it's here, the headphones rule waits
    }
    if (g_prevOutKnown && g_autoSwitch) {
        const Endpoint* pick = nullptr;   // prefer the music output over a Bluetooth "calls" one
        for (auto& o : g_out) if (!g_prevOutIds.count(o.id) && (o.icon == DI_HEADPHONES || o.icon == DI_EARBUDS))
            if (!pick || (IsCallEndpoint(*pick) && !IsCallEndpoint(o))) pick = &o;
        if (pick) {
            std::wstring id = pick->id; bool isDef = pick->isDefault;
            if (!isDef || !g_mirror.empty()) {   // the headphones alone, like clicking them; remember what played before
                for (auto& d : g_out) if (d.isDefault) g_autoPrev = d.id;
                g_autoPrevMirror = g_mirror;
                g_autoTarget = id;
                for (int k = 0; k < (int)g_out.size(); k++) if (g_out[k].id == id) { ClickOutput(k); if (card) PopDevice(id); break; }
            }
        }
        if (!g_autoTarget.empty() && !now.count(g_autoTarget)) {   // they disconnected
            if (now.count(g_autoPrev)) {
                SetDefaultDevice(g_autoPrev); LoadEndpoints(eRender, g_out);
                for (auto& m : g_autoPrevMirror) if (now.count(m) && m != g_autoPrev) g_mirror.insert(m);   // the speakers that played together before
                if (!g_mirror.empty()) { SaveSettings(); RestartRouter(); }
                if (card) PopDevice(g_autoPrev);
            }
            g_autoPrevMirror.clear();
            g_autoTarget.clear(); g_autoPrev.clear();
        }
    }
    g_prevOutIds.clear(); for (auto& o : g_out) g_prevOutIds.insert(o.id);
    g_prevOutKnown = true;
}
static void ClickOutput(int i);
static void BtBusyCheck() {   // a Connect or Disconnect in progress: done once the device shows up (or goes away); a connected one plays at once
    DWORD now = GetTickCount();
    for (auto it = g_btBusy.begin(); it != g_btBusy.end();) {
        BtBusy& b = it->second; int oi = BtOutIndex(it->first); bool drop = false;
        if (b.state < 0) drop = now - b.tEnd > 4000;   // "Didn't connect" stays a moment, then the row is back to Connect
        else if (b.connect && oi >= 0) { KLog(L"AUDIO", L"connected: %s", g_out[oi].name.c_str()); if (!g_out[oi].isDefault) { g_outPickedT = now; ClickOutput(oi); } drop = true; }
        else if (!b.connect && oi < 0) { if (g_btOffNext.cont == it->first) g_btOff = g_btOffNext; drop = true; }   // gone: its row stays, faded, with Connect
        else if (now - b.t0 > (b.connect ? 20000u : 9000u)) { b.state = -1; b.tEnd = now; }   // nothing happened: off, out of range, or busy with a phone
        it = drop ? g_btBusy.erase(it) : std::next(it);
    }
    if (!g_btOff.cont.empty() && BtOutIndex(g_btOff.cont) >= 0 && !g_demo) g_btOff = BtOff();   // it's back
    if (g_btBusy.empty() && g_hwnd) { KillTimer(g_hwnd, TIMER_BTCONN); BudsSync(); }   // (one that wouldn't go gets its controls back)
    if (g_visible && g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
}
static void ClickOutput(int i) {   // a click switches to that speaker alone, like Windows; several speakers live in Settings › Sound
    bool had = !g_mirror.empty(); CopyMuteClear();
    g_mirror.clear();
    if (!g_out[i].isDefault) SetDefaultDevice(g_out[i].id);
    LoadEndpoints(eRender, g_out);
    if (had) { SaveSettings(); RestartRouter(); }
    UpdateTrayTip();
}
static void SwitchOutput(int i) {   // shortcut "Switch to": that speaker, with the same popup as Next speaker
    if (i < 0 || i >= (int)g_out.size()) return;
    std::wstring id = g_out[i].id;
    ClickOutput(i);
    PopDevice(id);
    if (g_visible) InvalidateRect(g_hwnd, nullptr, FALSE);
}
static void NextOutput() {   // shortcut: the next speaker in the list (skips Bluetooth call-quality outputs)
    int n = (int)g_out.size(), d = DefaultOut();
    for (int k = 1; k < n; k++) {
        int i = (d + k + n) % n;
        if (IsCallEndpoint(g_out[i])) continue;
        std::wstring id = g_out[i].id;
        ClickOutput(i);
        PopDevice(id);
        if (g_visible) InvalidateRect(g_hwnd, nullptr, FALSE);
        return;
    }
}

// ---------------------------------------------------------------- tray menu (native, follows dark mode)
static void AllowDarkMenus() {   // undocumented uxtheme ordinals
    HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    typedef int(WINAPI * SetPreferredAppMode_t)(int);
    typedef void(WINAPI * FlushMenuThemes_t)();
    auto setMode = (SetPreferredAppMode_t)(void*)GetProcAddress(ux, MAKEINTRESOURCEA(135));
    auto flush = (FlushMenuThemes_t)(void*)GetProcAddress(ux, MAKEINTRESOURCEA(136));
    if (setMode) setMode(1);
    if (flush) flush();
}

static void ShowTrayMenu() {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, L"Open");
    AppendMenuW(m, MF_STRING, 4, L"Settings");
    if (g_budsLive) AppendMenuW(m, MF_STRING, 5, L"Earbuds");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (g_keepAwake ? MF_CHECKED : 0), 2, L"Keep awake");
    AppendMenuW(m, MF_STRING | (StartupEnabled() ? MF_CHECKED : 0), 3, L"Start with Windows");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | MF_GRAYED, 0, APP_NAME L" " APP_VERSION);
    AppendMenuW(m, MF_STRING, 9, L"Exit");
    POINT pt; GetCursorPos(&pt);
    SetForegroundWindow(g_hwnd);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, g_hwnd, nullptr);
    DestroyMenu(m);
    switch (cmd) {
    case 1: ShowFlyout(); break;
    case 2: g_keepAwake = !g_keepAwake; ApplyKeepAwake(); SaveSettings(); UpdateTrayTip(); if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE); break;
    case 3: SetStartup(!StartupEnabled()); break;
    case 4: OpenSettings(0, false); break;
    case 5: OpenBudsWin(); break;
    case 9: DestroyWindow(g_hwnd); break;
    }
}


// ---------------------------------------------------------------- refresh everything
static void RefreshAll() {
    LoadEndpoints(eRender, g_out);
    LoadEndpoints(eCapture, g_in);
    if (g_tab == T_APPS) { LoadApps(); UpdatePeaks(); }
    RestartRouter();
    UpdateTrayTip();
    BrightRequest(true, false);   // re-detect displays and read brightness/contrast/orientation again
    g_spinUntil = GetTickCount() + 900;
    SetTimer(g_hwnd, TIMER_SPIN, 30, nullptr);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- updates from GitHub releases
static int ParseVer(const std::wstring& v) {   // "v1.10.2" -> packed number
    int a = 0, b = 0, c = 0;
    swscanf(v.c_str() + (v.size() && (v[0] == L'v' || v[0] == L'V') ? 1 : 0), L"%d.%d.%d", &a, &b, &c);
    return (std::min(a, 1023) << 20) | (std::min(b, 1023) << 10) | std::min(c, 1023);   // room for each part up to 1023 (8 bits ran out at 255)
}
static bool HttpGet(const std::wstring& url, std::string& out, const std::wstring& saveTo, DWORD* status, int timeoutMs, const wchar_t* agent) {
    URL_COMPONENTS uc = {sizeof(uc)};
    wchar_t host[256] = {}, path[2048] = {};
    uc.lpszHostName = host; uc.dwHostNameLength = 256; uc.lpszUrlPath = path; uc.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return false;
    HINTERNET ses = WinHttpOpen(agent ? agent : L"Knob/" APP_VERSION, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) return false;
    if (timeoutMs > 0) WinHttpSetTimeouts(ses, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
    bool ok = false;
    HINTERNET con = WinHttpConnect(ses, host, uc.nPort, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : nullptr;
    if (req) {
        if (WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(req, nullptr)) {
            DWORD code = 0, sz = sizeof(code);
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz, WINHTTP_NO_HEADER_INDEX);
            if (status) *status = code;
            if (code == 200) {
                HANDLE f = saveTo.empty() ? INVALID_HANDLE_VALUE : CreateFileW(saveTo.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                ok = saveTo.empty() || f != INVALID_HANDLE_VALUE;
                DWORD avail = 0;
                while (ok && WinHttpQueryDataAvailable(req, &avail) && avail) {
                    std::vector<char> buf(avail); DWORD rd = 0;
                    if (!WinHttpReadData(req, buf.data(), avail, &rd)) { ok = false; break; }
                    if (f != INVALID_HANDLE_VALUE) { DWORD wr; WriteFile(f, buf.data(), rd, &wr, nullptr); }
                    else out.append(buf.data(), rd);
                }
                if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
            }
        }
        WinHttpCloseHandle(req);
    }
    if (con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return ok;
}
struct UpdInfo { std::wstring version, url; };
// Updates come straight from the repo: dist/version.txt + dist/Knob.exe on the main branch
#define UPDATE_RAW L"https://raw.githubusercontent.com/" UPDATE_REPO L"/main/dist/"
static DWORD WINAPI UpdateCheckProc(LPVOID) {
    std::string j;
    UpdInfo* info = nullptr;
    DWORD code = 0;
    WPARAM kind = 0;   // 0 = result or unreachable, 2 = no build in the repo yet
    // GitHub's raw files are cached for a few minutes, so version.txt and Knob.exe can briefly disagree.
    // Ask which commit main is on right now, then read both files from that exact commit (never cached stale).
    std::wstring base = UPDATE_RAW;
    {
        std::string api;
        if (HttpGet(L"https://api.github.com/repos/" UPDATE_REPO L"/commits/main", api, L"", nullptr, 0)) {
            size_t a = api.find("\"sha\":\""), b = a == std::string::npos ? a : api.find('"', a + 7);
            if (a != std::string::npos && b != std::string::npos && b - (a + 7) == 40) {
                std::string sha = api.substr(a + 7, 40);
                base = L"https://raw.githubusercontent.com/" UPDATE_REPO L"/" + std::wstring(sha.begin(), sha.end()) + L"/dist/";
            }
        }
    }
    if (HttpGet(base + L"version.txt", j, L"", &code, 0)) {
        std::string v;
        for (char c : j) if ((c >= '0' && c <= '9') || c == '.') v += c; else if (!v.empty()) break;
        if (!v.empty()) info = new UpdInfo{std::wstring(v.begin(), v.end()), base + L"Knob.exe"};
        else kind = 2;
    } else if (code == 404) kind = 2;
    if (!g_hwnd || !PostMessageW(g_hwnd, WM_APP_UPDINFO, kind, (LPARAM)info)) delete info;
    InterlockedExchange(&g_updBusy, 0);
    return 0;
}
static void CheckForUpdates() {
    if (InterlockedExchange(&g_updBusy, 1)) return;
    HANDLE t = CreateThread(nullptr, 0, UpdateCheckProc, nullptr, 0, nullptr);
    if (t) CloseHandle(t); else InterlockedExchange(&g_updBusy, 0);
}
static std::wstring FileVersionOf(const std::wstring& file) {   // "1.37.2" from the exe's version resource
    DWORD h = 0, n = GetFileVersionInfoSizeW(file.c_str(), &h);
    if (!n) return L"";
    std::vector<BYTE> b(n);
    VS_FIXEDFILEINFO* fi = nullptr; UINT len = 0;
    if (!GetFileVersionInfoW(file.c_str(), 0, n, b.data()) || !VerQueryValueW(b.data(), L"\\", (void**)&fi, &len) || !fi) return L"";
    return std::to_wstring(HIWORD(fi->dwFileVersionMS)) + L"." + std::to_wstring(LOWORD(fi->dwFileVersionMS)) + L"." + std::to_wstring(HIWORD(fi->dwFileVersionLS));
}
static DWORD WINAPI UpdateDownloadProc(LPVOID p) {   // like G-Helper: download, then the new exe replaces this one and restarts
    std::wstring* url = (std::wstring*)p;
    wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
    std::wstring file = std::wstring(tmp) + L"Knob-update-" + std::to_wstring(GetTickCount()) + L".exe";   // fresh name: an old copy can't block it
    std::string dummy;
    DWORD code = 0;
    bool ok = HttpGet(*url, dummy, file, &code, 0);
    if (!ok) { Sleep(1500); ok = HttpGet(*url, dummy, file, &code, 0); }   // one retry
    delete url;
    std::wstring err;
    if (!ok) err = code ? L"GitHub answered HTTP " + std::to_wstring(code) : L"Couldn't download it";
    else {   // must be a real exe, not an error page
        HANDLE f = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        char mz[2] = {}; DWORD rd = 0; LARGE_INTEGER sz = {};
        if (f != INVALID_HANDLE_VALUE) { ReadFile(f, mz, 2, &rd, nullptr); GetFileSizeEx(f, &sz); CloseHandle(f); }
        if (rd != 2 || mz[0] != 'M' || mz[1] != 'Z' || sz.QuadPart < 100000) err = L"The download wasn't a valid Knob.exe";
        else {   // it must really be the newer version, or the same old one would just reinstall itself
            std::wstring got = FileVersionOf(file);
            if (!got.empty() && ParseVer(got) <= ParseVer(APP_VERSION)) err = L"GitHub sent an older copy (" + got + L"). Try again in a few minutes";
        }
    }
    if (err.empty()) {
        std::wstring cmd = L"\"" + file + L"\" --update";
        STARTUPINFOW si = {sizeof(si)}; PROCESS_INFORMATION pi = {};
        AllowSetForegroundWindow(ASFW_ANY);   // this click gave us the right to come to the front: pass it on, so the new copy's panel can open in front when it starts
        if (CreateProcessW(file.c_str(), &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
            return 0;   // the new copy closes us
        }
        DWORD e = GetLastError();
        err = e == ERROR_ACCESS_DENIED || e == 1260 /*blocked by policy*/ || e == 4551 /*Smart App Control*/
            ? L"Windows blocked the new version from starting (error " + std::to_wstring(e) + L")"
            : L"Couldn't start the new version (error " + std::to_wstring(e) + L")";
    }
    if (!err.empty()) DeleteFileW(file.c_str());
    PostMessageW(g_hwnd, WM_APP_UPDINFO, 1, (LPARAM)new std::wstring(err));
    return 0;
}
static void StartUpdate() {
    if (g_updUrl.empty()) return;
    g_updState = UPD_DOWNLOADING;
    HANDLE t = CreateThread(nullptr, 0, UpdateDownloadProc, new std::wstring(g_updUrl), 0, nullptr);
    if (t) CloseHandle(t); else g_updState = UPD_FAILED;
    if (g_visible) InvalidateRect(g_hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- sound levels (Party screen, Pulse glow)
// A loopback copy of the main speaker split into bands, low notes first. The thread only runs while something
// on screen draws from it (the party screen, or a media flyout with Pulse), and stops the moment that closes.
static const int LV_N = 48;
static float g_lv[LV_N];                // 0..1 per band, written by the level thread
static volatile LONG g_lvRefs = 0, g_lvStop = 0;
static HANDLE g_lvThread = nullptr;
static void Fft(float* re, float* im, int n) {   // in place, radix 2
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
    }
    for (int len = 2; len <= n; len <<= 1) {
        float a = -6.2831853f / len, wr = cosf(a), wi = sinf(a);
        for (int i = 0; i < n; i += len) {
            float cr = 1, ci = 0;
            for (int k = 0; k < len / 2; k++) {
                int p = i + k, q = p + len / 2;
                float tr = re[q] * cr - im[q] * ci, ti = re[q] * ci + im[q] * cr;
                re[q] = re[p] - tr; im[q] = im[p] - ti; re[p] += tr; im[p] += ti;
                float nr = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = nr;
            }
        }
    }
}
static DWORD WINAPI LevelProc(LPVOID) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (g_demo) {   // demo builds: no sound to listen to, so the bands move like music
        float t = 0, w[LV_N]; for (int b = 0; b < LV_N; b++) w[b] = (b * 37 % 100) / 100.f;
        while (!g_lvStop) {
            Sleep(16); t += 0.045f; float beat = powf(std::max(0.f, sinf(t * 7.3f)), 5);
            for (int b = 0; b < LV_N; b++) { float f = b / (float)(LV_N - 1); w[b] = std::max(0.f, std::min(1.f, w[b] + ((b * 7919 + (int)(t * 1000)) % 100 / 100.f - .5f) * .2f));
                float target = std::min(1.f, beat * .85f * std::max(0.f, 1 - f * 2.2f) + w[b] * (.25f + .45f * (1 - f * .5f)) * (.5f + .5f * fabsf(sinf(t * (2.1f + b * .7f) + b * 2.3f))) + .06f);
                g_lv[b] += (target - g_lv[b]) * (target > g_lv[b] ? .55f : .14f); }
        }
        for (auto& x : g_lv) x = 0;
        CoUninitialize(); return 0;
    }
    // Every speaker that's playing, not just Windows' main one: an app sent to another speaker (Spotify only on the Bluetooth one,
    // say) is heard too. Each speaker is recorded the way Windows plays it, mixed down to one signal, and looked at together.
    struct Cap { IAudioClient* ac = nullptr; IAudioCaptureClient* cc = nullptr; int ch = 2, bits = 32, fb = 8; float rate = 48000; };
    std::vector<Cap> caps;
    IMMDeviceEnumerator* en = nullptr;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en);
    auto closeAll = [&]() { for (auto& c : caps) { if (c.ac) c.ac->Stop(); if (c.cc) c.cc->Release(); if (c.ac) c.ac->Release(); } caps.clear(); };
    auto openAll = [&]() {
        closeAll();
        IMMDeviceCollection* col = nullptr; UINT n = 0;
        if (!en || FAILED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col)) || FAILED(col->GetCount(&n))) { if (col) col->Release(); return; }
        for (UINT k = 0; k < n; k++) {
            IMMDevice* d = nullptr; Cap c; WAVEFORMATEX* wf = nullptr;
            if (FAILED(col->Item(k, &d))) continue;
            bool ok = SUCCEEDED(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&c.ac)) && SUCCEEDED(c.ac->GetMixFormat(&wf))
                && SUCCEEDED(c.ac->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 1000000, 0, wf, nullptr))
                && SUCCEEDED(c.ac->GetService(__uuidof(IAudioCaptureClient), (void**)&c.cc)) && SUCCEEDED(c.ac->Start());
            if (ok) { c.ch = std::max(1, (int)wf->nChannels); c.bits = wf->wBitsPerSample; c.fb = wf->nBlockAlign; c.rate = (float)wf->nSamplesPerSec; caps.push_back(c); }
            else { if (c.cc) c.cc->Release(); if (c.ac) c.ac->Release(); }
            if (wf) CoTaskMemFree(wf);
            d->Release();
        }
        col->Release();
    };
    openAll();
    if (!caps.empty()) {
        const int N = 1024;
        std::vector<float> ring(N, 0.f), re(N), im(N), win(N);
        for (int i = 0; i < N; i++) win[i] = 0.5f - 0.5f * cosf(6.2831853f * i / (N - 1));
        const float rate = caps[0].rate;   // the bands are placed for this rate; other speakers run at the same or close (the mix format is nearly always 48 kHz)
        int lo[LV_N], hi[LV_N];
        for (int b = 0; b < LV_N; b++) {   // 40 Hz .. 14 kHz, evenly on a log scale like hearing
            float f0 = 40.f * powf(350.f, (float)b / LV_N), f1 = 40.f * powf(350.f, (float)(b + 1) / LV_N);
            lo[b] = std::max(1, (int)(f0 * N / rate)); hi[b] = std::max(lo[b] + 1, (int)(f1 * N / rate));
        }
        int wpos = 0; float agc = 0.02f, sm[LV_N] = {};
        DWORD lastPkt = GetTickCount(), lastOpen = GetTickCount();
        while (!g_lvStop) {
            Sleep(16);
            // the loudest speaker's packets this step go into the ring (one speaker playing is the usual case; two playing the same song look alike)
            size_t best = 0; float bestE = -1; std::vector<std::vector<float>> got(caps.size());
            for (size_t ci = 0; ci < caps.size(); ci++) {
                auto& c = caps[ci]; UINT32 pk = 0; float e = 0;
                while (SUCCEEDED(c.cc->GetNextPacketSize(&pk)) && pk) {
                    BYTE* d = nullptr; UINT32 fr = 0; DWORD fl = 0;
                    if (FAILED(c.cc->GetBuffer(&d, &fr, &fl, nullptr, nullptr))) break;
                    for (UINT32 i = 0; i < fr; i++) {
                        float v = 0;
                        if (!(fl & AUDCLNT_BUFFERFLAGS_SILENT)) {
                            const BYTE* f = d + (size_t)i * c.fb;
                            for (int ch = 0; ch < c.ch && ch < 2; ch++) v += c.bits == 32 ? ((const float*)f)[ch] : ((const short*)f)[ch] / 32768.f;
                        }
                        got[ci].push_back(v); e += v * v;
                    }
                    c.cc->ReleaseBuffer(fr);
                }
                if (!got[ci].empty() && e > bestE) { bestE = e; best = ci; }
            }
            if (bestE >= 0) { for (float v : got[best]) { ring[wpos] = v; wpos = (wpos + 1) % N; } lastPkt = GetTickCount(); }
            if (GetTickCount() - lastPkt > 120) { for (auto& x : ring) x = 0; }   // nothing playing: Windows sends no packets at all
            if (GetTickCount() - lastPkt > 3000 && GetTickCount() - lastOpen > 3000) { lastOpen = GetTickCount(); openAll(); if (caps.empty()) break; }   // quiet a while: a speaker may have come or gone
            for (int i = 0; i < N; i++) { re[i] = ring[(wpos + i) % N] * win[i]; im[i] = 0; }
            Fft(re.data(), im.data(), N);
            float lv[LV_N], mx = 0;
            for (int b = 0; b < LV_N; b++) {
                float s = 0; for (int k = lo[b]; k < hi[b]; k++) s += sqrtf(re[k] * re[k] + im[k] * im[k]);
                lv[b] = s / (hi[b] - lo[b]) * (1.f + 2.f * b / LV_N);   // a little lift for the treble, which carries less energy
                mx = std::max(mx, lv[b]);
            }
            agc = std::max(mx, std::max(0.02f, agc * 0.996f));   // follows the loudest band, so quiet and loud songs both move
            for (int b = 0; b < LV_N; b++) {
                float t = std::min(1.f, lv[b] / agc);
                sm[b] += (t - sm[b]) * (t > sm[b] ? 0.6f : 0.14f);   // quick up, slow fall
                g_lv[b] = sm[b];
            }
        }
    }
    closeAll();
    if (en) en->Release();
    for (auto& x : g_lv) x = 0;
    CoUninitialize();
    return 0;
}
static void LevelsStart() {
    if (InterlockedIncrement(&g_lvRefs) != 1) return;
    g_lvStop = 0; g_lvThread = CreateThread(nullptr, 0, LevelProc, nullptr, 0, nullptr);
}
static void LevelsStop() {
    if (InterlockedDecrement(&g_lvRefs) != 0) return;
    if (g_lvThread) { g_lvStop = 1; WaitForSingleObject(g_lvThread, 1500); CloseHandle(g_lvThread); g_lvThread = nullptr; }
}
static float LvBar(int k, int n) {   // n bars from the bands, each blended with its neighbours so the shape reads as one soft wave
    auto at = [&](int i) { i = std::max(0, std::min(n - 1, i)); int a = i * LV_N / n, b = std::max(a + 1, (i + 1) * LV_N / n); float s = 0; for (int j = a; j < b; j++) s += g_lv[j]; return s / (b - a); };
    return (at(k - 1) + 2 * at(k) + at(k + 1)) / 4;
}

// ---------------------------------------------------------------- now playing (Windows' media sessions: the same list its own media controls show)
// mingw has no header for Windows.Media.Control, so the interfaces are called by their vtable slots (checked against the Windows SDK).
static const IID IID_GsmtcStatics = {0x2050c4ee, 0x11a0, 0x57de, {0xae, 0xd7, 0xc9, 0x7c, 0x70, 0x33, 0x82, 0x45}};
static const IID IID_KnobAsyncInfo = {0x00000036, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
struct MSess { std::wstring aumid, app, title, artist; int status = 0; bool canPP = false, canNext = false, canPrev = false, canShuf = false, canRep = false, canSeek = false, shuffle = false; int repeat = 0; INT64 start = 0, pos = 0, end = 0, updated = 0; };
// Shuffle and repeat show the new state the moment they're clicked. The player confirms a moment later, and snapshots taken before
// it did still carry the old state: for 2 s those are kept to what was clicked, so the button doesn't flicker back and forth.
struct MHold { DWORD t = 0; std::wstring aumid; int shuffle = -1, repeat = -1, status = 0; };   // status: play (4) or pause (5), the same way
static MHold g_mHold;
struct MediaSnap { std::vector<MSess> s; int cur = -1; Gdiplus::Bitmap* cover = nullptr; bool newCover = false; int why = 0; };   // why 2: the next song started on its own
static MediaSnap g_ms;                  // what the flyouts and the party screen show (UI thread)
static Gdiplus::Bitmap* g_cover = nullptr;
static int g_coverGen = 0;   // changes with every new cover, so the flyout's pre-drawn copies know when to be redone
static Color g_coverAcc, g_coverC1, g_coverC2; static bool g_coverHas = false;
static float g_pal[4][3]; static bool g_palHas = false;   // the cover's main colours (up to 4 distinct hues, vivid ones first), for the Party looks and the Pulse
static DWORD g_mediaTid = 0; static HANDLE g_mediaThread = nullptr;
static volatile DWORD g_mediaCmdTick = 0;   // a media key or a flyout button, just now: the song change that follows isn't "Up next"
static std::wstring g_mediaPick;            // the player you picked in the flyout's list ("" = the one Windows shows)
static CRITICAL_SECTION g_mcs;
enum { MC_REFRESH = WM_APP + 1, MC_CMD, MC_QUIT };
enum { MCMD_PLAYPAUSE, MCMD_NEXT, MCMD_PREV, MCMD_SHUFFLE, MCMD_REPEAT, MCMD_SEEK };
static void** Vt(void* o) { return *(void***)o; }
static void Rel(void* o) { if (o) ((IUnknown*)o)->Release(); }
static HRESULT GetP(void* o, int slot, void** out) { *out = nullptr; return ((HRESULT(STDMETHODCALLTYPE*)(void*, void**))Vt(o)[slot])(o, out); }
static std::wstring HStr(void* o, int slot) {
    HSTRING h = nullptr; std::wstring s;
    if (SUCCEEDED(((HRESULT(STDMETHODCALLTYPE*)(void*, HSTRING*))Vt(o)[slot])(o, &h)) && h) { UINT32 n = 0; const wchar_t* p = WindowsGetStringRawBuffer(h, &n); if (p) s.assign(p, n); WindowsDeleteString(h); }
    return s;
}
static bool GetB(void* o, int slot) { BYTE b = 0; ((HRESULT(STDMETHODCALLTYPE*)(void*, BYTE*))Vt(o)[slot])(o, &b); return b != 0; }
static INT64 GetI64(void* o, int slot) { INT64 v = 0; ((HRESULT(STDMETHODCALLTYPE*)(void*, INT64*))Vt(o)[slot])(o, &v); return v; }
static bool Await(void* op, void** res, DWORD ms = 2500) {   // wait for a WinRT async call (on the media thread only); takes the operation
    if (!op) return false;
    void* info = nullptr; bool ok = false;
    if (SUCCEEDED(((IUnknown*)op)->QueryInterface(IID_KnobAsyncInfo, &info)) && info) {
        DWORD t0 = GetTickCount(); int st = 0;
        for (;;) {
            st = 0; ((HRESULT(STDMETHODCALLTYPE*)(void*, int*))Vt(info)[7])(info, &st);
            if (st != 0 || GetTickCount() - t0 > ms) break;
            Sleep(3);
        }
        if (st == 1) ok = res ? SUCCEEDED(GetP(op, 8, res)) : true;   // Completed: IAsyncOperation<T>::GetResults
        Rel(info);
    }
    Rel(op);
    return ok;
}
struct MDelegate : IUnknown {   // the event handler Windows calls when a song, its state or the list of players changes
    LONG ref = 1; WPARAM w;   // w 1: the list of players changed
    explicit MDelegate(WPARAM x) : w(x) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** p) override {
        static const IID agile = {0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}};
        // a WinRT delegate's own IID is generated from its type (a version-5 UUID); anything else isn't implemented here
        if (iid == IID_IUnknown || iid == agile || (iid.Data3 & 0xF000) == 0x5000) { *p = this; AddRef(); return S_OK; }
        *p = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&ref); }
    ULONG STDMETHODCALLTYPE Release() override { LONG r = InterlockedDecrement(&ref); if (!r) delete this; return r; }
    virtual HRESULT STDMETHODCALLTYPE Invoke(void*, void*) { if (g_mediaTid) PostThreadMessageW(g_mediaTid, MC_REFRESH, w, 0); return S_OK; }
    virtual ~MDelegate() {}   // after Invoke, so Invoke stays the fourth slot Windows calls
};
static std::wstring MediaAppName(const std::wstring& id) {   // "Spotify.exe", "308046B0AF4A39CB" or "Microsoft.ZuneMusic_8wekyb3d8bbwe!Microsoft.ZuneMusic" -> a name people know
    static const struct { const wchar_t* k; const wchar_t* n; } known[] = {{L"spotify", L"Spotify"}, {L"msedge", L"Edge"}, {L"chrome", L"Chrome"}, {L"brave", L"Brave"},
        {L"firefox", L"Firefox"}, {L"308046b0af4a39cb", L"Firefox"}, {L"opera", L"Opera"}, {L"vivaldi", L"Vivaldi"}, {L"zunemusic", L"Media Player"}, {L"zunevideo", L"Films & TV"},
        {L"vlc", L"VLC"}, {L"applemusic", L"Apple Music"}, {L"itunes", L"iTunes"}, {L"tidal", L"TIDAL"}, {L"deezer", L"Deezer"}, {L"amazon", L"Amazon Music"},
        {L"foobar", L"foobar2000"}, {L"musicbee", L"MusicBee"}, {L"aimp", L"AIMP"}, {L"discord", L"Discord"}, {L"mpc-", L"MPC"}, {L"potplayer", L"PotPlayer"}};
    std::wstring l = ToLower(id);
    for (auto& k : known) if (l.find(k.k) != std::wstring::npos) return k.n;
    std::wstring s = id;
    size_t b = s.find_last_of(L"\\!"); if (b != std::wstring::npos) s = s.substr(b + 1);
    if (s.size() > 4 && ToLower(s.substr(s.size() - 4)) == L".exe") s.resize(s.size() - 4);
    size_t d = s.find_last_of(L'.'); if (d != std::wstring::npos && d + 1 < s.size()) s = s.substr(d + 1);
    if (!s.empty()) s[0] = towupper(s[0]);
    return s.empty() ? std::wstring(L"Player") : s;
}
static void ReadSess(void* s, MSess& m) {
    m.aumid = HStr(s, 6); m.app = MediaAppName(m.aumid);
    void* pi = nullptr;
    if (SUCCEEDED(GetP(s, 9, &pi)) && pi) {   // GetPlaybackInfo
        int st = 0; ((HRESULT(STDMETHODCALLTYPE*)(void*, int*))Vt(pi)[7])(pi, &st); m.status = st;   // 4 playing, 5 paused
        void* c = nullptr;
        if (SUCCEEDED(GetP(pi, 6, &c)) && c) { m.canNext = GetB(c, 12); m.canPrev = GetB(c, 13); m.canPP = GetB(c, 16) || GetB(c, 6) || GetB(c, 7); m.canShuf = GetB(c, 17); m.canRep = GetB(c, 18); m.canSeek = GetB(c, 20); Rel(c); }
        void* r = nullptr;
        if (SUCCEEDED(GetP(pi, 9, &r)) && r) { int v = 0; ((HRESULT(STDMETHODCALLTYPE*)(void*, int*))Vt(r)[6])(r, &v); m.repeat = v == 2 ? 1 : v == 1 ? 2 : 0; Rel(r); }   // list = all, track = one
        if (SUCCEEDED(GetP(pi, 11, &r)) && r) { BYTE b = 0; ((HRESULT(STDMETHODCALLTYPE*)(void*, BYTE*))Vt(r)[6])(r, &b); m.shuffle = b != 0; Rel(r); }
        Rel(pi);
    }
    void* tl = nullptr;
    if (SUCCEEDED(GetP(s, 8, &tl)) && tl) { INT64 st = GetI64(tl, 6); m.start = st; m.end = std::max<INT64>(0, GetI64(tl, 7) - st); m.pos = std::max<INT64>(0, GetI64(tl, 10) - st); m.updated = GetI64(tl, 11); Rel(tl); }
    void* op = nullptr, *mp = nullptr;
    if (SUCCEEDED(GetP(s, 7, &op)) && Await(op, &mp) && mp) {   // TryGetMediaPropertiesAsync
        m.title = HStr(mp, 6); m.artist = HStr(mp, 9); if (m.artist.empty()) m.artist = HStr(mp, 8);
        Rel(mp);
    }
}
static Gdiplus::Bitmap* ReadCover(void* s, bool* wide = nullptr) {   // the cover, squared and kept small (128 px): it's only ever shown small or blurred; wide: it was a video frame
    Gdiplus::Bitmap* out = nullptr;
    void* op = nullptr, *mp = nullptr, *ref = nullptr;
    if (FAILED(GetP(s, 7, &op)) || !Await(op, &mp) || !mp) return nullptr;
    if (SUCCEEDED(GetP(mp, 15, &ref)) && ref) {   // Thumbnail -> OpenReadAsync -> a stream GDI+ can read
        void* op2 = nullptr, *ras = nullptr;
        if (SUCCEEDED(GetP(ref, 6, &op2)) && Await(op2, &ras) && ras) {
            IStream* st = nullptr;
            if (SUCCEEDED(CreateStreamOverRandomAccessStream((IUnknown*)ras, IID_IStream, (void**)&st)) && st) {
                Gdiplus::Bitmap* b = Gdiplus::Bitmap::FromStream(st);
                if (b && b->GetLastStatus() == Ok && b->GetWidth() > 0 && b->GetHeight() > 0) {
                    UINT w = b->GetWidth(), h = b->GetHeight(), sq = std::min(w, h);
                    if (wide) *wide = w > h * 5 / 4;   // 16:9 and the like: a video's thumbnail, not an album cover
                    out = new Gdiplus::Bitmap(128, 128, PixelFormat32bppPARGB);
                    Graphics g(out); g.SetInterpolationMode(InterpolationModeHighQualityBicubic); g.SetPixelOffsetMode(PixelOffsetModeHalf);
                    g.DrawImage(b, Rect(0, 0, 128, 128), (INT)(w - sq) / 2, (INT)(h - sq) / 2, (INT)sq, (INT)sq, UnitPixel);
                }
                delete b; st->Release();
            }
            Rel(ras);
        }
        Rel(ref);
    }
    Rel(mp);
    if (out) {   // some players (Brave, Chrome) hand over their own app icon when the page gave no artwork: a big see-through area means it's a logo, not a cover, so the lookup goes on
        BitmapData bd; Rect lr(0, 0, 128, 128); int clear = 0;
        if (out->LockBits(&lr, ImageLockModeRead, PixelFormat32bppPARGB, &bd) == Ok) {
            for (int y = 0; y < 128; y++) { const UINT32* row = (const UINT32*)((BYTE*)bd.Scan0 + y * bd.Stride); for (int x = 0; x < 128; x++) if ((row[x] >> 24) < 24) clear++; }
            out->UnlockBits(&bd);
        }
        if (clear > 128 * 128 / 5) { KLog(L"COVER", L"the player's picture is a logo (%d%% see-through), not a cover", clear * 100 / (128 * 128)); delete out; out = nullptr; }
    }
    return out;
}
static std::vector<int> CoverPrint(Gdiplus::Bitmap* b) {   // a tiny summary of a picture (4x4 colours), to tell whether two covers are the same picture
    std::vector<int> v; if (!b) return v;
    Gdiplus::Bitmap sm(4, 4, PixelFormat32bppARGB);
    { Graphics g(&sm); g.SetInterpolationMode(InterpolationModeHighQualityBilinear); g.DrawImage(b, Rect(0, 0, 4, 4), 0, 0, (INT)b->GetWidth(), (INT)b->GetHeight(), UnitPixel); }
    for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) { Color c; sm.GetPixel(x, y, &c); v.push_back(c.GetR()); v.push_back(c.GetG()); v.push_back(c.GetB()); }
    return v;
}
static bool SamePrint(const std::vector<int>& a, const std::vector<int>& b) {
    if (a.empty() || a.size() != b.size()) return false;
    int d = 0; for (size_t i = 0; i < a.size(); i++) d += abs(a[i] - b[i]);
    return d / (int)a.size() < 8;
}
static DWORD WINAPI CoverRecheckProc(LPVOID) { Sleep(2600); if (g_mediaTid) PostThreadMessageW(g_mediaTid, MC_REFRESH, 0, 0); return 0; }   // look at a doubted cover again
static DWORD WINAPI MediaProc(LPVOID) {
    RoInitialize(RO_INIT_MULTITHREADED);
    MSG msg; PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);   // a queue for the events and the buttons
    void* mgr = nullptr, *statics = nullptr; HSTRING cls = nullptr;
    const wchar_t* cn = L"Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager";
    WindowsCreateString(cn, (UINT32)wcslen(cn), &cls);
    if (cls && SUCCEEDED(RoGetActivationFactory(cls, IID_GsmtcStatics, &statics)) && statics) { void* op = nullptr; if (SUCCEEDED(GetP(statics, 6, &op))) Await(op, &mgr, 5000); Rel(statics); }
    if (cls) WindowsDeleteString(cls);
    if (!mgr) { RoUninitialize(); return 0; }   // no media service (Windows 10 before 1809)
    typedef HRESULT (STDMETHODCALLTYPE* PFN_ADD)(void*, void*, INT64*);
    typedef HRESULT (STDMETHODCALLTYPE* PFN_REM)(void*, INT64);
    MDelegate* del = new MDelegate(0), *delList = new MDelegate(1);
    INT64 tCur = 0, tList = 0;
    ((PFN_ADD)Vt(mgr)[8])(mgr, delList, &tCur);    // CurrentSessionChanged
    ((PFN_ADD)Vt(mgr)[10])(mgr, delList, &tList);  // SessionsChanged
    struct Sub { void* s; INT64 t1, t2; };
    std::vector<Sub> subs;
    int shown = -1;
    std::wstring coverKey, lastTitle, lastId, noCoverKey;
    auto resub = [&]() {   // every player, so the list in the flyout and Up next stay right
        for (auto& x : subs) { ((PFN_REM)Vt(x.s)[28])(x.s, x.t1); ((PFN_REM)Vt(x.s)[30])(x.s, x.t2); Rel(x.s); }
        subs.clear(); shown = -1;
        void* list = nullptr;
        if (SUCCEEDED(GetP(mgr, 7, &list)) && list) {
            UINT32 n = 0; ((HRESULT(STDMETHODCALLTYPE*)(void*, UINT32*))Vt(list)[7])(list, &n);
            for (UINT32 i = 0; i < n && i < 12; i++) {
                void* s = nullptr;
                if (FAILED(((HRESULT(STDMETHODCALLTYPE*)(void*, UINT32, void**))Vt(list)[6])(list, i, &s)) || !s) continue;
                Sub x{s, 0, 0};
                ((PFN_ADD)Vt(s)[27])(s, del, &x.t1);   // PlaybackInfoChanged
                ((PFN_ADD)Vt(s)[29])(s, del, &x.t2);   // MediaPropertiesChanged
                subs.push_back(x);
            }
            Rel(list);
        }
    };
    auto send = [&]() {
        MediaSnap* m = new MediaSnap;
        void* cur = nullptr; std::wstring curId;
        if (SUCCEEDED(GetP(mgr, 6, &cur)) && cur) { curId = HStr(cur, 6); Rel(cur); }
        EnterCriticalSection(&g_mcs); std::wstring pick = g_mediaPick; LeaveCriticalSection(&g_mcs);
        for (auto& x : subs) { MSess s; ReadSess(x.s, s); m->s.push_back(s); }
        for (int i = 0; i < (int)m->s.size() && m->cur < 0; i++) if (!pick.empty() && m->s[i].aumid == pick) m->cur = i;   // the one you picked
        for (int i = 0; i < (int)m->s.size() && m->cur < 0; i++) if (m->s[i].aumid == curId) m->cur = i;                   // else the one Windows shows
        for (int i = 0; i < (int)m->s.size() && m->cur < 0; i++) if (m->s[i].status == 4) m->cur = i;
        if (m->cur < 0 && !m->s.empty()) m->cur = 0;
        shown = m->cur;
        if (m->cur >= 0) {
            MSess& c = m->s[m->cur];
            std::wstring key = c.aumid + L"|" + c.title + L"|" + c.artist;
            if (!c.title.empty() && key != coverKey) {
                bool wide = false; Gdiplus::Bitmap* cv = ReadCover(subs[m->cur].s, &wide);
                if (cv && key != coverKey) {   // the last song's picture under a new title: not believed yet (see CoverPrint)
                    static std::vector<int> lastPrint; static std::wstring lastPrintKey, doubtKey; static DWORD doubtT = 0;
                    std::vector<int> pr = CoverPrint(cv);
                    bool sameAsLast = !lastPrintKey.empty() && lastPrintKey != key && lastPrintKey.compare(0, c.aumid.size(), c.aumid) == 0 && SamePrint(pr, lastPrint);
                    if (sameAsLast) {
                        if (doubtKey != key) { doubtKey = key; doubtT = GetTickCount(); KLog(L"COVER", L"player sent the last song's picture with a new song: no cover until the right one comes"); CloseHandle(CreateThread(nullptr, 0, CoverRecheckProc, nullptr, 0, nullptr)); }
                        if (GetTickCount() - doubtT < 2500) { delete cv; cv = nullptr; }
                        else KLog(L"COVER", L"still the same picture: the same album, used");
                    }
                    if (cv) { lastPrint = pr; lastPrintKey = key; }
                }
                if (cv) {   // the player's own picture is the only cover: an album cover, or for a video its thumbnail
                    m->cover = cv; m->newCover = true; coverKey = key;
                    KLog(L"COVER", L"player gave a %s", wide ? L"video thumbnail" : L"cover");
                } else {   // no cover yet (it often arrives a moment after the title): the placeholder, and try again next time
                    m->newCover = true;
                    if (key != noCoverKey) { noCoverKey = key; KLog(L"COVER", L"player gave no cover: placeholder"); }
                }
            }
            if (!c.title.empty()) {
                bool newSong = c.aumid == lastId && !lastTitle.empty() && c.title != lastTitle;
                if (newSong && c.status == 4) m->why = 2;   // a new song is Up next, however it came about (on its own, or from a key)
                lastId = c.aumid; lastTitle = c.title;
            }
        } else if (!coverKey.empty()) { coverKey.clear(); m->newCover = true; }
        if (!PostMessageW(g_hwnd, WM_APP_MEDIA, 0, (LPARAM)m)) { delete m->cover; delete m; }
    };
    resub(); send();
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == MC_QUIT) break;
        if (msg.message == MC_REFRESH) {   // events come in bursts: gather them, then read once
            Sleep(15);
            MSG m2; bool resubNeeded = msg.wParam == 1;
            while (PeekMessageW(&m2, nullptr, MC_REFRESH, MC_REFRESH, PM_REMOVE)) if (m2.wParam == 1) resubNeeded = true;
            UINT32 n = 0; void* list = nullptr;
            if (SUCCEEDED(GetP(mgr, 7, &list)) && list) { ((HRESULT(STDMETHODCALLTYPE*)(void*, UINT32*))Vt(list)[7])(list, &n); Rel(list); }
            if (resubNeeded || n != subs.size()) resub();   // a player opened or closed
            send();
        } else if (msg.message == MC_CMD && shown >= 0 && shown < (int)subs.size()) {
            void* s = subs[shown].s, *op = nullptr;
            switch ((int)msg.wParam) {
            case MCMD_PLAYPAUSE: GetP(s, 20, &op); break;
            case MCMD_NEXT: GetP(s, 16, &op); break;
            case MCMD_PREV: GetP(s, 17, &op); break;
            case MCMD_SHUFFLE: ((HRESULT(STDMETHODCALLTYPE*)(void*, BYTE, void**))Vt(s)[23])(s, (BYTE)(msg.lParam != 0), &op); break;
            case MCMD_REPEAT: ((HRESULT(STDMETHODCALLTYPE*)(void*, int, void**))Vt(s)[21])(s, (int)msg.lParam, &op); break;
            case MCMD_SEEK: ((HRESULT(STDMETHODCALLTYPE*)(void*, INT64, void**))Vt(s)[24])(s, (INT64)msg.lParam, &op); break;
            }
            if (op) Await(op, nullptr, 1500);
            Sleep(50);   // the player needs a moment before it reports the new state
            send();
        }
    }
    for (auto& x : subs) { ((PFN_REM)Vt(x.s)[28])(x.s, x.t1); ((PFN_REM)Vt(x.s)[30])(x.s, x.t2); Rel(x.s); }
    ((PFN_REM)Vt(mgr)[9])(mgr, tCur); ((PFN_REM)Vt(mgr)[11])(mgr, tList);
    Rel(mgr); del->Release(); delList->Release();
    RoUninitialize();
    return 0;
}
static void MediaStart() {   // started the first time something needs it; idle (no polling) until Windows reports a change
    if (g_mediaThread || g_demo) return;
    g_mediaThread = CreateThread(nullptr, 0, MediaProc, nullptr, 0, &g_mediaTid);
}
static void MediaCmd(int c, LPARAM v = 0) { g_mediaCmdTick = GetTickCount(); if (g_mediaTid) PostThreadMessageW(g_mediaTid, MC_CMD, c, v); }
static void MediaRefresh() { if (g_mediaTid) PostThreadMessageW(g_mediaTid, MC_REFRESH, 0, 0); }
static MSess* MediaCur() { return g_ms.cur >= 0 && g_ms.cur < (int)g_ms.s.size() ? &g_ms.s[g_ms.cur] : nullptr; }
static INT64 MediaPos(const MSess& m) {   // where the song is now: the last reported position plus the time since, while it plays
    INT64 p = m.pos;
    if (m.status == 4 && m.updated > 0) { FILETIME ft; GetSystemTimeAsFileTime(&ft); INT64 now = ((INT64)ft.dwHighDateTime << 32) | ft.dwLowDateTime; p += std::max<INT64>(0, now - m.updated); }
    return m.end > 0 ? std::min(p, m.end) : p;
}
static void RgbToHsl(float r, float g, float b, float& h, float& s, float& l) {
    float mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b)), d = mx - mn;
    l = (mx + mn) / 2; s = d < 1e-4f ? 0 : d / (1 - fabsf(2 * l - 1)); h = 0;
    if (d >= 1e-4f) { if (mx == r) h = 60 * fmodf((g - b) / d, 6); else if (mx == g) h = 60 * ((b - r) / d + 2); else h = 60 * ((r - g) / d + 4); if (h < 0) h += 360; }
}
static void HueRot(float r, float g, float b, float deg, float& orr, float& og, float& ob);
static void CoverColours() {   // the cover's colours: an accent for buttons and the bar, and two tints for the glow
    g_coverHas = false;
    if (!g_cover) return;
    BitmapData bd; Rect rc(0, 0, (INT)g_cover->GetWidth(), (INT)g_cover->GetHeight());
    if (g_cover->LockBits(&rc, ImageLockModeRead, PixelFormat32bppARGB, &bd) != Ok) return;
    double acc[3][4] = {};   // whole, left half, right half: weighted r g b and weight
    double hb[24][5] = {};   // by hue (15° each): weighted r g b, weight, and saturation
    double npx = 0, colourful = 0;   // how much real colour the cover has
    std::vector<std::array<float, 3>> smp; smp.reserve(8192);   // the pixels, for finding the cover's main shades
    const int stp = std::max(2, (int)std::sqrt((double)rc.Width * rc.Height / 6000.0));
    for (int y = 0; y < rc.Height; y += stp) {
        const BYTE* row = (const BYTE*)bd.Scan0 + y * bd.Stride;
        for (int x = 0; x < rc.Width; x += stp) smp.push_back({row[x * 4 + 2] / 255.f, row[x * 4 + 1] / 255.f, row[x * 4] / 255.f});
    }
    for (int y = 0; y < rc.Height; y += 2) {
        const BYTE* row = (const BYTE*)bd.Scan0 + y * bd.Stride;
        for (int x = 0; x < rc.Width; x += 2) {
            float b = row[x * 4] / 255.f, g = row[x * 4 + 1] / 255.f, r = row[x * 4 + 2] / 255.f, h, s, l;
            RgbToHsl(r, g, b, h, s, l);
            float w = 0.05f + s * (1 - fabsf(2 * l - 1));   // colourful pixels count more than grey, black or white
            npx += 1; if (std::max(r, std::max(g, b)) - std::min(r, std::min(g, b)) > 0.06f && l > 0.08f && l < 0.95f) colourful += 1;   // coloured: clearly away from grey (a soft sage green counts; a grey photo's slight tint doesn't)
            for (int k : {0, x < rc.Width / 2 ? 1 : 2}) { acc[k][0] += r * w; acc[k][1] += g * w; acc[k][2] += b * w; acc[k][3] += w; }
            if (s > 0.35f && l > 0.15f && l < 0.88f) { int hi = std::min(23, (int)(h / 15.f)); float wv = s * s * s * (1 - fabsf(2 * l - 1)); hb[hi][0] += r * wv; hb[hi][1] += g * wv; hb[hi][2] += b * wv; hb[hi][3] += wv; }
        }
    }
    g_cover->UnlockBits(&bd);
    auto pick = [&](int k, float lMin, float lMax, float sMin) {
        float r = (float)(acc[k][0] / acc[k][3]), g = (float)(acc[k][1] / acc[k][3]), b = (float)(acc[k][2] / acc[k][3]), h, s, l;
        RgbToHsl(r, g, b, h, s, l);
        return Hsl(h, std::max(s, sMin), std::max(lMin, std::min(lMax, l)));
    };
    g_coverAcc = T.dark ? pick(0, 0.52f, 0.66f, 0.45f) : pick(0, 0.38f, 0.48f, 0.45f);
    g_coverC1 = pick(1, 0.35f, 0.6f, 0.3f); g_coverC2 = pick(2, 0.35f, 0.6f, 0.3f);
    g_coverHas = true;
    if (npx > 0 && colourful / npx < 0.04) {   // a black-and-white cover (under 4% coloured pixels): silver and greys, never a colour it doesn't have
        g_coverAcc = T.dark ? Color(255, 150, 152, 158) : Color(255, 96, 98, 104);
        g_coverC1 = Color(255, 170, 172, 178); g_coverC2 = Color(255, 120, 122, 128);
        static const float mono[4] = {0.86f, 0.62f, 0.76f, 0.5f};
        for (int k = 0; k < 4; k++) { g_pal[k][0] = mono[k]; g_pal[k][1] = mono[k]; g_pal[k][2] = mono[k] * 1.03f; }
        g_palHas = true;
        return;
    }
    {   // the palette: the cover's main shades as they are (k-means on its pixels), largest first; near-black and near-white left out,
        // dark ones lifted so they show on black, a small boost so they glow. A cover with fewer real shades repeats them, lighter or deeper
        std::vector<std::array<float, 3>> px2; px2.reserve(smp.size());
        for (auto& c : smp) { float mx = std::max(c[0], std::max(c[1], c[2])), mn = std::min(c[0], std::min(c[1], c[2])); if (mx > 0.16f && mn < 0.94f) px2.push_back(c); }
        const int K = 6; std::array<float, 3> cen[K]; int nK = 0; double share[K] = {};
        if (!px2.empty()) {
            cen[nK++] = px2[px2.size() / 2];   // start: spread out (each next one the pixel farthest from those chosen)
            while (nK < K) {
                size_t best = 0; float bd2 = -1;
                for (size_t q = 0; q < px2.size(); q += 3) { float dm = 9; for (int c2 = 0; c2 < nK; c2++) { float d = 0; for (int z = 0; z < 3; z++) d += (px2[q][z] - cen[c2][z]) * (px2[q][z] - cen[c2][z]); dm = std::min(dm, d); } if (dm > bd2) { bd2 = dm; best = q; } }
                if (bd2 < 0.004f) break; cen[nK++] = px2[best];
            }
            std::vector<int> as(px2.size(), 0);
            for (int it = 0; it < 10; it++) {
                double sum[K][4] = {};
                for (size_t q = 0; q < px2.size(); q++) {
                    int bi = 0; float bdd = 9; for (int c2 = 0; c2 < nK; c2++) { float d = 0; for (int z = 0; z < 3; z++) d += (px2[q][z] - cen[c2][z]) * (px2[q][z] - cen[c2][z]); if (d < bdd) { bdd = d; bi = c2; } }
                    as[q] = bi; for (int z = 0; z < 3; z++) sum[bi][z] += px2[q][z]; sum[bi][3] += 1;
                }
                for (int c2 = 0; c2 < nK; c2++) { if (sum[c2][3] > 0) for (int z = 0; z < 3; z++) cen[c2][z] = (float)(sum[c2][z] / sum[c2][3]); share[c2] = sum[c2][3] / px2.size(); }
            }
        }
        for (bool merged = true; merged;) {   // one shade split in two (a big background often is): back into one, so its size counts whole
            merged = false;
            for (int a2 = 0; a2 < nK && !merged; a2++) for (int b2 = a2 + 1; b2 < nK && !merged; b2++) {
                float d = 0; for (int z = 0; z < 3; z++) d += (cen[a2][z] - cen[b2][z]) * (cen[a2][z] - cen[b2][z]);
                if (d >= 0.012f) continue;
                double t2 = share[a2] + share[b2]; if (t2 <= 0) t2 = 1;
                for (int z = 0; z < 3; z++) cen[a2][z] = (float)((cen[a2][z] * share[a2] + cen[b2][z] * share[b2]) / t2);
                share[a2] += share[b2];
                for (int z2 = b2; z2 + 1 < nK; z2++) { cen[z2] = cen[z2 + 1]; share[z2] = share[z2 + 1]; }
                nK--; merged = true;
            }
        }
        int ord[K]; for (int c2 = 0; c2 < K; c2++) ord[c2] = c2;
        auto weight = [&](int c2) { float h, s3, l; RgbToHsl(cen[c2][0], cen[c2][1], cen[c2][2], h, s3, l); return share[c2] * (0.35f + s3); };   // big shades first; a colourful one counts a little more than a grey of the same size
        std::sort(ord, ord + nK, [&](int a2, int b2) { return weight(a2) > weight(b2); });
        int n = 0;
        for (int q = 0; q < nK && n < 4; q++) {
            int c2 = ord[q]; if (share[c2] < 0.05) continue;   // a speck isn't one of the cover's colours
            float h, s3, l; RgbToHsl(cen[c2][0], cen[c2][1], cen[c2][2], h, s3, l);
            Color c = Hsl(h, std::min(1.f, s3 * 1.25f + 0.15f), std::max(0.4f, std::min(0.72f, l)));   // as it is, stronger (a muted cover's colour still shows as that colour); dark lifted to show on black
            g_pal[n][0] = c.GetR() / 255.f; g_pal[n][1] = c.GetG() / 255.f; g_pal[n][2] = c.GetB() / 255.f; n++;
        }
        if (n == 0) { g_pal[0][0] = g_coverAcc.GetR() / 255.f; g_pal[0][1] = g_coverAcc.GetG() / 255.f; g_pal[0][2] = g_coverAcc.GetB() / 255.f; n = 1; }
        for (int q = n; q < 4; q++) {   // fewer than four: the cover's own shades again, a little lighter or deeper
            const float* src = g_pal[q % n]; float f = (q / n) % 2 ? 0.78f : 1.f, lift = (q / n) % 2 ? 0.f : 0.18f;
            for (int c3 = 0; c3 < 3; c3++) g_pal[q][c3] = std::min(1.f, src[c3] * f + (1 - src[c3] * f) * lift);
        }
        g_palHas = true;
        {   // the buttons and the bar: the most colourful of the cover's main shades, clear and strong
            int bi = 0; float bs = -1; for (int q = 0; q < std::min(n, 4); q++) { float h, s3, l; RgbToHsl(g_pal[q][0], g_pal[q][1], g_pal[q][2], h, s3, l); if (s3 > bs) { bs = s3; bi = q; } }
            float h, s3, l; RgbToHsl(g_pal[bi][0], g_pal[bi][1], g_pal[bi][2], h, s3, l);
            g_coverAcc = T.dark ? Hsl(h, std::max(s3, 0.6f), 0.56f) : Hsl(h, std::max(s3, 0.6f), 0.44f);
        }
    }
}

// ---------------------------------------------------------------- flyouts: media, Up next, lock keys (Settings › Flyouts)
// Small windows that appear by themselves near the edge of a screen, never take focus, and stay hidden while
// something runs full screen. Same surface as the panel (Solid or Glass); buttons take the cover's colour.
enum { POP_MEDIA, POP_NEXT, POP_LOCK, POP_DEV, POP_LVL };   // POP_DEV: a speaker card (the speaker changed without the panel); POP_LVL: the volume or brightness card
extern const char* g_crumb;
static void PopBarFill(Graphics& gg, RectF tr, float f, Color pc);
static void DrawLevelCard(Graphics& g, float W, float H);
static void DrawSmallCard(Graphics& g, int kind, float W, float H, Color bg);
static DWORD g_popVolT0 = 0;   // the media flyout was opened by a volume change just now: it shows the volume too
static HWND g_pop = nullptr;
static int g_popKind = -1, g_popW = 0, g_popH = 0, g_popDir = 0;   // g_popDir 1 arriving, -1 leaving, 0 resting
static DWORD g_popT0 = 0, g_popHideAt = 0;
static int g_popLift = 0; static bool g_popBottom = false; static RECT g_popWa{};   // Windows' own volume bar is up: the flyout rises above it for this appearance only
static POINT g_popAt;                    // where it rests
static float PopMediaLift() {   // the media flyout (and Up next) rest this much higher, always, where they sit when a level card is under them: nothing moves when the card comes or goes
    return g_popKind == POP_MEDIA || g_popKind == POP_NEXT ? g_popBottom ? S(48) + S(8) - S(24) : -(S(48) + S(8)) : 0.f;   // the card at the bottom sits half its height lower, so the flyout above it comes down by as much
}
static int g_popSlide = 0;               // pixels it travels while arriving / leaving (signed)
static bool g_popShown = false, g_popHover = false, g_popList = false, g_popLv = false, g_popChipCycles = false;
static int g_popHot = -1, g_popDrag = -1; static float g_popSeek = 0;   // g_popDrag 7: dragging the progress bar
static int g_popLockKey = 0; static bool g_popLockOn = false; static DWORD g_popLockT0 = 0;
static LONGLONG g_popLockQ0 = 0; static bool g_tbp = false;   // lock animation clock (high resolution) and the 1 ms timer period it asks for
static float QpcSince(LONGLONG q0) { LARGE_INTEGER f, n; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&n); return (float)((double)(n.QuadPart - q0) / (double)f.QuadPart); }
static bool g_insertOn = false;          // Insert / overwrite: no light for it, so Knob keeps count
static std::wstring g_popDevName; static int g_popDevIcon = 0, g_popDevBatt = -1; static bool g_popDevWarn = false;   // the speaker card: what it shows (warn: the low-battery card)
static bool g_lvlSwap = false;   // the next show is volume <-> brightness on a card that's up
static float g_lvlShown = 0;   // the bar as drawn: it glides to g_popLvlPct
static RectF g_lvlBar; static bool g_lvlDrag = false, g_lvlHot = false;   // the bar can be clicked or dragged
static bool g_popLvlBri = false, g_popLvlMute = false; static int g_popLvlPct = 0; static std::wstring g_popLvlName;   // the level card: brightness or volume, the level, muted; which screen (only when there are several)
static Canvas g_cvPop;
static Gdiplus::Bitmap* g_glowFull = nullptr, *g_glowRise = nullptr;   // the cover, very blurred (and faded upwards), built once per cover
static std::vector<std::pair<int, RectF>> g_popHits;
static bool g_popTry = false;            // Settings › Flyouts › Try: shows even when nothing is playing
static MSess g_popNone;                  // what Try shows then
static const wchar_t* LOCK_TXT[5][3] = {{L"Caps Lock", L"Caps Lock is on", L"Caps Lock is off"}, {L"Num Lock", L"Num Lock is on", L"Num Lock is off"},
                                       {L"Scroll Lock", L"Scroll Lock is on", L"Scroll Lock is off"}, {L"Insert", L"Overwrite mode", L"Insert mode"},
                                       {L"Mic", L"Microphone on", L"Microphone off"}};
static int PopDur() { int d = std::max(0, std::min(2000, g_fAnimMs)); return g_popKind == POP_LOCK || g_popKind == POP_DEV || g_popKind == POP_LVL ? std::min(d, 200) : d; }   // a lock-key or speaker card only needs a quick slide
static Color PopAcc() { return g_coverHas ? g_coverAcc : T.accent; }
static void PalAt(float x, float t, float& r, float& g, float& b) {   // x 0..1 across the screen: the cover's colours one after another, blended, drifting slowly
    float P[4][3];
    if ((!g_palParty || g_partyCover) && g_coverHas && g_palHas) memcpy(P, g_pal, sizeof P);   // album cover or rainbow: the Party screen and the flyout each have their own choice
    else { Color a = T.accent; float ar = a.GetR() / 255.f, ag = a.GetG() / 255.f, ab = a.GetB() / 255.f; static const float sh[4] = {-40.f, 0, 40.f, 80.f}; for (int k = 0; k < 4; k++) HueRot(ar, ag, ab, sh[k], P[k][0], P[k][1], P[k][2]); }
    float u = x * 3.f + 0.6f * sinf(t * 0.11f) + 0.6f; u = fmodf(u, 4.f); if (u < 0) u += 4.f;   // the four colours across the width, the order swaying a little
    int i0 = (int)u % 4, i1 = (i0 + 1) % 4; float f = u - floorf(u); f = f * f * (3 - 2 * f);
    r = P[i0][0] + (P[i1][0] - P[i0][0]) * f; g = P[i0][1] + (P[i1][1] - P[i0][1]) * f; b = P[i0][2] + (P[i1][2] - P[i0][2]) * f;
}
static bool PopAnimatedGlow() { return g_popKind == POP_MEDIA && (g_fGlow == 3 || g_fGlow == 4); }   // the backgrounds that move with the music
static void BoxBlur(std::vector<UINT32>& px, int w, int h, int r, int passes) {   // premultiplied ARGB, separable box blur (a few passes look Gaussian)
    if (r < 1 || w < 2 || h < 2) return;
    std::vector<UINT32> tmp(px.size());
    auto pass = [&](const UINT32* src, UINT32* dst, int n, int stride, int count, int lineStride) {
        for (int line = 0; line < count; line++) {
            const UINT32* s = src + line * lineStride; UINT32* d = dst + line * lineStride;
            int acc[4] = {}, div = 2 * r + 1;
            auto add = [&](int i, int sign) { i = std::max(0, std::min(n - 1, i)); UINT32 c = s[i * stride]; for (int k = 0; k < 4; k++) acc[k] += sign * (int)((c >> (k * 8)) & 255); };
            for (int i = -r; i <= r; i++) add(i, 1);
            for (int i = 0; i < n; i++) {
                d[i * stride] = (UINT32)(acc[0] / div) | ((UINT32)(acc[1] / div) << 8) | ((UINT32)(acc[2] / div) << 16) | ((UINT32)(acc[3] / div) << 24);
                add(i + r + 1, 1); add(i - r, -1);
            }
        }
    };
    for (int p = 0; p < passes; p++) { pass(px.data(), tmp.data(), w, 1, h, w); pass(tmp.data(), px.data(), h, w, w, 1); }
}
static Gdiplus::Bitmap* BitmapFrom(const std::vector<UINT32>& px, int w, int h) {
    Gdiplus::Bitmap* b = new Gdiplus::Bitmap(w, h, PixelFormat32bppPARGB);
    BitmapData bd; Rect rc(0, 0, w, h);
    if (b->LockBits(&rc, ImageLockModeWrite, PixelFormat32bppPARGB, &bd) == Ok) {
        for (int y = 0; y < h; y++) memcpy((BYTE*)bd.Scan0 + y * bd.Stride, px.data() + y * w, w * 4);
        b->UnlockBits(&bd);
    }
    return b;
}
// Up next coming again for the next song while it's still up: its faint cover background crossfades from the old song's to the new one's.
static bool g_glowIsCover = false;   // the glow was built from a real cover (not the placeholder)
static Gdiplus::Bitmap* g_nextBgOld = nullptr; static bool g_nextBgOldHad = false; static DWORD g_nextBgT0 = 0;
static const int NEXT_BG_MS = 220;
static bool NextBgFading() { return g_nextBgT0 && (int)(GetTickCount() - g_nextBgT0) < NEXT_BG_MS; }
static void BuildGlows() {   // cover -> 8 px -> 64 px, blurred: a soft wash of its colours (cheap to draw at any size)
    if (g_popShown && g_popDir != -1 && g_popKind == POP_NEXT) {   // keep what's on screen now as the crossfade's start
        // skipping fast, the last crossfade may be only part-way: the start is then that mix of the two, so it never jumps
        float k = NextBgFading() ? (GetTickCount() - g_nextBgT0) / (float)NEXT_BG_MS : 1.f; k = k * k * (3 - 2 * k);
        Gdiplus::Bitmap* cur = g_glowIsCover ? g_glowFull : nullptr;
        Gdiplus::Bitmap* start = nullptr;
        if (k < 1 && g_nextBgOld && g_nextBgOldHad && cur && cur->GetWidth() == g_nextBgOld->GetWidth() && cur->GetHeight() == g_nextBgOld->GetHeight()) {
            UINT w = cur->GetWidth(), h = cur->GetHeight(); start = new Gdiplus::Bitmap(w, h, PixelFormat32bppPARGB);
            Rect rc(0, 0, (INT)w, (INT)h); BitmapData a, b, o;
            if (g_nextBgOld->LockBits(&rc, ImageLockModeRead, PixelFormat32bppPARGB, &a) == Ok) {
                if (cur->LockBits(&rc, ImageLockModeRead, PixelFormat32bppPARGB, &b) == Ok) {
                    if (start->LockBits(&rc, ImageLockModeWrite, PixelFormat32bppPARGB, &o) == Ok) {
                        for (UINT y = 0; y < h; y++) {
                            BYTE* pa = (BYTE*)a.Scan0 + y * a.Stride; BYTE* pb = (BYTE*)b.Scan0 + y * b.Stride; BYTE* po = (BYTE*)o.Scan0 + y * o.Stride;
                            for (UINT x = 0; x < w * 4; x++) po[x] = (BYTE)lroundf(pa[x] * (1 - k) + pb[x] * k);
                        }
                        start->UnlockBits(&o);
                    }
                    cur->UnlockBits(&b);
                }
                g_nextBgOld->UnlockBits(&a);
            }
        }
        if (start) { delete g_nextBgOld; g_nextBgOld = start; g_nextBgOldHad = true; }
        else if (k < 0.5f && g_nextBgOld) { /* mostly still the older one: keep it */ }
        else { delete g_nextBgOld; g_nextBgOld = g_glowFull; g_glowFull = nullptr; g_nextBgOldHad = g_glowIsCover; }
        g_nextBgT0 = GetTickCount();
    }
    delete g_glowFull; delete g_glowRise; g_glowFull = g_glowRise = nullptr;
    const int W = 64, H = 64;
    std::vector<UINT32> px(W * H);
    {
        Gdiplus::Bitmap small(8, 8, PixelFormat32bppPARGB);
        { Graphics g(&small); g.SetInterpolationMode(InterpolationModeHighQualityBilinear);
          if (g_cover) g.DrawImage(g_cover, Rect(0, 0, 8, 8));
          else { Color a = PopAcc(); LinearGradientBrush lb(PointF(0, 0), PointF(8, 8), a, Color(255, a.GetB(), a.GetR(), a.GetG())); g.FillRectangle(&lb, 0, 0, 8, 8); } }
        Gdiplus::Bitmap big(W, H, PixelFormat32bppPARGB);
        { Graphics g(&big); g.SetInterpolationMode(InterpolationModeBilinear); g.SetPixelOffsetMode(PixelOffsetModeHalf);
          ImageAttributes ia; ia.SetWrapMode(WrapModeTileFlipXY); g.DrawImage(&small, Rect(0, 0, W, H), 0, 0, 8, 8, UnitPixel, &ia); }
        BitmapData bd; Rect rc(0, 0, W, H);
        if (big.LockBits(&rc, ImageLockModeRead, PixelFormat32bppPARGB, &bd) == Ok) { for (int y = 0; y < H; y++) memcpy(px.data() + y * W, (BYTE*)bd.Scan0 + y * bd.Stride, W * 4); big.UnlockBits(&bd); }
    }
    BoxBlur(px, W, H, 4, 2);
    for (auto& c : px) {   // a little more colour, like the design's saturate()
        int b = c & 255, g = (c >> 8) & 255, r = (c >> 16) & 255, l = (r * 3 + g * 6 + b) / 10;
        auto k = [&](int v) { return std::max(0, std::min(255, l + (v - l) * 13 / 10)); };
        c = 0xFF000000u | (k(r) << 16) | (k(g) << 8) | k(b);
    }
    g_glowFull = BitmapFrom(px, W, H);
    for (int y = 0; y < H; y++) {   // rising: strong at the bottom, gone by 85% of the way up
        float up = 1 - y / (float)(H - 1), m = up <= .2f ? 1.f : up >= .85f ? 0.f : 1 - (up - .2f) / .65f;
        for (int x = 0; x < W; x++) { UINT32 c = px[y * W + x]; UINT32 o = 0; for (int k = 0; k < 4; k++) o |= (UINT32)(((c >> (k * 8)) & 255) * m) << (k * 8); px[y * W + x] = o; }
    }
    g_glowRise = BitmapFrom(px, W, H);
    g_glowIsCover = g_coverHas;
}
static void DrawFaded(Graphics& g, Gdiplus::Bitmap* b, RectF r, float alpha) {
    if (!b || alpha <= 0) return;
    ColorMatrix cm = {{{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 1, 0, 0}, {0, 0, 0, alpha, 0}, {0, 0, 0, 0, 1}}};
    ImageAttributes ia; ia.SetColorMatrix(&cm); ia.SetWrapMode(WrapModeTileFlipXY);
    g.SetInterpolationMode(InterpolationModeBilinear);
    float bw = (float)b->GetWidth(), bh = (float)b->GetHeight();
    g.DrawImage(b, r, 0, 0, bw, bh, UnitPixel, &ia);   // the whole picture into its whole rectangle (the canvas clips what is outside); drawing only the part inside left a hard strip along the edges
}
static std::wstring Mmss(INT64 t100ns) { int s = (int)(t100ns / 10000000); wchar_t b[16]; swprintf(b, 16, L"%d:%02d", s / 60, s % 60); return b; }
static std::map<std::wstring, Gdiplus::Bitmap*> g_mediaIcons;   // the player's own icon by app id (null: it has none we can find)
static Gdiplus::Bitmap* MediaIcon(const std::wstring& aumid) {
    if (aumid.empty()) return nullptr;
    auto it = g_mediaIcons.find(aumid); if (it != g_mediaIcons.end()) return it->second;
    Gdiplus::Bitmap* out = nullptr;
    IShellItemImageFactory* fac = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName((L"shell:AppsFolder\\" + aumid).c_str(), nullptr, IID_PPV_ARGS(&fac))) && fac) {
        HBITMAP hb = nullptr;
        if (SUCCEEDED(fac->GetImage(SIZE{64, 64}, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hb)) && hb) {
            DIBSECTION ds = {};
            if (GetObject(hb, sizeof(ds), &ds) >= (int)sizeof(BITMAP) && ds.dsBm.bmBitsPixel == 32 && ds.dsBm.bmBits && ds.dsBm.bmWidth > 0 && ds.dsBm.bmWidth <= 1024 && ds.dsBm.bmHeight > 0 && ds.dsBm.bmHeight <= 1024) {
                int w = ds.dsBm.bmWidth, h = ds.dsBm.bmHeight, st = ds.dsBm.bmWidthBytes; const BYTE* bits = (const BYTE*)ds.dsBm.bmBits;
                bool bottomUp = ds.dsBmih.biHeight > 0;
                std::vector<UINT32> px((size_t)w * h);   // copied row by row: no borrowed memory, no odd strides
                for (int y = 0; y < h; y++) memcpy(px.data() + (size_t)y * w, bits + (size_t)(bottomUp ? h - 1 - y : y) * st, (size_t)w * 4);
                out = BitmapFrom(px, w, h);
                if (out && out->GetLastStatus() != Ok) { delete out; out = nullptr; }
            }
            DeleteObject(hb);
        }
        fac->Release();
    }
    g_mediaIcons[aumid] = out;
    return out;
}
static void HueRot(float r, float g, float b, float deg, float& orr, float& og, float& ob);
static void PopGlow(Graphics& g, float W, float H, float a = 1, float barsA = 1) {   // the cover glow behind the media flyout; a scales it (the island's pill shows less)
    bool lt = !T.dark;
    switch (g_fGlow) {
    case 1: DrawFaded(g, g_glowRise, RectF(-0.2f * W, 0.3f * H, 1.4f * W, 1.1f * H), (lt ? .5f : .62f) * a); break;   // rising glow
    case 2: DrawFaded(g, g_glowFull, RectF(-0.15f * W, -0.3f * H, 1.3f * W, 1.6f * H), (lt ? .38f : .45f) * a); break;   // blurred cover
    case 3: case 4: {   // Pulse with the music (once called Sharp wave): one solid smooth shape with a crisp top edge (sharp like the bars were, but not bars), the cover's colours across it,
        // its ends and its base blending into the flyout; a second, paler wave behind it
        DrawFaded(g, g_glowFull, RectF(-0.2f * W, -0.2f * H, 1.4f * W, 1.4f * H), .065f * a);
        { SolidBrush veil(Color((BYTE)((lt ? 5 : 20) * a), 0, 0, 0)); g.FillRectangle(&veil, RectF(0, 0, W, H)); }   // the flyout a touch darker behind the wave, so the wave stands out
        if (barsA <= 0.01f) break;
        const int n = 22; static float sm[n + 1] = {}, back[n + 1] = {}; static DWORD last = 0;
        DWORD now = GetTickCount(); float dt = last ? std::min(0.1f, (now - last) / 1000.f) : 1 / 30.f; last = now;
        const float up = 1 - expf(-dt / 0.035f), down = 1 - expf(-dt / 0.18f), bu = 1 - expf(-dt / 0.2f), bd2 = 1 - expf(-dt / 0.6f);
        for (int k = 0; k <= n; k++) {
            float v = 0.5f * (LvBar(std::min(n - 1, k), n) + LvBar(std::max(0, k - 1), n));
            v = std::min(1.f, powf(v, 0.6f) * 1.15f);
            sm[k] += (v - sm[k]) * (v > sm[k] ? up : down);
            back[k] += (sm[k] - back[k]) * (sm[k] > back[k] ? bu : bd2);
        }
        auto shape = [&](const float* hgt, float scale, GraphicsPath& gp) {
            PointF P[n + 1]; for (int k = 0; k <= n; k++) P[k] = PointF(k * (W / n), H - (S(3) + hgt[k] * H * scale));
            gp.AddLine(PointF(0, H + 2), P[0]); gp.AddCurve(P, n + 1, 0.5f); gp.AddLine(P[n], PointF(W, H + 2)); gp.CloseFigure();
        };
        auto palC = [&](float x, BYTE al) {   // the cover's colours, pushed further from grey and up to full strength: punchier
            float r, g2, b; PalAt(x, now / 1000.f, r, g2, b);
            float m = (r + g2 + b) / 3; r = m + (r - m) * 1.7f; g2 = m + (g2 - m) * 1.7f; b = m + (b - m) * 1.7f;
            r = std::max(0.f, r); g2 = std::max(0.f, g2); b = std::max(0.f, b); float mx = std::max(0.05f, std::max(r, std::max(g2, b)));
            return Color(al, (BYTE)std::min(255.f, r / mx * 255), (BYTE)std::min(255.f, g2 / mx * 255), (BYTE)std::min(255.f, b / mx * 255));
        };
        const float k0 = (lt ? .75f : 1.f) * barsA;
        // quieter: drawn at half size, softened a little and scaled back up (a soft edge, not a hard one), and dimmer: activity on a plain
        // background, noticeable but in the background
        const int lw2 = std::max(8, (int)(W / 2)), lh2 = std::max(8, (int)(H / 2));
        Gdiplus::Bitmap lo(lw2, lh2, PixelFormat32bppPARGB);
        {
            Graphics lg(&lo); lg.Clear(Color(0, 0, 0, 0)); lg.SetSmoothingMode(SmoothingModeAntiAlias); lg.ScaleTransform(lw2 / W, lh2 / H);
            Graphics* keep = &g; (void)keep;
            auto fillOn = [&](Graphics& gg, GraphicsPath& gp, float alpha) {
                LinearGradientBrush lb(PointF(0, 0), PointF(W, 0), Color(0, 0, 0, 0), Color(0, 0, 0, 0));
                Color cs[7]; REAL pos[7] = {0.f, .1f, .3f, .5f, .7f, .9f, 1.f};
                for (int q = 0; q < 7; q++) cs[q] = palC(pos[q], (BYTE)(255 * alpha * (q == 0 || q == 6 ? 0.f : 1.f)));
                lb.SetInterpolationColors(cs, pos, 7); gg.FillPath(&lb, &gp);
            };
            { GraphicsPath gb; shape(back, 0.86f, gb); fillOn(lg, gb, .1f * k0); }   // the paler wave behind
            { GraphicsPath gf; shape(sm, 0.72f, gf); fillOn(lg, gf, .22f * k0); }       // the wave
        }
        {   // softened
            BitmapData bd; Rect lr(0, 0, lw2, lh2);
            if (lo.LockBits(&lr, ImageLockModeRead | ImageLockModeWrite, PixelFormat32bppPARGB, &bd) == Ok) {
                std::vector<UINT32> px((size_t)lw2 * lh2);
                for (int y = 0; y < lh2; y++) memcpy(&px[(size_t)y * lw2], (BYTE*)bd.Scan0 + y * bd.Stride, lw2 * 4);
                BoxBlur(px, lw2, lh2, 2, 2);
                for (int y = 0; y < lh2; y++) memcpy((BYTE*)bd.Scan0 + y * bd.Stride, &px[(size_t)y * lw2], lw2 * 4);
                lo.UnlockBits(&bd);
            }
        }
        g.SetInterpolationMode(InterpolationModeHighQualityBilinear);
        g.DrawImage(&lo, RectF(0, 0, W, H), 0, 0, (REAL)lw2, (REAL)lh2, UnitPixel);
        {   // its base blends into the flyout: a soft darkening along the bottom so it doesn't end in a hard line there either
            Color sf = T.dark ? Color(255, 24, 24, 26) : Color(255, 245, 245, 247);
            LinearGradientBrush fb(PointF(0, H - S(14)), PointF(0, H + 1), Color(0, sf.GetR(), sf.GetG(), sf.GetB()), Color((BYTE)(110 * k0), sf.GetR(), sf.GetG(), sf.GetB()));
            g.FillRectangle(&fb, RectF(0, H - S(14), W, S(15)));
        }
        break;
    }
    }
}
static Gdiplus::Bitmap* BallShade(int dpx) {   // a ball's light: bright at the top left, gently a little darker toward the bottom right, with no shape of its own.
    // Made once per button size (a few thousand pixels) and reused, so drawing a ball costs one picture
    static std::map<int, Gdiplus::Bitmap*> cache;
    auto it = cache.find(dpx); if (it != cache.end()) return it->second;
    Gdiplus::Bitmap* b = new Gdiplus::Bitmap(dpx, dpx, PixelFormat32bppPARGB);
    BitmapData bd; Rect lr(0, 0, dpx, dpx);
    if (b->LockBits(&lr, ImageLockModeWrite, PixelFormat32bppPARGB, &bd) == Ok) {
        const float R = dpx / 2.f;
        for (int y = 0; y < dpx; y++) {
            UINT32* row = (UINT32*)((BYTE*)bd.Scan0 + y * bd.Stride);
            for (int x = 0; x < dpx; x++) {
                float px = x + 0.5f, py = y + 0.5f;
                float cov = std::max(0.f, std::min(1.f, R - hypotf(px - R, py - R) + 0.5f));   // inside the ball (soft at its edge)
                float t = ((px - R) + (py - R)) / (2.f * R * 0.7071f);   // across the ball from its top left (-1) to its bottom right (+1)
                float u = std::max(0.f, std::min(1.f, (t + 0.2f) / 1.2f)); u = u * u * (3 - 2 * u);   // clear over the top-left half, then easing darker: no edge anywhere
                float a = u * 34.f * cov;
                row[x] = (UINT32)((BYTE)a) << 24;   // black, see-through: premultiplied, so just the alpha
            }
        }
        b->UnlockBits(&bd);
    }
    cache[dpx] = b; return b;
}
static void DrawBall(Graphics& g, const RectF& r, const Color& c) {   // a round button lit from the top left: its shadow falls to the lower right, and the
    // ball itself is shaded inside its lower-right edge (where the light doesn't reach); the top and the left stay clean, no highlight
    const float d = r.Width, dx = d * 0.035f, dy = d * 0.05f, spread = d * 0.05f;   // in proportion to the button: a small one (Up next) gets a small shadow
    for (int k = 0; k < 5; k++) {   // the shadow on the ground: soft, a little down and to the right
        float gr = spread * (1.f - k / 5.f); SolidBrush sb(Color(13, 0, 0, 0));
        g.FillEllipse(&sb, RectF(r.X + dx - gr, r.Y + dy - gr, r.Width + 2 * gr, r.Height + 2 * gr));
    }
    SolidBrush fb(c); g.FillEllipse(&fb, r);
    if (Gdiplus::Bitmap* sh = BallShade(std::max(4, (int)lroundf(d)))) g.DrawImage(sh, r);
}
static void PopIconBtn(Graphics& g, int id, RectF r, const char* icon, Color c, bool enabled, float size = 15) {
    if (enabled) g_popHits.push_back({id, r});
    if (enabled && g_popHot == id) FillRound(g, T.subtle2, r, S(6));
    Icon(g, icon, S(size), enabled ? c : WithAlpha(c, 77), r.X + r.Width / 2, r.Y + r.Height / 2);
}
struct PopCacheKey { int gen, glow, w, h, rad; bool lt; DWORD acc; };
static Gdiplus::Bitmap* g_popGlowBmp = nullptr, *g_popCoverBmp = nullptr, *g_popDiscBmp = nullptr, *g_popMqBmp = nullptr; static PopCacheKey g_popGlowK = {}, g_popCoverK = {};
static int g_popDiscK = 0; static std::wstring g_popMqK;
static void PopCacheFree() { delete g_popGlowBmp; g_popGlowBmp = nullptr; delete g_popCoverBmp; g_popCoverBmp = nullptr; delete g_popDiscBmp; g_popDiscBmp = nullptr; g_popDiscK = 0; delete g_popMqBmp; g_popMqBmp = nullptr; g_popMqK.clear(); }
// Media flyout layouts (Settings › Flyouts › Layout), the design's E, B, J2, G, F and C
enum { FL_STANDARD, FL_BIG, FL_ISLAND, FL_VINYL, FL_POSTER, FL_SLIM };
static const float POP_RAD = 14, POP_COVER_RAD = 6;   // one corner for every flyout and one for every cover; the island's pill is a true capsule
// The island: a pill that opens into the standard flyout while the mouse is on it. Only its size and the cover change shape, on one curve;
// the pill's words and the opened player are two layers that cross-fade, already in place, so nothing reflows while it moves.
static float g_isK = 0; static DWORD g_isLast = 0;   // 0 the pill, 1 opened
static float PopPillH() { return S(52); }   // the island's pill (the Up next flyout is a little taller, 56)
static float g_popClock = 0; static DWORD g_popClockLast = 0;   // seconds that only run while the song plays: the title's glide, the edge's breathing, the record's turn
static bool PopIsland() { return g_popKind == POP_MEDIA && g_fLayout == FL_ISLAND; }
static float PopIslandTarget() { return (g_popHover || g_popList || g_popDrag >= 0) ? 1.f : 0.f; }
static bool PopIslandMoving() { return PopIsland() && g_popShown && fabsf(PopIslandTarget() - g_isK) > 0.001f; }
static void PopIslandStep() {
    DWORD now = GetTickCount(); float dt = (g_isLast && now - g_isLast < 100) ? (now - g_isLast) / 1000.f : 0.016f; g_isLast = now;
    float tgt = PopIslandTarget();
    if (g_fAnimMs <= 0) { g_isK = tgt; return; }
    float tau = 0.075f * std::max(0.3f, std::min(3.f, g_fAnimMs / 300.f));   // follows Settings › Animation
    g_isK += (tgt - g_isK) * (1 - expf(-dt / tau));   // eases out, and turning round half way never jumps
    if (fabsf(tgt - g_isK) < 0.002f) g_isK = tgt;
}
static bool PopLive() {   // something on the flyout moves by itself
    if (PopAnimatedGlow()) return true;
    MSess* m = MediaCur(); bool playing = m && m->status == 4;
    return g_popKind == POP_MEDIA && playing && (g_fLayout == FL_VINYL || (g_fLayout == FL_ISLAND && g_isK < 1));
}
static RectF PopBox(float& rad) {   // the flyout's shape inside its window: the whole window, or the island's pill growing from its resting spot
    float W = (float)g_popW, H = (float)g_popH;
    rad = S(POP_RAD);
    if (g_fPill && (g_popKind == POP_LOCK || g_popKind == POP_DEV || g_popKind == POP_LVL)) rad = H / 2;   // a small flyout as a pill: a true capsule
    if (!PopIsland()) return RectF(0, 0, W, H);
    float ph = PopPillH(), k = g_isK, w = W, h = ph + (H - ph) * k;   // the pill is as long as the Up next flyout, and a little lower
    rad = ph / 2 + (S(POP_RAD) - ph / 2) * k;   // a true capsule
    float x = (g_fPos == 1 || g_fPos == 4) ? 0 : (g_fPos == 2 || g_fPos == 5) ? W - w : (W - w) / 2;   // grows away from the edge it sits at
    float y = g_fPos >= 3 ? 0 : H - h;
    return RectF(x, y, w, h);
}
static void PopShapeMask(BYTE* bits, int w, int h, RectF box, float rad) {   // everything outside the rounded shape goes, its edge antialiased
    static std::vector<BYTE> mask; static int mw = 0, mh = 0; static RectF mb; static float mr = -1;
    if (mw != w || mh != h || mr != rad || !mb.Equals(box)) {
        mw = w; mh = h; mb = box; mr = rad; mask.assign((size_t)w * h, 0);
        Gdiplus::Bitmap mbmp(w, h, PixelFormat32bppPARGB);
        { Graphics mg(&mbmp); mg.SetSmoothingMode(SmoothingModeAntiAlias); mg.SetPixelOffsetMode(PixelOffsetModeHalf);
          GraphicsPath p; AddRound(p, box, rad); SolidBrush wb(Color(255, 255, 255, 255)); mg.FillPath(&wb, &p); }
        BitmapData bd; Rect rc(0, 0, w, h);
        if (mbmp.LockBits(&rc, ImageLockModeRead, PixelFormat32bppPARGB, &bd) == Ok) {
            for (int y = 0; y < h; y++) { const UINT32* row = (const UINT32*)((BYTE*)bd.Scan0 + y * bd.Stride); for (int x = 0; x < w; x++) mask[(size_t)y * w + x] = (BYTE)(row[x] >> 24); }
            mbmp.UnlockBits(&bd);
        }
    }
    UINT32* px = (UINT32*)bits;
    for (size_t i = 0; i < mask.size(); i++) {
        BYTE a = mask[i]; if (a == 255) continue;
        if (!a) { px[i] = 0; continue; }
        UINT32 c = px[i], o = 0; for (int k = 0; k < 4; k++) o |= ((((c >> (k * 8)) & 255) * a + 127) / 255) << (k * 8);
        px[i] = o;
    }
}
static RECT g_popRgnK = {}; static int g_popRgnR = -1;
static void PopSetRgn(RectF box, float rad) {   // the whole window is cropped to the flyout's shape (nothing outside it can show or take a click)
    if (!g_pop) return;
    const int in = 0;
    RECT k = {(LONG)lroundf(box.X) + in, (LONG)lroundf(box.Y) + in, (LONG)lroundf(box.X + box.Width) - in, (LONG)lroundf(box.Y + box.Height) - in}; int rr = std::max(2, (int)lroundf(rad * 2) - 2 * in);
    if (memcmp(&k, &g_popRgnK, sizeof k) != 0 || rr != g_popRgnR) { g_popRgnK = k; g_popRgnR = rr; SetWindowRgn(g_pop, CreateRoundRectRgn(k.left, k.top, k.right + 1, k.bottom + 1, rr, rr), FALSE); }
}
// When a flyout that's up changes what it shows (another speaker, a toggle after the speaker card), the old picture fades
// out while the new one fades in, so the words never jump. The old picture stays put on screen while the card resizes.
static Gdiplus::Bitmap* g_popOld = nullptr; static bool g_popXf = false; static int g_popXfMs = 300; static LONGLONG g_popXfQ0 = 0;
static void PopXfEnd() { g_popXf = false; delete g_popOld; g_popOld = nullptr; }
static void PopXfBlend(void* bits, int w, int h, Color bg) {   // the frame just drawn, mixed with the old picture over the same background
    float t = std::min(1.f, QpcSince(g_popXfQ0) * 1000.f / std::max(1, g_popXfMs));
    if (t >= 1 || !g_popOld) { PopXfEnd(); return; }
    auto ss = [](float a, float b, float x) { float u = std::max(0.f, std::min(1.f, (x - a) / (b - a))); return u * u * (3 - 2 * u); };
    float oldA = 1 - ss(0.f, 0.6f, t), newA = ss(0.3f, 1.f, t);   // the old fades out first, the new fades in a little after
    int ow = (int)g_popOld->GetWidth(), oh = (int)g_popOld->GetHeight();
    int ox = g_fPos == 1 || g_fPos == 4 ? 0 : g_fPos == 2 || g_fPos == 5 ? w - ow : (w - ow) / 2;   // where it was on screen: the card grows from the edge it sits at
    int oy = g_fPos >= 3 ? 0 : h - oh;
    Gdiplus::Bitmap of(w, h, PixelFormat32bppPARGB);
    { Graphics og(&of); og.SetCompositingMode(CompositingModeSourceCopy); SolidBrush b(bg); og.FillRectangle(&b, 0, 0, w, h);
      og.SetCompositingMode(CompositingModeSourceOver); og.DrawImage(g_popOld, ox, oy, ow, oh); }
    BitmapData bd; Rect rc(0, 0, w, h);
    if (of.LockBits(&rc, ImageLockModeRead, PixelFormat32bppPARGB, &bd) != Ok) return;
    UINT32 bgp = ((UINT32)bg.GetA() << 24) | ((UINT32)bg.GetR() << 16) | ((UINT32)bg.GetG() << 8) | bg.GetB();   // opaque, so already premultiplied
    for (int y = 0; y < h; y++) {
        UINT32* nr = (UINT32*)bits + (size_t)y * w; const UINT32* orow = (const UINT32*)((BYTE*)bd.Scan0 + y * bd.Stride);
        for (int x = 0; x < w; x++) {
            UINT32 n = nr[x], o = orow[x], r = 0;
            for (int k = 0; k < 4; k++) {
                int bc = (bgp >> (k * 8)) & 255, nc = (n >> (k * 8)) & 255, oc = (o >> (k * 8)) & 255;
                int v = (int)lroundf(bc + (nc - bc) * newA + (oc - bc) * oldA);
                r |= (UINT32)std::max(0, std::min(255, v)) << (k * 8);
            }
            nr[x] = r;
        }
    }
    of.UnlockBits(&bd);
}
static void PopRender(HDC hdc) {   // draws the flyout into its canvas (premultiplied, transparent outside its shape)
    int w = g_popW, h = g_popH;
    if (w <= 0 || h <= 0) return;
    void* bits = nullptr;
    HBITMAP dib = CanvasFor(g_cvPop, hdc, w, h, &bits);
    if (!dib) return;
    g_popHits.clear();
    if (PopIsland()) PopIslandStep();
    float rad; RectF box = PopBox(rad);
    {
        Gdiplus::Bitmap canvas(w, h, w * 4, PixelFormat32bppPARGB, (BYTE*)bits);
        Graphics g(&canvas);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);   // the window has see-through pixels now: ClearType needs an opaque background
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetCompositingMode(CompositingModeSourceCopy);
        { SolidBrush clr(Color(0, 0, 0, 0)); g.FillRectangle(&clr, 0, 0, w, h); }
        { Color sf = T.dark ? (g_popKind == POP_MEDIA ? Color(255, 22, 22, 22) : Color(255, 32, 32, 32)) : Color(255, 243, 243, 243); SolidBrush b(sf); g.FillRectangle(&b, box); }
        g.SetCompositingMode(CompositingModeSourceOver);
        float W = (float)w, H = (float)h;
        g.SetClip(box);
        Color acc = PopAcc();
        Font fT(g_famSemi, S(13.5f), FontStyleRegular, UnitPixel), fA(g_famText, S(12), FontStyleRegular, UnitPixel), fTime(g_famText, S(10.5f), FontStyleRegular, UnitPixel);
        Font fLbl(g_famSemi, S(11.5f), FontStyleRegular, UnitPixel), fLock(g_famSemi, S(13.5f), FontStyleBold, UnitPixel), fChip(g_famText, S(11), FontStyleRegular, UnitPixel);
        Font fBig(g_famSemi, S(16), FontStyleRegular, UnitPixel), fMq(g_famSemi, S(13), FontStyleRegular, UnitPixel);
        MSess* m = MediaCur();
        if (!m && g_popTry) {
            g_popNone = MSess(); g_popNone.title = L"Nothing is playing"; g_popNone.artist = L"Play something and it shows up here"; g_popNone.app = L"Knob";
#ifdef KNOB_DEMO
            if (g_demo) { g_popNone.title = L"Martin Garrix & Arijit Singh - Angels For Each Other"; g_popNone.artist = L"Martin Garrix"; g_popNone.app = L"Spotify"; g_popNone.status = 4;
                          g_popNone.canNext = g_popNone.canPrev = g_popNone.canShuf = g_popNone.canRep = g_popNone.canSeek = g_popNone.canPP = true; g_popNone.end = 2300000000LL; g_popNone.pos = 570000000LL; }
#endif
            m = &g_popNone;
        }
        auto cover = [&](Graphics& gg, RectF r, float crad) {
            GraphicsPath p; AddRound(p, r, crad);
            if (g_cover) {   // scaled and rounded once per cover and size, then only copied
                int cw = std::max(1, (int)lroundf(r.Width)), ch = std::max(1, (int)lroundf(r.Height));
                PopCacheKey k = {g_coverGen, 0, cw, ch, (int)lroundf(crad * 4), false, 0};
                if (!g_popCoverBmp || memcmp(&k, &g_popCoverK, sizeof k) != 0) {
                    delete g_popCoverBmp; g_popCoverBmp = new Gdiplus::Bitmap(cw, ch, PixelFormat32bppPARGB); g_popCoverK = k;
                    Graphics cg(g_popCoverBmp); cg.SetSmoothingMode(SmoothingModeAntiAlias); cg.SetPixelOffsetMode(PixelOffsetModeHalf); cg.SetInterpolationMode(InterpolationModeHighQualityBicubic);
                    GraphicsPath cp; AddRound(cp, RectF(0, 0, (float)cw, (float)ch), crad);
                    TextureBrush tb(g_cover); tb.ScaleTransform((REAL)cw / g_cover->GetWidth(), (REAL)ch / g_cover->GetHeight()); cg.FillPath(&tb, &cp);   // painted through the rounded shape: smooth corners (a clip would leave them jagged)
                }
                gg.DrawImage(g_popCoverBmp, RectF(r.X, r.Y, (float)cw, (float)ch), 0, 0, (REAL)cw, (REAL)ch, UnitPixel);
            }
            else {   // only while it's being looked up, or offline: a quiet tile with a note (never the player's icon or its colours)
                SolidBrush tile(T.dark ? Color(255, 44, 44, 48) : Color(255, 226, 226, 230)); gg.FillPath(&tile, &p);
                Font fn(g_famText, r.Width * .38f, FontStyleRegular, UnitPixel); Text(gg, L"\u266A", &fn, T.t3, r, StringAlignmentCenter);
            }
            Pen edge(Color(20, 255, 255, 255), S(1)); gg.DrawPath(&edge, &p);
        };
        auto textCol = [&](Graphics& gg, const std::wstring& t, const std::wstring& a, RectF r, bool centre, Font* ft = nullptr, Color c1 = Color(0, 0, 0, 0), Color c2 = Color(0, 0, 0, 0)) {
            StringFormat sf; sf.SetAlignment(centre ? StringAlignmentCenter : StringAlignmentNear); sf.SetTrimming(StringTrimmingEllipsisCharacter); sf.SetFormatFlags(StringFormatFlagsNoWrap);
            SolidBrush b1(c1.GetA() ? c1 : T.t1), b2(c2.GetA() ? c2 : T.t2);
            float th = ft ? S(22) : S(19);
            gg.DrawString(t.c_str(), -1, ft ? ft : &fT, RectF(r.X, r.Y, r.Width, th), &sf, &b1);
            gg.DrawString(a.c_str(), -1, &fA, RectF(r.X, r.Y + th + S(1), r.Width, S(17)), &sf, &b2);
        };
        auto coverPhoto = [&](Graphics& gg) {   // the cover itself, blurred, fills the flyout evenly, like Up next's: no dark sides, one light even veil so white words read,
            // and only a soft touch of shade at the bottom where the time and the bar sit
            DrawFaded(gg, g_glowFull, RectF(-S(30), -S(30), W + S(60), H + S(60)), 1.f);
            { SolidBrush veil(Color(70, 0, 0, 0)); gg.FillRectangle(&veil, 0.f, 0.f, W, H); }
            {
                LinearGradientBrush tb(PointF(0, 0), PointF(0, H), Color(0, 0, 0, 0), Color(0, 0, 0, 0));
                Color cs[3] = {Color(0, 0, 0, 0), Color(0, 0, 0, 0), Color(70, 0, 0, 0)};
                REAL ps2[3] = {0.f, 0.6f, 1.f};
                tb.SetInterpolationColors(cs, ps2, 3);
                gg.FillRectangle(&tb, 0.f, 0.f, W, H);
            }
        };
        if (g_popKind == POP_MEDIA && m) {
            int lay = std::max(0, std::min(5, g_fLayout)); { static const char* ln[6] = {"media flyout: standard", "media flyout: big cover", "media flyout: island", "media flyout: vinyl", "media flyout: poster", "media flyout: slim"}; g_crumb = ln[lay]; }
            bool island = lay == FL_ISLAND, poster = g_fGlow == 5;   // poster: the cover photo behind, white words on it (any layout)
            INT64 pos = g_popDrag == 7 ? (INT64)(g_popSeek * m->end) : MediaPos(*m);
            float frac = m->end > 0 ? std::max(0.f, std::min(1.f, (float)pos / m->end)) : 0.f;
            auto edgeLight = [&](float bx, float by, float bw, float bh, float edgeA, bool hits) {   // the progress as the bottom edge lit in the cover's colour up to the current spot,
                // brightest there, with a soft glow above it (the island's pill and Slim)
                int rh = (int)ceilf(S(28)), rw = (int)ceilf(bw) + 2;
                Gdiplus::Bitmap rb(rw, rh, PixelFormat32bppPARGB);
                {
                    Graphics rg(&rb); rg.SetSmoothingMode(SmoothingModeAntiAlias); rg.SetPixelOffsetMode(PixelOffsetModeHalf);
                    rg.TranslateTransform(-bx + 1, -(by + bh - rh));
                    float px = bw * frac, e = 0.0005f;
                    float p1 = std::max(e, std::min(1 - 4 * e, (px - S(30)) / bw)), p2 = std::max(p1 + e, std::min(1 - 3 * e, (px - S(2)) / bw)), p3 = std::max(p2 + e, std::min(1 - 2 * e, (px + S(10)) / bw));
                    auto mix = [&](Color a, Color b, float t) { return Color((BYTE)(a.GetA() + (b.GetA() - a.GetA()) * t), (BYTE)(a.GetR() + (b.GetR() - a.GetR()) * t), (BYTE)(a.GetG() + (b.GetG() - a.GetG()) * t), (BYTE)(a.GetB() + (b.GetB() - a.GetB()) * t)); };
                    Color cs[5] = {WithAlpha(acc, 190), mix(acc, Color(255, 255, 255, 255), .2f), mix(acc, Color(255, 255, 255, 255), .85f), Color(32, 255, 255, 255), Color(32, 255, 255, 255)};
                    REAL ps[5] = {0, p1, p2, p3, 1};
                    LinearGradientBrush lg(PointF(bx - 1, 0), PointF(bx + bw + 1, 0), cs[0], cs[4]); lg.SetInterpolationColors(cs, ps, 5);
                    Pen pen(&lg, S(2.6f)); rg.DrawLine(&pen, PointF(bx - S(2), by + bh - S(1)), PointF(bx + bw + S(2), by + bh - S(1)));   // a straight line end to end: the pill's rounded corners crop it, it doesn't follow them up
                }
                {   // fades out upward, so only the bottom of the edge shows
                    BitmapData bd; Rect lr(0, 0, rw, rh);
                    if (rb.LockBits(&lr, ImageLockModeRead | ImageLockModeWrite, PixelFormat32bppPARGB, &bd) == Ok) {
                        for (int y = 0; y < rh; y++) { float up = 1 - (y + 0.5f) / rh, mm = up <= .45f ? 1.f : std::max(0.f, 1 - (up - .45f) / .55f);
                            if (mm >= 1) continue; UINT32* row = (UINT32*)((BYTE*)bd.Scan0 + y * bd.Stride);
                            for (int x = 0; x < rw; x++) { UINT32 c = row[x], o = 0; for (int q = 0; q < 4; q++) o |= (UINT32)(((c >> (q * 8)) & 255) * mm) << (q * 8); row[x] = o; } }
                        rb.UnlockBits(&bd);
                    }
                }
                ColorMatrix cm = {{{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 1, 0, 0}, {0, 0, 0, edgeA, 0}, {0, 0, 0, 0, 1}}};
                ImageAttributes ia; ia.SetColorMatrix(&cm);
                g.DrawImage(&rb, RectF(bx - 1, by + bh - rh, (REAL)rw, (REAL)rh), 0, 0, (REAL)rw, (REAL)rh, UnitPixel, &ia);
                float hx = bx + bw * frac, ga;
                if (g_fGlow == 3 || g_fGlow == 4) { float lv = 0; for (int q = 0; q < 8; q++) lv = std::max(lv, LvBar(q, 8) * (q < 3 ? 1.f : .8f)); ga = std::min(1.f, .2f + powf(lv, .6f) * 1.1f); }   // follows the loudest part (the beat), not the average, which barely moved
                else ga = .4f + .45f * (0.5f + 0.5f * sinf(g_popClock * 6.2832f / 2.8f));   // breathes while the song plays
                ga *= edgeA;
                auto blob = [&](float cx, float wdt, float hgt, Color c) {   // a soft oval of light sitting on the bottom edge
                    GraphicsPath ep; ep.AddEllipse(cx - wdt / 2, by + bh - hgt / 2, wdt, hgt);
                    PathGradientBrush pg(&ep); pg.SetCenterColor(c); Color sc(0, c.GetR(), c.GetG(), c.GetB()); int one = 1; pg.SetSurroundColors(&sc, &one);
                    g.FillPath(&pg, &ep);
                };
                blob(hx - S(40), S(120), S(24), Color((BYTE)(110 * ga), acc.GetR(), acc.GetG(), acc.GetB()));
                Color hot((BYTE)(170 * ga), (BYTE)((acc.GetR() + 255 * 2) / 3), (BYTE)((acc.GetG() + 255 * 2) / 3), (BYTE)((acc.GetB() + 255 * 2) / 3));
                blob(hx - S(4), S(40), S(18), hot);
                if (g_fGlow == 3 || g_fGlow == 4) {   // over a wave the edge light was the wave's own colour and vanished into it: a clear line on top, near white for what's played
                    SmoothingMode sm0 = g.GetSmoothingMode(); g.SetSmoothingMode(SmoothingModeAntiAlias);
                    float ly = by + bh - S(1.8f), lx0 = bx - S(2), lx1 = bx + bw + S(2);
                    Pen sep(Color((BYTE)(70 * edgeA), 0, 0, 0), S(1.2f)); g.DrawLine(&sep, PointF(lx0, ly - S(2.4f)), PointF(lx1, ly - S(2.4f)));   // a thin dark edge above it: apart from the wave
                    Pen trk(Color((BYTE)(80 * edgeA), 255, 255, 255), S(3)); g.DrawLine(&trk, PointF(hx, ly), PointF(lx1, ly));
                    Color pc((BYTE)(235 * edgeA), (BYTE)((acc.GetR() + 255 * 3) / 4), (BYTE)((acc.GetG() + 255 * 3) / 4), (BYTE)((acc.GetB() + 255 * 3) / 4));
                    Pen pl(pc, S(3)); g.DrawLine(&pl, PointF(lx0, ly), PointF(hx, ly));
                    g.SetSmoothingMode(sm0);
                }
                if (hits) g_popHits.push_back({7, RectF(bx - S(4), by + bh - S(10), bw + S(8), S(10))});   // click or drag along the edge to move in the song
            };
            bool playing = m->status == 4;
            { DWORD now = GetTickCount(); if (g_popClockLast && playing) g_popClock += std::min(0.2f, (now - g_popClockLast) / 1000.f); g_popClockLast = now; }
            float bx = box.X, by = box.Y, bw = box.Width, bh = box.Height;
            g_crumb = "flyout glow";
            // Vinyl: the record hides the left of the card, and more of it in the middle than at the top and bottom. The background (waves, glow)
            // starts where the record's edge is at the very top and bottom, so none of it is lost behind the record
            int gx = 0;
            if (lay == FL_VINYL && !poster) { float cx0 = S(30), cy0 = H / 2, r0 = sqrtf(cx0 * cx0 + cy0 * cy0) + S(3); gx = (int)std::max(0.f, cx0 + sqrtf(std::max(0.f, r0 * r0 - cy0 * cy0)) - S(2)); }
            const int gw = w - gx;
            if (poster) {   // Background: Cover photo. The cover itself, blurred, fills the flyout in its full colour; dimmed toward the edges
                coverPhoto(g);
            } else if (g_fGlow && island) {   // the island changes size as it opens: drawn fresh, a little fainter while it's a pill (the pulse's bars stay strong in the pill too)
                GraphicsState st = g.Save(); g.TranslateTransform(bx, by);
                PopGlow(g, bw, bh, 0.64f + 0.36f * g_isK, 0.9f + 0.1f * g_isK);
                g.Restore(st);
            } else if (g_fGlow == 1 || g_fGlow == 2) {   // the still looks are drawn once, then copied
                PopCacheKey k = {g_coverGen, g_fGlow, gw, h, 0, !T.dark, (DWORD)PopAcc().GetValue()};
                if (!g_popGlowBmp || memcmp(&k, &g_popGlowK, sizeof k) != 0) {
                    delete g_popGlowBmp; g_popGlowBmp = new Gdiplus::Bitmap(gw, h, PixelFormat32bppPARGB); g_popGlowK = k;
                    Graphics cg(g_popGlowBmp); cg.SetSmoothingMode(SmoothingModeAntiAlias); PopGlow(cg, (float)gw, H);
                    {   // the glow dies out toward the left and right edges instead of ending in a hard line
                        BitmapData bd; Rect lr(0, 0, gw, h);
                        if (g_popGlowBmp->LockBits(&lr, ImageLockModeRead | ImageLockModeWrite, PixelFormat32bppPARGB, &bd) == Ok) {
                            int ramp = std::max(8, (int)(gw * 0.16f));
                            for (int y = 0; y < h; y++) {
                                UINT32* row = (UINT32*)((BYTE*)bd.Scan0 + y * bd.Stride);
                                for (int x = 0; x < ramp; x++) {
                                    float u = (x + 0.5f) / ramp, mm = u * u * (3 - 2 * u);
                                    for (int side = 0; side < 2; side++) {
                                        UINT32& px = row[side ? gw - 1 - x : x];
                                        UINT32 a = (UINT32)(((px >> 24) & 255) * mm), r = (UINT32)(((px >> 16) & 255) * mm), gg = (UINT32)(((px >> 8) & 255) * mm), b = (UINT32)((px & 255) * mm);
                                        px = (a << 24) | (r << 16) | (gg << 8) | b;
                                    }
                                }
                            }
                            g_popGlowBmp->UnlockBits(&bd);
                        }
                    }
                }
                g.DrawImage(g_popGlowBmp, Rect(gx, 0, gw, h), 0, 0, gw, h, UnitPixel);
            } else if (g_fGlow) { GraphicsState st2 = g.Save(); g.TranslateTransform((float)gx, 0); PopGlow(g, (float)gw, H); g.Restore(st2); }
            g_crumb = "flyout body";
            // ---- the parts every layout is made of
            Color cMain = poster ? Color(255, 255, 255, 255) : T.t1, cSub = poster ? Color(191, 255, 255, 255) : T.t2, cIcon = poster ? Color(217, 255, 255, 255) : T.t2, cDim = poster ? Color(128, 255, 255, 255) : T.t3;
            // Colours from the cover on: the cover's colour, on every background. On Cover photo it is made bright and clear (further from grey,
            // full strength, lifted toward white if it's still dark) so it stands out on the photo. Off: Knob's accent everywhere
            Color ctl = acc;
            if (poster && g_coverHas) {
                float r = acc.GetR() / 255.f, g2 = acc.GetG() / 255.f, b = acc.GetB() / 255.f, m = (r + g2 + b) / 3;
                r = std::max(0.f, m + (r - m) * 1.5f); g2 = std::max(0.f, m + (g2 - m) * 1.5f); b = std::max(0.f, m + (b - m) * 1.5f);
                float mx = std::max(0.05f, std::max(r, std::max(g2, b))); r /= mx; g2 /= mx; b /= mx;
                float lum = 0.2126f * r + 0.7152f * g2 + 0.0722f * b, lift = lum < 0.5f ? (0.5f - lum) / (1 - lum) : 0.f;
                r += (1 - r) * lift; g2 += (1 - g2) * lift; b += (1 - b) * lift;
                ctl = Color(255, (BYTE)(r * 255), (BYTE)(g2 * 255), (BYTE)(b * 255));
            } else if (!g_coverHas) ctl = poster || T.dark ? Color(255, 255, 255, 255) : Color(255, 32, 32, 34);   // colours not from the cover: white on every layout and background (near black on a light flyout), never an accent colour
            auto bar = [&](Graphics& gg, RectF tr, bool square) {   // the track, the part played, and the knob when the mouse is on it
                float fr = frac;
                g_popHits.push_back({7, RectF(tr.X - S(4), tr.Y - S(6), tr.Width + S(8), tr.Height + S(12))});
                Color tc = poster ? Color(64, 255, 255, 255) : T.track, pc = ctl;
                if (square) { SolidBrush tb(tc); gg.FillRectangle(&tb, tr); SolidBrush pb(Color(255, (BYTE)(pc.GetR() + (255 - pc.GetR()) * .5f), (BYTE)(pc.GetG() + (255 - pc.GetG()) * .5f), (BYTE)(pc.GetB() + (255 - pc.GetB()) * .5f))); gg.FillRectangle(&pb, RectF(tr.X, tr.Y, tr.Width * fr, tr.Height)); return; }
                FillRound(gg, tc, tr, tr.Height / 2);
                PopBarFill(gg, tr, fr, pc);   // like the Island's: the cover's colour lightened toward white, so it stands out from any background
                if (g_popHot == 7 || g_popDrag == 7) { float kx = tr.X + tr.Width * frac, cy = tr.Y + tr.Height / 2; SolidBrush sh(Color(70, 0, 0, 0)); gg.FillEllipse(&sh, kx - S(6), cy - S(5), S(12), S(12)); SolidBrush wb(Color(255, 255, 255, 255)); gg.FillEllipse(&wb, kx - S(6), cy - S(6), S(12), S(12)); }
            };
            auto timesBar = [&](Graphics& gg, float x0, float x1, float cy) {   // 0:57 ———— 3:50
                float tw0 = TextW(gg, L"00:00", &fTime);
                std::wstring a0 = Mmss(pos), a1 = Mmss(m->end);
                Text(gg, a0.c_str(), &fTime, cDim, RectF(x0, cy - S(8), tw0, S(16)));
                Text(gg, a1.c_str(), &fTime, cDim, RectF(x1 - tw0, cy - S(8), tw0, S(16)), StringAlignmentFar);
                if (m->canSeek || m->end > 0) bar(gg, RectF(x0 + tw0 + S(8), cy - S(1.5f), x1 - x0 - 2 * (tw0 + S(8)), S(3)), false);
            };
            auto ctlW = [&](float pp, float gap, bool five) { return (five ? 4 : 2) * S(34) + pp + (five ? 4 : 2) * gap; };
            auto controls = [&](Graphics& gg, float x, float cy, float pp, float gap, bool five) {   // shuffle, previous, play, next, repeat from x
                auto ib = [&](int id, const char* ic, bool on, bool en, float sz) {
                    RectF r(x, cy - S(17), S(34), S(34));
                    Color onC = poster || T.dark ? Color(255, 255, 255, 255) : Color(255, 32, 32, 34);   // on: the play button's colour (white, near black on a light flyout), not the cover's
                    PopIconBtn(gg, id, r, ic, on ? onC : (id == 1 || id == 5 ? (poster ? cDim : T.t2) : cIcon), en, sz);
                    if (on) { SolidBrush d(onC); gg.FillEllipse(&d, r.X + S(15), cy + S(13), S(4), S(4)); if (id == 5 && m->repeat == 2) Text(gg, L"1", &fChip, onC, RectF(r.X + S(22), cy - S(17), S(10), S(12))); }
                    x += S(34) + gap;
                };
                if (five) ib(1, "mShuf", m->shuffle && m->canShuf, m->canShuf, 17);
                ib(2, "mPrev", false, m->canPrev, 18);
                { RectF pr(x, cy - pp / 2, pp, pp); g_popHits.push_back({3, pr});
                  Color pc = poster || T.dark ? Color(255, 255, 255, 255) : Color(255, 32, 32, 34);   // the play button is white (near black on a light flyout); the colour from the cover is on the progress bar
                  if (g_popHot == 3) pc = Color(255, std::min(255, pc.GetR() + 20), std::min(255, pc.GetG() + 20), std::min(255, pc.GetB() + 20));
                  DrawBall(gg, pr, pc);   // a little roundness: like a ball, lit from the top left
                  { float pl = (0.2126f * pc.GetR() + 0.7152f * pc.GetG() + 0.0722f * pc.GetB()) / 255.f;   // the icon: white on the colour, dark only on a very light button, so it always contrasts
                    Icon(gg, playing ? "mPause" : "mPlay", pp * .42f, pl > 0.72f ? Color(255, 17, 17, 17) : Color(255, 255, 255, 255), pr.X + pp / 2 + (playing ? 0 : S(1)), cy); }
                  x += pp + gap; }
                ib(4, "mNext", false, m->canNext, 18);
                if (five) ib(5, "mRep", m->repeat && m->canRep, m->canRep, 17);
            };
            auto chipSize = [&](Graphics& gg) { bool many = g_ms.s.size() > 1; float tw2 = std::min(S(60), TextW(gg, m->app.c_str(), &fChip)); return S(4) + S(13) + S(5) + tw2 + (many ? S(16) : 0) + S(7); };
            auto appIcon = [&](Graphics& gg, RectF ic) {
                static const DWORD tint[6] = {0xd9532b, 0x5865f2, 0x1a9f48, 0x2a7de1, 0xe07a10, 0x8e44ad};
                unsigned hsh = 0; for (wchar_t ch : m->app) hsh = hsh * 31 + ch;
                g_crumb = "flyout player icon"; Gdiplus::Bitmap* pic = MediaIcon(m->aumid); g_crumb = "flyout body";
                if (pic) DrawAppIcon(gg, pic, ic);
                else { FillRound(gg, Hex(tint[hsh % 6]), ic, ic.Width * .22f); Font fI(g_famSemi, ic.Width * .58f, FontStyleBold, UnitPixel); Text(gg, m->app.substr(0, 1).c_str(), &fI, Color(255, 255, 255, 255), ic, StringAlignmentCenter); }
            };
            RectF chipR(0, 0, 0, 0);
            auto appChip = [&](Graphics& gg, float x, float y, bool fromRight, bool cycles = false) {   // which player; a list to switch when there's more than one (cycles: no room for a list, a click moves to the next)
                if (!g_fPlayer) return 0.f;
                bool many = g_ms.s.size() > 1;
                g_popChipCycles = cycles;
                float cw = chipSize(gg), tw2 = std::min(S(60), TextW(gg, m->app.c_str(), &fChip));
                RectF chip(fromRight ? x - cw : x, y, cw, S(22)); chipR = chip;
                if (many) g_popHits.push_back({6, chip});
                Color bg = poster ? Color(g_popList || (many && g_popHot == 6) ? 64 : 41, 255, 255, 255) : (g_popList || (many && g_popHot == 6) ? T.subtle3 : T.subtle2);
                FillRound(gg, bg, chip, S(11));
                RectF ic(chip.X + S(5), chip.Y + S(4), S(14), S(14));
                appIcon(gg, ic);
                Text(gg, m->app.c_str(), &fChip, poster ? Color(255, 255, 255, 255) : (g_popList || g_popHot == 6 ? T.t1 : T.t2), RectF(ic.X + S(18), chip.Y, tw2 + S(2), chip.Height));
                if (many) Icon(gg, "chevron", S(11), poster ? Color(255, 255, 255, 255) : T.t2, chip.X + chip.Width - S(7) - S(5.5f), chip.Y + chip.Height / 2, cycles ? -90.f : g_popList ? 180.f : 0.f);   // (cycles: pointing right, to the next)
                return cw;
            };
            auto volPill = [&](Graphics& gg, float rightEdge, float y) {   // after a volume change: the speaker and its level, for a moment; returns where it starts
                return rightEdge;   // no volume on any flyout
                if (!g_popVolT0 || GetTickCount() - g_popVolT0 > 2200) return rightEdge;   // Windows' own volume bar is up: one volume indicator is enough
                int di = DefaultOut(); if (di < 0) return rightEdge;
                bool mu = g_out[di].mute; int pc = (int)lround(g_out[di].level * 100);
                std::wstring t = mu ? L"Mute" : std::to_wstring(pc);
                float tw = TextW(gg, t.c_str(), &fChip), pw = S(8) + S(14) + S(5) + std::max(tw, S(16)) + S(9);
                RectF pr(rightEdge - pw, y, pw, S(22));
                FillRound(gg, poster ? Color(41, 255, 255, 255) : T.subtle2, pr, S(11));
                Glyph(gg, mu ? G_MUTE : G_VOLUME, g_fIcon, cMain, pr.X + S(8) + S(7), pr.Y + S(11));
                Text(gg, t.c_str(), &fChip, cMain, RectF(pr.X + S(8) + S(14) + S(5), pr.Y, std::max(tw, S(16)) + S(4), pr.Height));
                return pr.X - S(6);
            };
            auto closeX = [&](Graphics& gg, float right, float y) {   // Stay on screen 0: it stays until you close it
                if (g_fStayMs != 0) return right;
                RectF xr(right - S(22), y, S(22), S(22)); g_popHits.push_back({8, xr});
                if (g_popHot == 8) FillRound(gg, poster ? Color(41, 255, 255, 255) : T.subtle2, xr, S(6));
                Icon(gg, "exit", S(10), g_popHot == 8 ? cMain : cDim, xr.X + S(11), xr.Y + S(11));
                return xr.X - S(6);
            };
            auto playerList = [&](Graphics& gg) {   // the players, under the chip (or over it when it sits low)
                if (!g_popList || chipR.Width <= 0) return;
                float rowH = S(30), lw = S(190);
                for (auto& s2 : g_ms.s) lw = std::max(lw, std::min(S(300), S(28) + TextW(gg, (s2.app + L" · " + s2.title).c_str(), &fA)));
                float roomDown = by + bh - (chipR.Y + chipR.Height + S(6)) - S(6), roomUp = chipR.Y - S(6) - (by + S(6));
                bool down = roomDown >= roomUp;
                int n = (int)g_ms.s.size(), fitAll = std::max(1, (int)((bh - S(12) - S(8)) / rowH)), shown = std::min(n, fitAll);   // every player, as long as the flyout is tall enough
                float boxH = shown * rowH + S(8), left = std::max(bx + S(6), std::min(chipR.X + chipR.Width - lw, bx + bw - S(6) - lw));
                float top = down ? chipR.Y + chipR.Height + S(6) : chipR.Y - S(6) - boxH;
                top = std::max(by + S(6), std::min(top, by + bh - S(6) - boxH));   // too little room on that side: it moves over the chip, still inside
                RectF lb(left, top, lw, boxH);
                FillRound(gg, Color(90, 0, 0, 0), RectF(lb.X, lb.Y + S(3), lb.Width, lb.Height + S(2)), S(9));
                FillRound(gg, T.dark ? Color(255, 44, 44, 44) : Color(255, 251, 251, 251), lb, S(8));
                for (int i = 0; i < shown; i++) {
                    RectF it(lb.X + S(4), lb.Y + S(4) + i * rowH, lb.Width - S(8), rowH);
                    g_popHits.push_back({100 + i, it});
                    if (g_popHot == 100 + i) FillRound(gg, T.subtle2, it, S(5));
                    bool sel = i == g_ms.cur;
                    Text(gg, (g_ms.s[i].app + L" · " + g_ms.s[i].title).c_str(), sel ? &fLbl : &fA, sel ? acc : T.t1, RectF(it.X + S(10), it.Y, it.Width - S(14), it.Height));
                }
            };
            auto faded = [&](RectF area, float alpha, float dy, const std::function<void(Graphics&)>& draw) {   // a layer of the island, drawn whole and then faded
                if (alpha <= 0.01f) return;
                size_t hits0 = g_popHits.size();
                if (alpha >= 0.99f && fabsf(dy) < 0.5f) draw(g);
                else {
                    int lw = std::max(1, (int)ceilf(area.Width) + 2), lh = std::max(1, (int)ceilf(area.Height) + 2);
                    Gdiplus::Bitmap lb(lw, lh, PixelFormat32bppPARGB);
                    { Graphics lg(&lb); lg.SetSmoothingMode(SmoothingModeAntiAlias); lg.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit); lg.SetPixelOffsetMode(PixelOffsetModeHalf);
                      lg.TranslateTransform(-area.X + 1, -area.Y + 1); draw(lg); }
                    ColorMatrix cm = {{{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 1, 0, 0}, {0, 0, 0, alpha, 0}, {0, 0, 0, 0, 1}}};
                    ImageAttributes ia; ia.SetColorMatrix(&cm);
                    g.DrawImage(&lb, RectF(area.X - 1, area.Y - 1 + dy, (REAL)lw, (REAL)lh), 0, 0, (REAL)lw, (REAL)lh, UnitPixel, &ia);
                }
                if (alpha < 0.5f) g_popHits.resize(hits0);   // half gone: its buttons no longer answer
            };
            float pad = S(12);
            if (lay == FL_STANDARD) {   // the cover and the words share the top row; the controls and the bar run the full width underneath
                cover(g, RectF(S(14), S(18), S(58), S(58)), S(10));
                float right = closeX(g, W - S(10), S(8));
                { float cw = appChip(g, right, S(10), true); if (cw > 0) right -= cw + S(8); }   // the app, top right
                right = volPill(g, right, S(10));
                textCol(g, m->title, m->artist, RectF(S(84), S(32), right - S(84) - S(4), S(44)), g_fCentre);
                float ww = ctlW(S(42), S(6), true); controls(g, (W - ww) / 2, S(103), S(42), S(6), true);
                timesBar(g, S(14), W - S(14), S(138));
                playerList(g);
            } else if (lay == FL_BIG) {   // B: the cover on the left, everything else on the right; the bar the full width underneath
                cover(g, RectF(pad, pad, S(108), S(108)), S(POP_COVER_RAD));
                float x0 = pad + S(108) + S(14), x1 = W - pad, right = closeX(g, x1, pad);
                { float cw = appChip(g, right, pad, true); if (cw > 0) right -= cw + S(8); }   // the app, top right
                textCol(g, m->title, m->artist, RectF(x0, pad - S(1), right - x0, S(40)), g_fCentre);
                {   // the controls exactly halfway between the artist line and the progress bar: the same space above them as below
                    float textBottom = pad - S(1) + S(40), barTop = S(140) - S(1.5f), cy = (textBottom + barTop) / 2;
                    float ww = ctlW(S(40), S(6), true); controls(g, x0 + (x1 - x0 - ww) / 2, cy, S(40), S(6), true);
                }
                volPill(g, x1, S(98));
                timesBar(g, pad, x1, S(140));
                playerList(g);
            } else if (lay == FL_VINYL) {   // G: the cover as a record sliding out of the left edge, turning while the song plays
                float cx = S(30), cy = H / 2, r = sqrtf(cx * cx + cy * cy) + S(3);   // big enough that the record covers both left corners completely (the card's edge crops it)
                for (int i = 3; i >= 1; i--) { SolidBrush sh(Color((BYTE)(22 / i), 0, 0, 0)); g.FillEllipse(&sh, cx - r - S(2) * i, cy - r + S(6) - S(2) * i, 2 * (r + S(2) * i), 2 * (r + S(2) * i)); }
                int key = (int)lroundf(r * 10);
                if (!g_popDiscBmp || g_popDiscK != key) {   // the grooves, drawn once per size
                    delete g_popDiscBmp; int d = (int)ceilf(2 * r) + 2; g_popDiscBmp = new Gdiplus::Bitmap(d, d, PixelFormat32bppPARGB); g_popDiscK = key;
                    Graphics dg(g_popDiscBmp); dg.SetSmoothingMode(SmoothingModeAntiAlias); dg.SetPixelOffsetMode(PixelOffsetModeHalf);
                    float c0 = d / 2.f; int i = 0;
                    for (float rr = r; rr > r * 0.38f; rr -= S(2), i++) { SolidBrush gb(i % 2 ? Color(255, 31, 31, 31) : Color(255, 22, 22, 22)); dg.FillEllipse(&gb, c0 - rr, c0 - rr, 2 * rr, 2 * rr); }
                }
                g.DrawImage(g_popDiscBmp, RectF(cx - g_popDiscBmp->GetWidth() / 2.f, cy - g_popDiscBmp->GetHeight() / 2.f, (REAL)g_popDiscBmp->GetWidth(), (REAL)g_popDiscBmp->GetHeight()));
                {   // the label: the cover, turning once every 6 seconds of play
                    float lr = r * 0.58f; GraphicsState st = g.Save();   // the black ring round the cover is 30% thinner (0.6 r -> 0.42 r): the cover is bigger, the record's edge stays
                    g.TranslateTransform(cx, cy); g.RotateTransform(fmodf(g_popClock / 6.f, 1.f) * 360.f);
                    GraphicsPath lp; lp.AddEllipse(-lr, -lr, 2 * lr, 2 * lr);
                    if (g_cover) { TextureBrush tb(g_cover); tb.TranslateTransform(-lr, -lr); tb.ScaleTransform(2 * lr / g_cover->GetWidth(), 2 * lr / g_cover->GetHeight()); g.FillPath(&tb, &lp); }
                    else { LinearGradientBrush lb2(PointF(-lr, -lr), PointF(lr, lr), acc, WithAlpha(acc, 140)); g.FillPath(&lb2, &lp); }
                    g.Restore(st);
                    SolidBrush hole(Color(255, 11, 11, 11)); g.FillEllipse(&hole, cx - S(4), cy - S(4), S(8), S(8));
                }
                float x0 = S(122), x1 = W - pad, right = closeX(g, x1, pad);
                float cw = appChip(g, right, pad, true); if (cw > 0) right -= cw + S(8);
                right = volPill(g, right, pad);
                textCol(g, m->title, m->artist, RectF(x0, pad - S(1), right - x0, S(40)), g_fCentre);
                float ww = ctlW(S(40), S(8), true); controls(g, x0 + (x1 - x0 - ww) / 2, S(83), S(40), S(8), true);
                timesBar(g, x0, x1, S(116));
                playerList(g);
            } else if (lay == FL_POSTER) {   // Centered: title and controls in the middle, no cover beside them (white words when the background is the cover photo)
                float x1 = W - pad, right = closeX(g, x1, pad);
                { float cw = appChip(g, right, pad, true); if (cw > 0) right -= cw + S(8); }   // the app, top right
                right = volPill(g, right, pad);
                float side = std::max(pad, W - right);   // the title stays centred, clear of the chip on both sides
                textCol(g, m->title, m->artist, RectF(side, S(18), W - 2 * side, S(44)), g_fCentre, &fBig, cMain, cSub);
                float ww = ctlW(S(44), S(6), true); controls(g, (W - ww) / 2, S(90), S(44), S(6), true);
                timesBar(g, pad, x1, S(122));
                playerList(g);
            } else if (lay == FL_SLIM) {   // C: one slim row; the bar along the bottom edge
                cover(g, RectF(S(9), S(9), S(40), S(40)), S(POP_COVER_RAD));
                float x1 = W - S(14), right = closeX(g, x1, S(18));
                float ww = ctlW(S(38), S(2), false), xc = right - ww; controls(g, xc, S(29), S(38), S(2), false);
                right = xc - S(8);
                { float cw = appChip(g, right, S(18), true, true); if (cw > 0) right -= cw + S(8); }   // the app; a click moves to the next player
                right = volPill(g, right, S(22));
                textCol(g, m->title, m->artist, RectF(S(60), S(10), right - S(60), S(38)), false);
                if (m->end > 0) edgeLight(0, 0, W, H, playing ? 1.f : .45f, true);   // the island pill's lit edge along the bottom
            } else if (island) {
                float k = g_isK, restA = std::max(0.f, std::min(1.f, 1 - k / 0.35f)), openA = std::max(0.f, std::min(1.f, (k - 0.4f) / 0.5f));
                bool fromBottom = g_fPos < 3;
                auto lerp = [&](float a, float b) { return a + (b - a) * k; };
                {   // the cover: a small circle in the pill, the big square opened
                    float cs = lerp(S(34), S(98)), in = lerp((PopPillH() - S(34)) / 2, S(14));   // centred in the pill; opened it sits at the top, with the times below it
                    float ccy = lerp(fromBottom ? by + bh - PopPillH() / 2 : by + PopPillH() / 2, by + S(12) + cs / 2);
                    RectF cr(bx + in, ccy - cs / 2, cs, cs);
                    cover(g, cr, lerp(cs / 2, S(POP_COVER_RAD)));
                    if (!playing && restA > 0.01f) {   // paused: the cover darkens and shows a pause sign
                        GraphicsPath cp; cp.AddEllipse(cr); SolidBrush dk(Color((BYTE)(115 * restA), 0, 0, 0)); g.FillPath(&dk, &cp);
                        Icon(g, "mPause", S(16), Color((BYTE)(255 * restA), 255, 255, 255), cr.X + cr.Width / 2, cr.Y + cr.Height / 2);
                    }
                }
                // The title and the app's icon are the same things in the pill and opened: they slide and resize into place, like the cover.
                // Only what the pill doesn't have (artist, times, controls) fades in.
                RectF open(bx + S(138), fromBottom ? by + bh - S(12) - S(112) : by + S(12), S(230), S(112));
                float restCy = fromBottom ? by + bh - PopPillH() / 2 : by + PopPillH() / 2, xW = g_fStayMs == 0 ? S(28) : 0;
                // the app: its round slot at the pill's end becomes its name tag at the top right
                RectF slot(bx + bw - (PopPillH() - S(32)) / 2 - S(32), restCy - S(16), S(32), S(32));   // as far from the end as from the top and bottom
                float chipW = g_fPlayer ? chipSize(g) : 0;
                RectF tag(bx + bw - S(12) - xW - chipW, open.Y, chipW, S(22));   // the island's top right corner, not the end of the words' column
                {
                    float appA = g_fPlayer ? 1.f : restA;
                    RectF ar = g_fPlayer ? RectF(lerp(slot.X, tag.X), lerp(slot.Y, tag.Y), lerp(slot.Width, tag.Width), lerp(slot.Height, tag.Height)) : slot;
                    bool many = g_ms.s.size() > 1, hotTag = openA > 0.5f && (g_popList || (many && g_popHot == 6));
                    if (appA > 0.01f) {
                        Color bg = hotTag ? T.subtle3 : T.subtle2; FillRound(g, WithAlpha(bg, (int)(bg.GetA() * appA)), ar, g_fPlayer ? lerp(S(18), S(11)) : S(18));
                        RectF ir = g_fPlayer ? RectF(lerp(slot.X + S(8), tag.X + S(5)), lerp(slot.Y + S(8), tag.Y + S(4)), lerp(S(16), S(14)), lerp(S(16), S(14))) : RectF(slot.X + S(10), slot.Y + S(10), S(16), S(16));
                        if (appA >= 0.99f) appIcon(g, ir);
                        else { faded(ir, appA, 0, [&](Graphics& gg) { appIcon(gg, ir); }); }
                    }
                    if (g_fPlayer && openA > 0.01f) {   // its name (and the arrow for the list) appear as it opens
                        float tw2 = std::min(S(60), TextW(g, m->app.c_str(), &fChip)); Color nc = hotTag ? T.t1 : T.t2;
                        Text(g, m->app.c_str(), &fChip, WithAlpha(nc, (int)(nc.GetA() * openA)), RectF(ar.X + S(23), ar.Y, tw2 + S(2), ar.Height));
                        if (many) Icon(g, "chevron", S(11), WithAlpha(T.t2, (int)(T.t2.GetA() * openA)), ar.X + ar.Width - S(7) - S(5.5f), ar.Y + ar.Height / 2, g_popList ? 180.f : 0.f);
                        if (many && openA > 0.5f) g_popHits.push_back({6, ar});
                        chipR = tag;
                    }
                }
                {   // the title: from beside the cover in the pill to the top of the player; it glides when too long for the pill, and glides back as it opens
                    std::wstring mk = m->title + (T.dark ? L"|d" : L"|l") + std::to_wstring((int)S(100));
                    if (!g_popMqBmp || g_popMqK != mk) {   // drawn once
                        delete g_popMqBmp; g_popMqK = mk;
                        float full = TextW(g, m->title.c_str(), &fMq) + S(4);
                        g_popMqBmp = new Gdiplus::Bitmap(std::max(1, (int)ceilf(full)), (int)ceilf(S(20)), PixelFormat32bppPARGB);
                        Graphics tg(g_popMqBmp); tg.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
                        SolidBrush tb(T.t1); StringFormat sf; sf.SetFormatFlags(StringFormatFlagsNoWrap); sf.SetLineAlignment(StringAlignmentCenter);
                        tg.DrawString(m->title.c_str(), -1, &fMq, RectF(0, 0, full + S(10), S(20)), &sf, &tb);
                    }
                    float full = (float)g_popMqBmp->GetWidth();
                    float rx0 = bx + (PopPillH() - S(34)) / 2 + S(34) + S(13), rx1 = slot.X - S(12);                                    // in the pill
                    float ox1 = g_fPlayer ? tag.X - S(8) : open.X + open.Width - xW, ox0 = open.X;      // opened
                    if (g_fCentre) ox0 += std::max(0.f, (ox1 - ox0 - full) / 2);
                    float x0 = lerp(rx0, ox0), x1 = std::max(x0 + S(10), lerp(rx1, ox1)), cy = lerp(restCy, open.Y + S(8.5f)), tw = x1 - x0;
                    float off = 0, restW = rx1 - rx0;
                    if (full > restW) {   // too long for the pill: it rests, glides to its end, rests, and starts again (20 s, slowly)
                        float ph = fmodf(g_popClock, 20.f) / 20.f, u = ph < .15f ? 0.f : ph > .85f ? 1.f : (ph - .15f) / .7f;
                        u = u * u * (3 - 2 * u); off = (full - restW * 0.82f) * u * (1 - k);
                    }
                    int vwp = std::max(1, (int)ceilf(tw)), vh = (int)g_popMqBmp->GetHeight();
                    Gdiplus::Bitmap vb(vwp, vh, PixelFormat32bppPARGB);
                    { Graphics vg(&vb); vg.DrawImage(g_popMqBmp, RectF(-off, 0, full, (REAL)vh), 0, 0, full, (REAL)vh, UnitPixel); }
                    if (full - off > tw) {   // cut off: it fades out toward its right end
                        BitmapData bd; Rect lr(0, 0, vwp, vh);
                        if (vb.LockBits(&lr, ImageLockModeRead | ImageLockModeWrite, PixelFormat32bppPARGB, &bd) == Ok) {
                            int f0 = (int)(vwp * 0.82f);
                            for (int y = 0; y < vh; y++) { UINT32* row = (UINT32*)((BYTE*)bd.Scan0 + y * bd.Stride);
                                for (int x = f0; x < vwp; x++) { float mm = 1 - (x - f0 + 0.5f) / std::max(1, vwp - f0); UINT32 c = row[x], o = 0; for (int q = 0; q < 4; q++) o |= (UINT32)(((c >> (q * 8)) & 255) * mm) << (q * 8); row[x] = o; } }
                            vb.UnlockBits(&bd);
                        }
                    }
                    g.DrawImage(&vb, RectF(x0, cy - vh / 2.f, (REAL)vwp, (REAL)vh));
                }
                faded(open, openA, (1 - openA) * S(8), [&](Graphics& gg) {   // opened, the rest of the player: artist, times, controls
                    float x0 = open.X, x1 = open.X + open.Width;
                    closeX(gg, x1, open.Y);
                    StringAlignment al = g_fCentre ? StringAlignmentCenter : StringAlignmentNear;
                    Text(gg, m->artist.c_str(), &fA, T.t2, RectF(x0, open.Y + S(19), (g_fPlayer ? tag.X - S(8) : x1 - xW) - x0, S(17)), al);
                    float ww = ctlW(S(42), S(4), true); controls(gg, x0 + (x1 - x0 - ww) / 2, ((open.Y + S(36)) + (by + bh - S(24))) / 2, S(42), S(4), true);   // centred between the artist line and the times row
                    if (m->end > 0) {   // where you are, like every other layout: elapsed on the left, the length on the right, just above the bar (the bottom edge)
                        float ty = by + bh - S(24), tl = bx + S(14), tr = bx + bw - S(14);   // below the cover, the full width
                        Text(gg, Mmss(pos).c_str(), &fTime, cDim, RectF(tl, ty, (tr - tl) / 2, S(16)));
                        Text(gg, Mmss(m->end).c_str(), &fTime, cDim, RectF(tl + (tr - tl) / 2, ty, (tr - tl) / 2, S(16)), StringAlignmentFar);
                    }
                    playerList(gg);
                });
                edgeLight(bx, by, bw, bh, (!playing && k < 0.5f) ? .45f : 1.f, openA > 0.5f);
            }
        } else if (g_popKind == POP_NEXT && m) {   // Up next: the song that just started on its own
            {   // the cover, blurred and faint: there, but quiet behind the words; a new song's crossfades in over the old one's
                float a = T.dark ? .30f : .25f; RectF br(-S(30), -S(30), W + S(60), H + S(60));   // a little brighter than before: less dimmed
                float k = NextBgFading() ? std::min(1.f, (GetTickCount() - g_nextBgT0) / (float)NEXT_BG_MS) : 1.f; k = k * k * (3 - 2 * k);
                if (k < 1 && g_nextBgOld && g_nextBgOldHad) DrawFaded(g, g_nextBgOld, br, a * (1 - k));
                if (g_coverHas && g_glowFull) DrawFaded(g, g_glowFull, br, a * k);
                if (k >= 1 && g_nextBgOld) { delete g_nextBgOld; g_nextBgOld = nullptr; g_nextBgT0 = 0; }
            }
            const bool cover_photo_next = false;   // the words keep the flyout's own colours
            RectF nx(S(12), (H - S(22)) / 2, S(22), S(22));
            Color nc = T.dark || cover_photo_next ? Color(255, 255, 255, 255) : Color(255, 32, 32, 34);   // white like the media flyout's play button (near black on a light flyout)
            DrawBall(g, nx, nc);
            float nl = (0.2126f * nc.GetR() + 0.7152f * nc.GetG() + 0.0722f * nc.GetB()) / 255.f;
            Icon(g, "mNext", S(13), nl > 0.72f ? Color(255, 17, 17, 17) : Color(255, 255, 255, 255), nx.X + S(11), nx.Y + S(11));
            float lw = TextW(g, L"Up next", &fLbl);
            Text(g, L"Up next", &fLbl, cover_photo_next ? Color(204, 255, 255, 255) : T.t2, RectF(S(44), 0, lw + S(4), H));
            float cx = S(44) + lw + S(13);
            cover(g, RectF(cx, (H - S(32)) / 2, S(32), S(32)), S(POP_COVER_RAD));
            textCol(g, m->title, m->artist, RectF(cx + S(42), (H - S(37)) / 2, W - cx - S(42) - S(16), S(40)), false, nullptr,
                    cover_photo_next ? Color(255, 255, 255, 255) : Color(0, 0, 0, 0), cover_photo_next ? Color(191, 255, 255, 255) : Color(0, 0, 0, 0));
        } else if (g_popKind == POP_LVL) {   // the volume or brightness card
            DrawLevelCard(g, W, H);
        } else if (g_popKind == POP_DEV || g_popKind == POP_LOCK) {   // a speaker card, or the lock keys
            DrawSmallCard(g, g_popKind, W, H, T.dark ? Color(255, 32, 32, 32) : Color(255, 243, 243, 243));
        }
        g.ResetClip();
    }
    if (g_popXf) PopXfBlend(bits, w, h, T.dark ? (g_popKind == POP_MEDIA ? Color(255, 22, 22, 22) : Color(255, 32, 32, 32)) : Color(255, 243, 243, 243));
    PopShapeMask((BYTE*)bits, w, h, box, rad);
    PopSetRgn(box, rad);
}
static void PopHide(); static void PopEnd(); static void PopShow(int kind);
static void HkMedia(int a) {   // the media shortcuts
    MediaStart();
    if (a == HK_PLAYPAUSE) { MediaCmd(MCMD_PLAYPAUSE); return; }   // the song the media flyout would show; its flyout follows as usual
    if (a == HK_NEXTSONG) { MediaCmd(MCMD_NEXT); return; }
    if (a == HK_PREVSONG) { MediaCmd(MCMD_PREV); return; }
    // the media flyout on demand (with nothing playing, the same flyout as Try); pressed again while it's up, it goes
    if (g_popShown && g_popDir != -1 && g_popKind == POP_MEDIA) { PopHide(); return; }
    if (!MediaCur()) g_popTry = true;
    if (g_popShown && g_popKind != POP_MEDIA) PopEnd();
    if (!MediaCur()) g_popTry = true;   // (PopEnd clears it)
    PopShow(POP_MEDIA);
}
static bool FullscreenBusy() {   // a game, a presentation or a full-screen app is in front: no flyouts
    QUERY_USER_NOTIFICATION_STATE q;
    return SUCCEEDED(SHQueryUserNotificationState(&q)) && (q == QUNS_BUSY || q == QUNS_RUNNING_D3D_FULL_SCREEN || q == QUNS_PRESENTATION_MODE);
}
// Windows' own volume / brightness bar, parked: while Knob's cards are on, the bar's window is moved far off-screen, made click-through
// and minimized, once. The shell keeps "showing" it on every key press, but off-screen, so there's no race and nothing flashes.
// It's found by its inner structure (an XamlExplorerHostIslandWindow holding a DesktopWindowXamlSource bridge with an input site),
// plus its size and place (a short bar in the lower half of its screen), so no other shell surface is ever taken by mistake.
// Unparked (style, position and state back) when the switch goes off, on exit, at sign-out and from the crash handler.
static int g_osdParkTries = 0;
static HWND g_osdIsland = nullptr; static LONG_PTR g_osdEx0 = 0; static bool g_osdParked = false, g_osdReady = false;
static bool OsdParkedAt(const RECT& r) { return r.left < -30000 || r.top < -30000; }   // far off-screen (Windows reports a minimized window at -32000)
static bool OsdRect(HWND w, RECT& r) {   // the island's own rectangle: for a minimized one, where it sits when restored
    if (IsIconic(w)) { WINDOWPLACEMENT wp = {sizeof(wp)}; if (!GetWindowPlacement(w, &wp)) return false; r = wp.rcNormalPosition; return true; }
    return GetWindowRect(w, &r) != 0;
}
static HWND OsdFind() {
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, L"XamlExplorerHostIslandWindow", nullptr)) != nullptr; ) {
        HWND br = FindWindowExW(w, nullptr, L"Windows.UI.Composition.DesktopWindowContentBridge", L"DesktopWindowXamlSource");
        if (!br) continue;
        HWND site = FindWindowExW(br, nullptr, L"Windows.UI.Input.InputSite.WindowClass", nullptr);
        if (!site) continue;
        RECT r; if (!OsdRect(w, r)) continue;
        int ww = r.right - r.left, hh = r.bottom - r.top;
        if (ww < 120 || ww > 900 || hh < 24 || hh > 320) continue;   // the bar's size, parked or not
        if (!OsdParkedAt(r)) {   // where the shell puts it: low on its screen, not the top (snap layouts) or the middle (Alt+Tab)
            MONITORINFO mi = {sizeof(mi)}; if (!GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi)) continue;
            if (r.top < (mi.rcMonitor.top + mi.rcMonitor.bottom) / 2) continue;
        }
        if (!IsWindowVisible(site)) ShowWindow(site, SW_SHOWNOACTIVATE);   // so its rectangle is real before it's looked at
        RECT sr; if (!GetWindowRect(site, &sr) || (sr.left == 0 && sr.top == 0 && sr.right == 0 && sr.bottom == 0)) continue;
        return w;
    }
    return nullptr;
}
static void OsdPark() {
    if (!g_osdIsland || !IsWindow(g_osdIsland)) return;
    LONG_PTR ex = GetWindowLongPtrW(g_osdIsland, GWL_EXSTYLE);
    if (!g_osdParked) g_osdEx0 = ex;
    SetWindowLongPtrW(g_osdIsland, GWL_EXSTYLE, ex | WS_EX_LAYERED | WS_EX_TRANSPARENT);
    SetWindowPos(g_osdIsland, nullptr, -99999, -99999, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(g_osdIsland, SW_SHOWMINNOACTIVE);
    g_osdParked = true;
    OsdHookSync(g_osdIsland);
}
static void OsdUnpark() {
    if (!g_osdParked) return;
    g_osdParked = false;
    OsdHookSync(nullptr);
    if (!g_osdIsland || !IsWindow(g_osdIsland)) { g_osdIsland = nullptr; return; }
    SetWindowLongPtrW(g_osdIsland, GWL_EXSTYLE, g_osdEx0);
    SetWindowPos(g_osdIsland, nullptr, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(g_osdIsland, SW_SHOWNOACTIVATE);
    LogLine(L"APP", L"Windows' bar given back");
}
static void OsdEnsure() {   // parked if it should be; cheap when it already is (each card shown checks)
    if (!g_osdReplace || !g_osdReady) return;
    if (g_osdParked && g_osdIsland && IsWindow(g_osdIsland)) { RECT r; if (OsdRect(g_osdIsland, r) && OsdParkedAt(r)) return; }
    HWND w = OsdFind();
    if (!w) { static bool told = false; if (!told) { told = true; LogLine(L"APP", L"Windows' bar not found (yet): it shows as usual"); } return; }
    if (w != g_osdIsland) { g_osdParked = false; g_osdIsland = w; }
    OsdPark();
    static bool told = false; if (!told) { told = true; LogLine(L"APP", L"Windows' bar parked"); }
}
static bool g_osdHookSeen = false;   // the hook has caught the bar being shown at least once: the signal works on this Windows
static bool AdaptiveBrightnessOn() {   // Windows' "change brightness automatically when lighting changes", for the power source in use now (looked up at most every 5 s)
    static DWORD at = 0; static bool on = false;
    DWORD now = GetTickCount(); if (at && now - at < 5000) return on; at = now;
    typedef DWORD (WINAPI* PGet)(HKEY, GUID**); typedef DWORD (WINAPI* PRead)(HKEY, const GUID*, const GUID*, const GUID*, LPDWORD);
    static HMODULE m = LoadLibraryW(L"powrprof.dll"); if (!m) return on = false;
    auto get = (PGet)(void*)GetProcAddress(m, "PowerGetActiveScheme");
    SYSTEM_POWER_STATUS ps{}; GetSystemPowerStatus(&ps);
    auto rd = (PRead)(void*)GetProcAddress(m, ps.ACLineStatus == 1 ? "PowerReadACValueIndex" : "PowerReadDCValueIndex");
    if (!get || !rd) return on = false;
    static const GUID sub = {0x7516b95f, 0xf776, 0x4464, {0x8c, 0x53, 0x06, 0x16, 0x7f, 0x40, 0xcc, 0x99}};    // display
    static const GUID adapt = {0xfbd9aa66, 0x9553, 0x4097, {0xba, 0x44, 0xed, 0x6e, 0x9d, 0x65, 0xea, 0xb8}};  // adaptive brightness
    GUID* sch = nullptr; DWORD v = 0; on = false;
    if (get(nullptr, &sch) == ERROR_SUCCESS && sch) { on = rd(nullptr, sch, &sub, &adapt, &v) == ERROR_SUCCESS && v != 0; LocalFree(sch); }
    return on;
}
// Only with adaptive brightness on can a change come from the light sensor; without it, every change is a key (or Windows' slider) and shows the card.
// With it on: the bar is parked and watched, and its show is the "key" signal; until the hook has seen it once, every change shows the card, as before.
static bool BriGateOn() { return AdaptiveBrightnessOn() && g_osdParked && g_osdHookWnd && g_osdHookSeen; }
static void OsdRecover() {   // at start, before anything else touches the bar: one a Knob that didn't get to clean up left parked or hidden
    HWND w = OsdFind(); if (!w) return;
    RECT r; OsdRect(w, r);
    LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
    if (OsdParkedAt(r) || (ex & WS_EX_TRANSPARENT)) {   // parked (the original style is unknown after a crash: only the two bits Knob adds come off)
        SetWindowLongPtrW(w, GWL_EXSTYLE, ex & ~(LONG_PTR)(WS_EX_LAYERED | WS_EX_TRANSPARENT));
        SetWindowPos(w, nullptr, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        ShowWindow(w, SW_SHOWNOACTIVATE);
        LogLine(L"APP", L"Windows' bar left parked by an earlier Knob: given back");
    } else if (IsIconic(w)) {   // only minimized, by 1.44.151-155: back to normal, hidden until the shell shows it
        WINDOWPLACEMENT wp = {sizeof(wp)}; if (GetWindowPlacement(w, &wp)) { wp.showCmd = SW_SHOWNOACTIVATE; SetWindowPlacement(w, &wp); }
        ShowWindow(w, SW_HIDE);
        LogLine(L"APP", L"Windows' bar left minimized by an earlier Knob: given back");
    } else if (!IsWindowVisible(w)) {   // hidden by 1.44.156-161: shown again while the shell keeps it cloaked, so it stays out of sight until the shell shows it
        DWORD cloaked = 0; DwmGetWindowAttribute(w, 14, &cloaked, sizeof(cloaked));
        if (cloaked) { ShowWindow(w, SW_SHOWNA); LogLine(L"APP", L"Windows' bar left hidden by an earlier Knob: given back"); }
    }
}
static void OsdParkSync() {
    static bool checked = false;
    if (!checked) { checked = true; OsdRecover(); }   // once, at start
    if (g_osdReplace) OsdEnsure(); else OsdUnpark();
}
static BOOL CALLBACK PopOtherEnum(HWND w, LPARAM l) {   // another tool's own indicator (G-Helper's mute, keyboard light and colour popups): always-on-top, visible, its window
    if (w == g_pop || !IsWindowVisible(w) || !(GetWindowLongW(w, GWL_EXSTYLE) & WS_EX_TOPMOST)) return TRUE;
    DWORD pid = 0; GetWindowThreadProcessId(w, &pid); if (!pid) return TRUE;
    static std::map<DWORD, bool> known;
    auto it = known.find(pid); bool is;
    if (it != known.end()) is = it->second;
    else {
        is = false; HANDLE ph = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (ph) { wchar_t path[MAX_PATH] = {}; DWORD n = MAX_PATH; if (QueryFullProcessImageNameW(ph, 0, path, &n)) { std::wstring p = path; for (auto& c : p) c = towlower(c); is = p.size() >= 11 && p.compare(p.size() - 11, 11, L"ghelper.exe") == 0; } CloseHandle(ph); }
        known[pid] = is;
    }
    if (is) *(HWND*)l = w;   // top to bottom: the last one found is the lowest
    return TRUE;
}
static HWND PopAbove() {   // where the flyout goes in the stack: on top of everything, except just under G-Helper's indicators while they are up
    static DWORD at = 0; static HWND cached = HWND_TOPMOST;
    DWORD now = GetTickCount();
    if (now - at > 150) { at = now; HWND low = nullptr; EnumWindows(PopOtherEnum, (LPARAM)&low); cached = low ? low : HWND_TOPMOST; }
    return cached;
}
static void PopRaise() {
    if (!g_pop || !g_popShown) return;
    SetWindowPos(g_pop, PopAbove(), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}
static int PopFixedLift() {   // bottom flyouts rest a fixed distance up, clear of where Windows' own volume bar appears
    if (g_osdReplace) return 0;   // Knob replaces that bar: nothing to keep clear of, so they sit down by the taskbar
    return (int)std::max<long>(0, g_popAt.y + g_popH - (g_popWa.bottom - (int)S(84)));
}
// Solid: the flyout is a layered window drawn with its own see-through pixels (UpdateLayeredWindow), so its corners can be any shape and the
// island can grow inside a window that never changes size; see-through pixels let clicks pass. Glass keeps an ordinary window (the blur needs it).
static POINT g_popCur{}; static float g_popFade = 1;
// A flyout that's already up and changes size (a longer speaker name, a toggle after the speaker card) grows or shrinks
// smoothly instead of jumping: the window is redrawn at each in-between size, easing in and out.
static bool g_popRs = false; static int g_popRsW0, g_popRsH0, g_popRsW1, g_popRsH1, g_popRsMs = 300; static LONGLONG g_popRsQ0 = 0;
static POINT PopAnchor(int w, int h) {   // where a flyout of this size rests on its screen
    const RECT& wa = g_popWa; int mH = (int)S(24), mB = (int)S(44);   // rests low; it only rises above Windows' own volume or brightness bar while that bar is up
    int x = g_fPos == 1 || g_fPos == 4 ? wa.left + mH : g_fPos == 2 || g_fPos == 5 ? wa.right - mH - w : wa.left + (wa.right - wa.left - w) / 2;
    int sh = (g_popKind == POP_LOCK || g_popKind == POP_DEV || g_popKind == POP_LVL) && g_fPos < 3 ? h / 2 : 0;   // the small cards (level, lock keys, speaker) sit lower by half their height
    int y = g_fPos >= 3 ? wa.top + mH : wa.bottom - mB - h + sh;
    return POINT{x, y};
}
static void PopResizeStep() {
    float t = std::min(1.f, QpcSince(g_popRsQ0) * 1000.f / std::max(1, g_popRsMs));
    float e = t < 0.5f ? 4 * t * t * t : 1 - powf(-2 * t + 2, 3) / 2;   // eases in and out
    g_popW = (int)lroundf(g_popRsW0 + (g_popRsW1 - g_popRsW0) * e); g_popH = (int)lroundf(g_popRsH0 + (g_popRsH1 - g_popRsH0) * e);
    if (t >= 1) { g_popW = g_popRsW1; g_popH = g_popRsH1; g_popRs = false; }
    g_popAt = PopAnchor(g_popW, g_popH);
    g_popCur = POINT{g_popAt.x, g_popAt.y + (int)lroundf(g_popSlide * (1 - g_popFade)) - g_popLift - (int)lroundf(PopMediaLift())};
}
static void VolCardULW();
static void PopULW() {
    if (!g_cvPop.dib || !g_pop) return;
    HDC sdc = GetDC(nullptr), mdc = CreateCompatibleDC(sdc); HGDIOBJ old = SelectObject(mdc, g_cvPop.dib);
    POINT dst = g_popCur, src = {0, 0}; SIZE sz = {g_cvPop.w, g_cvPop.h};
    BLENDFUNCTION bf = {AC_SRC_OVER, 0, (BYTE)lroundf(255 * std::max(0.f, std::min(1.f, g_popFade))), AC_SRC_ALPHA};
    UpdateLayeredWindow(g_pop, sdc, &dst, &sz, mdc, &src, 0, &bf, ULW_ALPHA);
    SelectObject(mdc, old); DeleteDC(mdc); ReleaseDC(nullptr, sdc);
    VolCardULW();
}
static void PopBarFill(Graphics& gg, RectF tr, float f, Color pc) {   // the media flyout's bar: the colour lightened toward white (brightest at the end), with a faint glow
    if (f <= 0) return;
    RectF pr(tr.X, tr.Y, std::max(tr.Height, tr.Width * std::min(1.f, f)), tr.Height);
    auto tint = [&](float t, BYTE al) { return Color(al, (BYTE)(pc.GetR() + (255 - pc.GetR()) * t), (BYTE)(pc.GetG() + (255 - pc.GetG()) * t), (BYTE)(pc.GetB() + (255 - pc.GetB()) * t)); };
    for (int gl = 2; gl >= 1; gl--) { float gx = S(1.5f) * gl; FillRound(gg, Color(gl == 2 ? 14 : 26, pc.GetR(), pc.GetG(), pc.GetB()), RectF(pr.X - gx, pr.Y - gx, pr.Width + 2 * gx, pr.Height + 2 * gx), pr.Height / 2 + gx); }
    LinearGradientBrush lb(PointF(pr.X - 1, 0), PointF(pr.X + pr.Width + 1, 0), tint(0.3f, 255), tint(0.7f, 255));
    GraphicsPath pp2; AddRound(pp2, pr, pr.Height / 2); gg.FillPath(&lb, &pp2);
}
// The icon moves with the level instead of jumping a key step at a time: its own level glides to the new one (about 60 ms), so the waves
// fade in and out and the sun grows and turns smoothly. Mute is the one state change with its own motion: the cross draws in while the
// waves fold back into the speaker, and the reverse on unmute.
static DWORD g_lvlMuteT = 0; static const int LVL_MUTE_MS = 260;
static DWORD g_lvlMuteT2() { return g_lvlMuteT; }
static bool g_lvlLastBri = false, g_lvlLastMute = false; static int g_lvlLastPct = -1;
static float g_lvlIconF = -1, g_lvlIconTo = 0; static LONGLONG g_lvlIconQ = 0;   // the icon's own level, where it's gliding to, when it last moved
static void LevelNoteVisual(bool bri, int pct, bool mute) {   // a new level for the card
    { DWORD now = GetTickCount(); if (g_osdBarT && now - g_osdBarT <= 3000) g_osdBarT = now; }   // keys still going: Windows' bar stays up with them
    if (g_lvlLastPct >= 0 && bri == g_lvlLastBri && mute != g_lvlLastMute) g_lvlMuteT = GetTickCount();
    if (bri != g_lvlLastBri) g_lvlIconF = -1;   // another card: its icon starts where its level is
    g_lvlLastBri = bri; g_lvlLastPct = pct; g_lvlLastMute = mute;
}
static float LvlPhase(DWORD t0, int ms) { if (!t0) return 1.f; int el = (int)(GetTickCount() - t0); return el <= 0 ? 0.f : std::min(1.f, el / (float)ms); }
static bool LevelReacting() { return LvlPhase(g_lvlMuteT, LVL_MUTE_MS) < 1 || (g_lvlIconF >= 0 && fabsf(g_lvlIconF - g_lvlIconTo) > 0.002f); }
static float LevelIconStep(float to, bool snap) {   // the icon's level this frame
    LARGE_INTEGER q, fq; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&fq);
    g_lvlIconTo = to;
    if (snap || g_lvlIconF < 0) g_lvlIconF = to;
    else { float dt = std::min(0.1f, (float)(q.QuadPart - g_lvlIconQ) / (float)fq.QuadPart); g_lvlIconF += (to - g_lvlIconF) * (1 - expf(-dt / 0.06f)); if (fabsf(to - g_lvlIconF) < 0.002f) g_lvlIconF = to; }
    g_lvlIconQ = q.QuadPart;
    return g_lvlIconF;
}
static void LevelIcon(Graphics& g, bool bri, bool mute, float f, float size, Color c, float cx, float cy) {   // the card's icon, drawn for the exact level:
    // the speaker's three waves fill in one after another as the volume rises; the sun grows, turns and its rays lengthen with the brightness.
    // Same 20-unit grid and 1.5 stroke as Knob's other icons, so it sits with them.
    float k = size / 20.f; f = std::max(0.f, std::min(1.f, f));
    GraphicsState st = g.Save();
    g.SetSmoothingMode(SmoothingModeAntiAlias); g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.TranslateTransform(cx - 10 * k, cy - 10 * k); g.ScaleTransform(k, k);
    auto pen = [&](Pen& p, float a) { a = std::max(0.f, std::min(1.f, a)); p.SetColor(Color((BYTE)(c.GetA() * a), c.GetR(), c.GetG(), c.GetB())); p.SetWidth(1.5f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound); p.SetLineJoin(LineJoinRound); };
    if (bri) {
        float r = 2.3f + 1.2f * f, r0 = r + 2.4f, len = 0.4f + 2.2f * f, spin = f * 3.14159265f / 2;   // the rays stand clear of the disc, and the sun turns as it brightens
        { Pen p(c); pen(p, 1); g.DrawEllipse(&p, 10 - r, 10 - r, 2 * r, 2 * r); }
        Pen p(c); pen(p, (140 + 115 * f) / 255.f);
        for (int i = 0; i < 8; i++) { float a = i * 3.14159265f / 4 + spin, ca = cosf(a), sa = sinf(a); g.DrawLine(&p, 10 + ca * r0, 10 + sa * r0, 10 + ca * (r0 + len), 10 + sa * (r0 + len)); }
    } else {
        float mt = LvlPhase(g_lvlMuteT, LVL_MUTE_MS), me = mt * mt * (3 - 2 * mt);
        float cross = mute ? me : 1 - me, waves = mute ? 1 - me : me;   // the cross draws in as the waves fold away, and back
        GraphicsPath body; body.AddLine(2.5f, 7.5f, 5.0f, 7.5f); body.AddLine(5.0f, 7.5f, 9.0f, 4.0f); body.AddLine(9.0f, 4.0f, 9.0f, 16.0f); body.AddLine(9.0f, 16.0f, 5.0f, 12.5f); body.AddLine(5.0f, 12.5f, 2.5f, 12.5f); body.CloseFigure();
        { Pen p(c); pen(p, 1); g.DrawPath(&p, &body); }
        if (cross > 0.01f) {   // one stroke, then the other, from the centre out
            Pen p(c); pen(p, 1);
            float a = std::min(1.f, cross * 2), b = std::max(0.f, cross * 2 - 1);
            g.DrawLine(&p, 14.5f - 2 * a, 10 - 2 * a, 14.5f + 2 * a, 10 + 2 * a);
            if (b > 0) g.DrawLine(&p, 14.5f + 2 * b, 10 - 2 * b, 14.5f - 2 * b, 10 + 2 * b);
        }
        if (waves > 0.01f) {
            const float rad[3] = {3.2f, 6.0f, 8.8f}, half[3] = {44, 42, 38};
            for (int i = 0; i < 3; i++) {   // each wave fades in across its third of the range
                float a = std::max(0.f, std::min(1.f, f * 3 - i));
                if (a <= 0.01f) continue;
                float rr = rad[i] * (0.55f + 0.45f * waves);
                Pen p(c); pen(p, a * waves);
                g.DrawArc(&p, RectF(9.5f - rr, 10 - rr, 2 * rr, 2 * rr), -half[i], 2 * half[i]);
            }
        }
    }
    g.Restore(st);
}
// The card's entrance, while it slides in: the bar fills from empty to the level, so the speaker's waves come in one after another and
// the sun opens up and turns; the icon pops in with a little overshoot; the volume's number counts up with the bar. About 0.4 s.
static DWORD g_lvlEnterT0 = 0;
static const int LVL_ENTER_MS = 420;   // the longest it can be
static int g_lvlEnterMs = 200;   // as long as the card's own slide in, so the bar fills while the card comes in, not after
static bool LevelEntering() { return g_lvlEnterT0 && (int)(GetTickCount() - g_lvlEnterT0) < g_lvlEnterMs; }
static bool LevelReacting();
static DWORD g_lvlMuteT2();
static bool LevelMoving() {   // anything moving inside the level card, plus a last frame after it, so it always ends drawn at its final state
    DWORD now = GetTickCount();
    auto within = [&](DWORD t0, int ms) { return t0 && (int)(now - t0) < ms + 40; };
    return LevelEntering() || LevelReacting() || within(g_lvlEnterT0, g_lvlEnterMs) || within(g_lvlMuteT2(), 260);
}
static void DrawSmallCard(Graphics& g, int kind, float W, float H, Color bg) {   // the speaker card or the lock keys, on the flyout or beside the media flyout; bg: what it sits on
    Font fLock(g_famSemi, S(13.5f), FontStyleBold, UnitPixel);
    if (kind == POP_DEV) {   // a speaker card: its icon, its name, its battery when it reports one
        float lx0 = g_fPill ? S(16) : S(14);
        DrawDevIcon(g, g_popDevIcon, lx0 + S(10), H / 2, T.t1, 20);
        float tx = lx0 + S(20) + (g_fPill ? S(10) : S(11)), tw = W - tx - (g_fPill ? S(20) : S(18));
        Font fSm(g_famText, S(12), FontStyleRegular, UnitPixel);
        std::wstring pt = g_popDevBatt >= 0 ? std::to_wstring(g_popDevBatt) + (g_popDevWarn ? L"% battery" : L"%") : L"";
        float bw = pt.empty() ? 0.f : S(10) + S(17) + S(5) + TextW(g, pt.c_str(), &fSm);
        float nw = std::min(tw - bw, TextW(g, g_popDevName.c_str(), &fLock) + S(2));
        float x0 = g_fPill ? tx : tx + (tw - nw - bw) / 2;   // a pill reads from its icon on; the card centres
        { StringFormat sf; sf.SetTrimming(StringTrimmingEllipsisCharacter); sf.SetFormatFlags(StringFormatFlagsNoWrap); SolidBrush b(T.t1);
          g.DrawString(g_popDevName.c_str(), -1, &fLock, RectF(x0, (H - S(20)) / 2, nw, S(20)), &sf, &b); }
        if (!pt.empty()) {   // the panel's battery: outline, tip, fill by the percent; red at 15% or lower
            Color bc = g_popDevBatt <= 15 || g_popDevWarn ? Color(255, 226, 74, 63) : T.t2;
            float bx0 = x0 + nw + S(10), bh = S(8), by0 = H / 2 - bh / 2, bwid = S(15);
            Pen bp(bc, S(1.2f)); GraphicsPath bpth; AddRound(bpth, RectF(bx0, by0, bwid, bh), S(2.2f)); g.DrawPath(&bp, &bpth);
            SolidBrush tip(bc); g.FillRectangle(&tip, bx0 + bwid + S(1), H / 2 - S(1.8f), S(1.5f), S(3.6f));
            float fw = std::max(S(1.5f), (bwid - S(3.2f)) * g_popDevBatt / 100.f); FillRound(g, bc, RectF(bx0 + S(1.6f), by0 + S(1.6f), fw, bh - S(3.2f)), S(1));
            Text(g, pt.c_str(), &fSm, bc, RectF(bx0 + S(17) + S(5), H / 2 - S(9), S(90), S(18)));
        }
    } else if (kind == POP_LOCK) {   // lock keys: the lock closes or opens, the words change, the bar grows or shrinks
        float sp = std::max(0.4f, std::min(1.f, g_fAnimMs / 500.f)), t = QpcSince(g_popLockQ0);   // sp: follows the Animation time; the clock is high resolution so frames stay even
        bool still = g_fAnimMs == 0;
        auto easeOut = [](float x) { x = std::max(0.f, std::min(1.f, x)); return 1 - powf(1 - x, 3); };
        float ks = still ? 1 : easeOut(t / (0.2f * sp)), kt = still ? 1 : easeOut(t / (0.16f * sp)), kb = still ? 1 : easeOut(t / (0.2f * sp));
        bool on = g_popLockOn;
        float lxI = g_fPill ? S(16) : S(14);
        if (g_popLockKey == 4) {   // the mic, 20 x 22 units: a slash draws across it when it turns off and pulls back when it turns on
            float u = S(1), lx = lxI, ly = (H - S(22)) / 2;
            Color mc = g_fPill && !on ? Color(255, 232, 80, 68) : T.t1;   // a pill: the mic turns red while it's off
            FillRound(g, mc, RectF(lx + 6.5f * u, ly + 1 * u, 7 * u, 12 * u), 3.5f * u);
            Pen mp(mc, S(1.8f)); mp.SetStartCap(LineCapRound); mp.SetEndCap(LineCapRound);
            g.DrawArc(&mp, lx + 3 * u, ly + 3.5f * u, 14 * u, 13 * u, 0, 180);
            g.DrawLine(&mp, lx + 10 * u, ly + 16.5f * u, lx + 10 * u, ly + 20.5f * u);
            g.DrawLine(&mp, lx + 6.5f * u, ly + 20.5f * u, lx + 13.5f * u, ly + 20.5f * u);
            float sl = on ? 1 - ks : ks;   // how much of the slash is drawn
            if (sl > 0.01f) {
                PointF a(lx + 2.5f * u, ly + 1.5f * u), b(lx + 2.5f * u + 15 * u * sl, ly + 1.5f * u + 19 * u * sl);
                Pen gap(bg, S(4.6f)); gap.SetStartCap(LineCapRound); gap.SetEndCap(LineCapRound);
                g.DrawLine(&gap, a, b); g.DrawLine(&mp, a, b);
            }
        } else {   // the lock, 20 x 22 units
            float u = S(1), lx = lxI, ly = (H - S(22)) / 2;
            float openA = on ? 25 * (1 - ks) : 25 * ks;   // degrees the shackle is turned open
            GraphicsState st = g.Save();
            Matrix mx; mx.Translate(lx + 14 * u, ly + 10 * u); mx.Rotate(openA); mx.Translate(-14 * u, -10 * u + (openA > 0.5f ? -u * openA / 25 : 0)); g.MultiplyTransform(&mx);
            Pen sp(T.t1, S(1.8f)); sp.SetStartCap(LineCapRound); sp.SetEndCap(LineCapRound);
            GraphicsPath sh; sh.AddLine(6 * u, 10 * u, 6 * u, 7 * u); sh.AddArc(6 * u, 3 * u, 8 * u, 8 * u, 180, 180); sh.AddLine(14 * u, 7 * u, 14 * u, 10 * u);
            g.DrawPath(&sp, &sh);
            g.Restore(st);
            FillRound(g, T.t1, RectF(lx + 3.5f * u, ly + 10 * u, 13 * u, 10 * u), 2.6f * u);
            SolidBrush hole(bg);
            g.FillEllipse(&hole, lx + 8.6f * u, ly + 13.6f * u, 2.8f * u, 2.8f * u);
        }
        int k = std::max(0, std::min(4, g_popLockKey));
        const wchar_t* now = on ? LOCK_TXT[k][1] : LOCK_TXT[k][2], *was = on ? LOCK_TXT[k][2] : LOCK_TXT[k][1];
        float tx = lxI + S(20) + (g_fPill ? S(10) : S(11)), tw = W - tx - (g_fPill ? S(20) : S(18)), ty = g_fPill ? (H - S(20)) / 2 + S(1) : (H - S(24)) / 2;
        auto word = [&](const wchar_t* s, float alpha, float dy) {
            if (alpha <= 0.01f) return;
            StringFormat sf; sf.SetAlignment(g_fPill ? StringAlignmentNear : StringAlignmentCenter); SolidBrush b(WithAlpha(T.t1, (int)(T.t1.GetA() * alpha)));
            g.DrawString(s, -1, &fLock, RectF(tx, ty + dy - S(1), tw, S(20)), &sf, &b);
        };
        word(was, 1 - std::min(1.f, kt * 2), 0); word(now, std::max(0.f, kt * 2 - 1), 0);   // the old words fade out, then the new ones fade in; nothing moves
        if (g_fPill) return;   // a pill: the words say it, no bar under them
        float bw0 = on ? S(36) : S(60), bw1 = on ? S(60) : S(36), bwv = bw0 + (bw1 - bw0) * kb;
        Color off = WithAlpha(T.t3, T.t3.GetA() / 2), onc = T.accent;
        Color from = on ? off : onc, to = on ? onc : off;
        auto lerp = [&](int a2, int b2) { return (BYTE)(a2 + (b2 - a2) * kb); };
        Color bc(lerp(from.GetA(), to.GetA()), lerp(from.GetR(), to.GetR()), lerp(from.GetG(), to.GetG()), lerp(from.GetB(), to.GetB()));
        FillRound(g, bc, RectF(tx + (tw - bwv) / 2, ty + S(21), bwv, S(3)), S(1.5f));
    }
}
static void DrawLevelCard(Graphics& g, float W, float H) {   // the volume or brightness card: an icon that follows the level, the bar, and the volume's number
    const float pad = S(16), gap = S(14);
    int el = g_lvlEnterT0 ? (int)(GetTickCount() - g_lvlEnterT0) : LVL_ENTER_MS;
    float et = g_lvlEnterMs <= 0 ? 1.f : std::max(0.f, std::min(1.f, el / (float)g_lvlEnterMs));
    (void)et;
    const float fill = 1;   // the card comes in with its bar already at the level, like Windows' own; only the card itself slides and fades in
    float lvl = std::max(0.f, std::min(100.f, g_lvlShown));
    LevelIcon(g, g_popLvlBri, g_popLvlMute, LevelIconStep(lvl / 100.f, el < g_lvlEnterMs), S(20), T.t2, pad + S(10), H / 2);   // a new card starts at its level; after that the icon glides
    Font fSm(g_famText, S(12), FontStyleRegular, UnitPixel), fNum(g_famSemi, S(13), FontStyleRegular, UnitPixel);
    float num = g_popLvlBri ? 0.f : TextW(g, L"100", &fNum);   // a column as wide as "100", ending where the right margin starts
    float padR = g_popLvlBri ? pad + S(3) : pad;   // the sun's rays don't reach the edge of its box: the bar stops as far from the right as the rays sit from the left
    float bx = pad + S(20) + gap, bw = std::max(S(20), W - padR - bx - (num > 0 ? num + gap : 0));
    if (num > 0) {   // the volume as a number, centred in its column so both sides of it stay even (brightness goes by eye)
        StringFormat sf; sf.SetAlignment(StringAlignmentCenter); sf.SetLineAlignment(StringAlignmentCenter); sf.SetFormatFlags(StringFormatFlagsNoWrap);
        std::wstring t = g_popLvlMute ? L"Mute" : std::to_wstring((int)lround(std::max(0, std::min(100, g_popLvlPct)) * fill));   // counts up with the bar
        float cx = W - pad - num / 2;
        SolidBrush b(T.t2); g.DrawString(t.c_str(), -1, &fNum, RectF(cx - S(30), 0, S(60), H), &sf, &b);
    }
    float cy = H / 2;
    if (!g_popLvlName.empty()) {   // which screen, small, over the bar
        StringFormat sf; sf.SetTrimming(StringTrimmingEllipsisCharacter); sf.SetFormatFlags(StringFormatFlagsNoWrap); SolidBrush b(T.t2);
        g.DrawString(g_popLvlName.c_str(), -1, &fSm, RectF(bx - S(1), H / 2 - S(17), bw + S(2), S(16)), &sf, &b);
        cy = H / 2 + S(7);
    }
    float th = S(3.5f), v = lvl / 100.f * fill;
    RectF tr(bx, cy - th / 2, bw, th);   // the media flyout's bar: its track, the accent lightened toward white
    g_lvlBar = tr;
    FillRound(g, T.track, tr, th / 2);
    if (!g_popLvlMute) PopBarFill(g, tr, v, T.accent);
}
// "Mic muted": while the default microphone is muted, a red badge on Knob's tray icon and/or a small pill at the top of the main
// screen (click-through, always on top). Both follow the mute from anywhere: Knob, the Mic key, a headset button, Windows' settings.
static HWND g_micPill = nullptr; static Canvas g_cvMic;
static void UpdateTrayIcon(); static void UpdateTrayTip();
static POINT g_micAt{}; static SIZE g_micSz{}; static int g_micDir = 0; static float g_micK = 0, g_micK0 = 0; static LONGLONG g_micT0 = 0; static bool g_micTbp = false;   // the pill's spot and size; coming in (1) or going (-1); how far in
static void MicPillPlace() {   // the pill at k (0 gone .. 1 there)
    if (!g_micPill) return;
    int w = g_micSz.cx, h = g_micSz.cy; if (w <= 0 || h <= 0) return;
    float k = std::max(0.f, std::min(1.f, g_micK));
    auto io = [](float t) { t = std::max(0.f, std::min(1.f, t)); return t < 0.5f ? 4 * t * t * t : 1 - powf(-2 * t + 2, 3) / 2; };
    // two steps, one after the other (going runs them backwards): first the round spot comes down from above the screen's edge,
    // fading in and growing a little (60% to full size); then, the main part, it opens out into the pill
    const float SPLIT = 0.4f;
    float p = io(k / SPLIT), e = io((k - SPLIT) / (1 - SPLIT));
    float cw = h + (w - h) * e, x0 = (w - cw) / 2;
    float sc = 0.6f + 0.4f * p;   // the spot's size while it slides
    POINT at = {g_micAt.x, g_micAt.y - (LONG)lroundf((1 - p) * (h + S(14)))};   // from fully above the edge of the screen
    HDC sdc = GetDC(nullptr); void* bits = nullptr; HBITMAP dib = CanvasFor(g_cvMic, sdc, w, h, &bits);
    if (dib) {
        Gdiplus::Bitmap canvas(w, h, w * 4, PixelFormat32bppPARGB, (BYTE*)bits); Graphics g(&canvas);
        g.SetSmoothingMode(SmoothingModeAntiAlias); g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit); g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetCompositingMode(CompositingModeSourceCopy); { SolidBrush clr(Color(0, 0, 0, 0)); g.FillRectangle(&clr, 0, 0, w, h); }
        g.SetCompositingMode(CompositingModeSourceOver);
        if (sc < 0.999f) { g.TranslateTransform(w / 2.f, h / 2.f); g.ScaleTransform(sc, sc); g.TranslateTransform(-w / 2.f, -h / 2.f); }
        RectF pill(x0, 0, cw, (REAL)h);
        FillRound(g, T.dark ? Color(235, 22, 22, 22) : Color(240, 243, 243, 243), pill, h / 2.f);
        float icx = w / 2.f + (S(12) + S(8) - w / 2.f) * e;   // the icon: centred in the round spot, then at its place on the left
        Icon(g, "micOff", S(16), Color(255, 232, 64, 52), icx, h / 2.f);
        float ta = std::max(0.f, std::min(1.f, (e - 0.55f) / 0.45f));   // the words, once the pill has room for them
        if (ta > 0.01f) {
            Font f(g_famSemi, S(12.5f), FontStyleRegular, UnitPixel);
            GraphicsPath clip; AddRound(clip, pill, h / 2.f); g.SetClip(&clip);
            Color tc = T.t1; Text(g, L"Mic off", &f, Color((BYTE)(tc.GetA() * ta), tc.GetR(), tc.GetG(), tc.GetB()), RectF(S(12) + S(16) + S(7) + (1 - ta) * S(4), 0, (REAL)w, (REAL)h));
            g.ResetClip();
        }
    }
    if (dib) {
        HDC mdc = CreateCompatibleDC(sdc); HGDIOBJ old = SelectObject(mdc, dib);
        POINT src = {0, 0}; BLENDFUNCTION bf = {AC_SRC_OVER, 0, (BYTE)lroundf(255 * p), AC_SRC_ALPHA};   // fades with the slide
        UpdateLayeredWindow(g_micPill, sdc, &at, &g_micSz, mdc, &src, 0, &bf, ULW_ALPHA);
        SelectObject(mdc, old); DeleteDC(mdc);
    }
    ReleaseDC(nullptr, sdc);
}
static LRESULT CALLBACK MicPillProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TIMER && wp == 1) {
        int ms = std::max(1, std::min(420, (g_fAnimMs + 60) * 3 / 2));   // the same both ways; two steps, so a little longer than one slide
        LARGE_INTEGER q, fq; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&fq);   // exact time, not the 16 ms tick, so every frame lands where it should
        float t = std::min(1.f, (float)((q.QuadPart - g_micT0) * 1000.0 / fq.QuadPart) / ms);
        g_micK = g_micDir > 0 ? g_micK0 + (1 - g_micK0) * t : g_micK0 * (1 - t);
        MicPillPlace();
        if (t >= 1) { KillTimer(h, 1); if (g_micDir < 0) ShowWindow(h, SW_HIDE); g_micDir = 0; if (g_micTbp) { timeEndPeriod(1); g_micTbp = false; } }
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}
static void MicPillTick() {   // start the animation: fine timer ticks (1 ms) only while it runs
    LARGE_INTEGER q; QueryPerformanceCounter(&q); g_micT0 = q.QuadPart;
    if (!g_micTbp) { timeBeginPeriod(1); g_micTbp = true; }
    SetTimer(g_micPill, 1, 4, nullptr);
}
static void MicPillShow(bool on) {
    if (!on) {   // folds back into the round spot and fades, from wherever it is
        if (!g_micPill || !IsWindowVisible(g_micPill) || g_micDir == -1) return;
        if (g_fAnimMs <= 0) { g_micK = 0; ShowWindow(g_micPill, SW_HIDE); return; }
        g_micDir = -1; g_micK0 = g_micK; MicPillTick(); return;
    }
    if (!g_micPill) {
        WNDCLASSW wc = {}; wc.lpfnWndProc = MicPillProc; wc.hInstance = g_inst; wc.lpszClassName = L"KnobMicPill"; RegisterClassW(&wc);
        g_micPill = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, L"KnobMicPill", L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, g_inst, nullptr);
        if (!g_micPill) return;
    }
    Font f(g_famSemi, S(12.5f), FontStyleRegular, UnitPixel);
    int h = (int)S(30), w = (int)(S(12) + S(16) + S(7) + MeasureW(L"Mic off", &f) + S(14));
    MONITORINFO mi = {sizeof(mi)}; GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
    g_micAt = {(mi.rcWork.left + mi.rcWork.right - w) / 2, mi.rcWork.top + (int)S(8)};   // top centre of the main screen, like a privacy dot
    g_micSz = {w, h};
    bool shown = IsWindowVisible(g_micPill) && g_micDir != -1;
    if (shown || g_fAnimMs <= 0) { if (!shown) g_micK = 1; MicPillPlace(); }   // already up (a redraw, a theme change): in place
    else { g_micDir = 1; g_micK0 = IsWindowVisible(g_micPill) ? g_micK : 0; MicPillPlace(); MicPillTick(); }   // opens out
    SetWindowPos(g_micPill, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}
static void MicIndSync(bool force) {
    int d = -1; for (int i = 0; i < (int)g_in.size(); i++) if (g_in[i].isDefault) d = i;
    bool m = d >= 0 && g_in[d].mute;
    if (m == g_micMutedNow && !force) return;
    g_micMutedNow = m;
    if (g_nid.hWnd) { UpdateTrayIcon(); UpdateTrayTip(); }
    MicPillShow(m && (g_micInd & 2));
}
static void VolCardRedraw();
static void LevelSetFrom(float x) {   // a click or drag on the card's bar: that level at once
    float f = std::max(0.f, std::min(1.f, (x - g_lvlBar.X) / std::max(1.f, g_lvlBar.Width)));
    int pct = (int)lround(f * 100);
    g_popLvlPct = pct; g_lvlShown = (float)pct;
    if (!g_popLvlBri) {
        int di = DefaultOut(); if (di < 0) return;
        if (g_out[di].mute && g_out[di].vol) { g_out[di].vol->SetMute(FALSE, nullptr); g_out[di].mute = FALSE; }
        g_popLvlMute = false; g_volOwnT = GetTickCount();
        SetEndpointLevel(g_out[di], f);   // the tray tip follows on mouse-up
    } else {
        bool all = g_popLvlName.empty() || g_popLvlName == L"All screens";
        for (int i = 0; i < (int)g_mons.size(); i++)
            if (g_mons[i].ok && (all || g_mons[i].name == g_popLvlName)) { g_mons[i].pct = pct; MonSet(i, 0, pct); }
        if (g_visible) InvalidateRect(g_hwnd, nullptr, FALSE);
    }
}
static int LevelCardW() {
    Font fNum(g_famSemi, S(13), FontStyleRegular, UnitPixel);
    float inner = S(101) + MeasureW(L"100", &fNum) + S(14);   // (the slider 23 px shorter: the card 10% shorter than it was)   // the volume's slider and number column; brightness has the same length, its slider takes the number's space
    return (int)(S(16) + S(20) + S(14) + inner + S(16));   // one length for both cards (a long screen name is cut short)
}
// The volume card beside the media flyout: while a song plays, a volume change shows the media flyout and this card just above it
// (below it when flyouts sit at the top). Its own small window, so the media flyout stays exactly as it is.
static HWND g_vc = nullptr; static Canvas g_cvVc; static int g_vcKind = POP_LVL;   // which small card sits beside the media flyout
// The card has its own slide and fade, a moment after the media flyout's on the way in and a moment before it on the way out.
static bool g_vcOn = false; static int g_vcDir = 0; static DWORD g_vcT0 = 0; static float g_vcK = 0;   // up; arriving 1 / leaving -1; when its slide starts; 0..1 of the way in
static const int VC_DELAY = 70;   // the small gap between the two
static int VcDur() { return std::max(0, std::min(400, g_fAnimMs)); }
static void PopPlace(bool atRest, float k);
static int LevelCardW();
static void SmallCardSize(int kind, int& w, int& hh) {   // the speaker card, the lock keys, the volume or brightness card
    if (kind == POP_LVL) {   // icon, the bar (with the screen's name over it when there are several), the number
        w = LevelCardW(); hh = (int)S(g_fPill ? 40 : 48);
    }
    else if (kind == POP_DEV) {   // the lock-key card's size rules: icon, then the name (and battery) centred
        Font fLock(g_famSemi, S(13.5f), FontStyleBold, UnitPixel), fSm(g_famText, S(12), FontStyleRegular, UnitPixel);
        float tw = std::min(S(260), MeasureW(g_popDevName.c_str(), &fLock)) + (g_popDevBatt >= 0 ? S(10) + S(17) + S(5) + MeasureW((std::to_wstring(g_popDevBatt) + (g_popDevWarn ? L"% battery" : L"%")).c_str(), &fSm) : 0.f);
        if (g_fPill) { w = (int)(S(16) + S(20) + S(10) + tw + S(20)); hh = (int)S(40); return; }   // a pill hugs its words
        tw = std::max(S(60), tw) + S(4);
        w = (int)(S(14) + S(20) + S(11) + tw + S(18)); hh = (int)S(48);
    }
    else {
        int k = std::max(0, std::min(4, g_popLockKey));
        Font fLock(g_famSemi, S(13.5f), FontStyleBold, UnitPixel);
        float tw = std::max(MeasureW(LOCK_TXT[k][1], &fLock), MeasureW(LOCK_TXT[k][2], &fLock)) + S(4);   // as long as the longer words, so on and off are the same size
        if (g_fPill) { w = (int)(S(16) + S(20) + S(10) + tw + S(20)); hh = (int)S(40); return; }
        tw = std::max(S(60), tw);
        w = (int)(S(14) + S(20) + S(11) + tw + S(18)); hh = (int)S(48);
    }
}
static Gdiplus::Bitmap* g_vcOld = nullptr; static DWORD g_vcXfT0 = 0; static int g_vcXfW0 = 0, g_vcXfW1 = 0, g_vcShownKey = -1;   // the card beside the media flyout changing to another small card
static void VolCardHide() {   // at once (the media flyout is gone or replaced)
    g_vcShownKey = -1; delete g_vcOld; g_vcOld = nullptr;
    g_vcOn = false; g_vcDir = 0; g_vcK = 0; g_lvlDrag = g_lvlHot = false;
    if (g_vc && IsWindowVisible(g_vc)) ShowWindow(g_vc, SW_HIDE);
    if (g_hwnd) KillTimer(g_hwnd, TIMER_VCANIM);
}
static void VolCardLeave(bool keepLift) {   // slides out (the media flyout stays where it is)
    if (!g_vcOn) return;
    float d = (float)std::max(1, VcDur());
    g_vcDir = -1; g_vcT0 = GetTickCount() - (DWORD)lroundf(d * (1 - cbrtf(std::max(0.f, std::min(1.f, g_vcK)))));   // from where it is now
    SetTimer(g_hwnd, TIMER_VCANIM, 8, nullptr);
}
static void VolCardULW() {   // the card follows the media flyout: same slide, same fade, so the two come and go as one
    if (!g_vcOn || !g_vc || !g_cvVc.dib) return;
    HDC sdc = GetDC(nullptr), mdc = CreateCompatibleDC(sdc); HGDIOBJ old = SelectObject(mdc, g_cvVc.dib);
    int w = g_cvVc.w, h = g_cvVc.h;
    int restY = g_popBottom ? g_popAt.y - g_popLift + g_popH - h + h / 2 : g_popAt.y - g_popLift;   // always the card's own spot by the screen edge: at the bottom the media flyout rises above it, at the top it moves down below it
    POINT dst = {g_popAt.x + (g_popW - w) / 2, restY + (int)lroundf(g_popSlide * (1 - g_vcK))}, src = {0, 0}; SIZE sz = {w, h};
    BLENDFUNCTION bf = {AC_SRC_OVER, 0, (BYTE)lroundf(255 * std::max(0.f, std::min(1.f, g_vcK))), AC_SRC_ALPHA};
    UpdateLayeredWindow(g_vc, sdc, &dst, &sz, mdc, &src, 0, &bf, ULW_ALPHA);
    SelectObject(mdc, old); DeleteDC(mdc); ReleaseDC(nullptr, sdc);
    if (!IsWindowVisible(g_vc)) SetWindowPos(g_vc, PopAbove(), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);   // under G-Helper's indicators, like the flyout
}
static void LevelNoteChange();
static void LevelBesideShow();
static void VolCardRedraw() { if (g_vcOn) LevelBesideShow(); }
static LRESULT CALLBACK VcProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {   // the card beside the media flyout: its bar can be clicked or dragged; the mouse on it keeps the flyout up
    float x = (float)GET_X_LPARAM(lp), y = (float)GET_Y_LPARAM(lp);
    RectF hit = g_vcKind == POP_LVL ? RectF(g_lvlBar.X - S(6), g_lvlBar.Y - S(12), g_lvlBar.Width + S(12), g_lvlBar.Height + S(24)) : RectF();   // only the level card has a bar
    switch (msg) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        if (!g_popHover) { g_popHover = true; TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, h, 0}; TrackMouseEvent(&tme); }
        if (g_lvlDrag) { LevelSetFrom(x); VolCardRedraw(); return 0; }
        bool hot = InRect(hit, x, y); if (hot != g_lvlHot) { g_lvlHot = hot; VolCardRedraw(); }
        return 0;
    }
    case WM_MOUSELEAVE:
        g_popHover = false; g_lvlHot = false;
        if (g_popHideAt) g_popHideAt = std::max(g_popHideAt, GetTickCount() + 1200);
        VolCardRedraw(); return 0;
    case WM_LBUTTONDOWN:
        if (InRect(hit, x, y)) { g_lvlDrag = true; SetCapture(h); KillTimer(g_hwnd, TIMER_LVLANIM); LevelSetFrom(x); VolCardRedraw(); }
        return 0;
    case WM_LBUTTONUP: if (g_lvlDrag) { g_lvlDrag = false; ReleaseCapture(); VolCardRedraw(); UpdateTrayTip(); } return 0;
    case WM_CAPTURECHANGED: if (g_lvlDrag && (HWND)lp != h) g_lvlDrag = false; return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}
static void VolCardShow() {
    if (!g_osdReplace) return;   // the switch in Settings is off
    int di = DefaultOut(); if (di < 0 || !g_pop) return;
    OsdEnsure();
    bool wasUp = g_vcOn && g_vcDir != -1 && g_vcKind == POP_LVL && !g_popLvlBri;   // the volume card was already beside it
    g_vcKind = POP_LVL;
    g_popLvlBri = false; g_popLvlName.clear(); g_popLvlMute = g_out[di].mute != 0; g_popLvlPct = (int)lround(g_out[di].level * 100);
    LevelNoteChange();
    LevelNoteVisual(false, g_popLvlPct, g_popLvlMute); if (!wasUp) g_lvlMuteT = 0;   // a card just arriving has its entrance instead
    g_lvlShown = (float)g_popLvlPct;   // the level at once, as Windows moves it
    LevelBesideShow();
}
static float VcXfK() { return g_vcOld && g_vcXfT0 ? std::min(1.f, (GetTickCount() - g_vcXfT0) / (float)std::max(1, g_fXfMs)) : 1.f; }
static void LevelBesideShow() {   // the small card beside the media flyout (volume or brightness, the lock keys, the speaker), as g_vcKind says
    if (!g_pop) return;
    if (!g_vc) {
        static bool reg = false;
        if (!reg) { WNDCLASSW wc = {}; wc.lpfnWndProc = VcProc; wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.hInstance = g_inst; wc.lpszClassName = L"KnobVolCard"; RegisterClassW(&wc); reg = true; }
        g_vc = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"KnobVolCard", L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, g_inst, nullptr);
        if (!g_vc) return;
    }
    int w1 = 0, h = 0; SmallCardSize(g_vcKind, w1, h);
    Color bg = T.dark ? Color(255, 22, 22, 22) : Color(255, 243, 243, 243);   // the media flyout's own background
    int key = g_vcKind * 2 + (g_vcKind == POP_LVL && g_popLvlBri ? 1 : 0);   // which card: volume and brightness count as two (a crossfade between them)
    if (g_vcOn && g_vcDir != -1 && key != g_vcShownKey && g_fXfOn && g_fXfMs > 0 && g_cvVc.bits && g_cvVc.w > 0) {   // another small card takes this one's place: the old one fades out while the new one fades in, and the card grows or shrinks between them
        float k0 = VcXfK(); int wNow = g_vcXfW0 + (int)lroundf((g_vcXfW1 - g_vcXfW0) * k0);   // turning again mid-change: from the size it has now
        delete g_vcOld; g_vcOld = new Gdiplus::Bitmap(g_cvVc.w, g_cvVc.h, PixelFormat32bppPARGB);
        BitmapData bd; Rect rc(0, 0, g_cvVc.w, g_cvVc.h);
        if (g_vcOld->LockBits(&rc, ImageLockModeWrite, PixelFormat32bppPARGB, &bd) == Ok) {
            for (int y = 0; y < g_cvVc.h; y++) memcpy((BYTE*)bd.Scan0 + y * bd.Stride, (BYTE*)g_cvVc.bits + (size_t)y * g_cvVc.w * 4, (size_t)g_cvVc.w * 4);
            g_vcOld->UnlockBits(&bd);
            g_vcXfT0 = GetTickCount(); g_vcXfW0 = wNow; SetTimer(g_hwnd, TIMER_VCANIM, 8, nullptr);   // drawn each step until it ends, whoever asked for the change
        } else { delete g_vcOld; g_vcOld = nullptr; }
    }
    g_vcShownKey = key;
    g_vcXfW1 = w1;
    float k = VcXfK(); k = k * k * (3 - 2 * k);
    if (k >= 1 && g_vcOld) { delete g_vcOld; g_vcOld = nullptr; }
    int w = g_vcOld ? g_vcXfW0 + (int)lroundf((w1 - g_vcXfW0) * k) : w1;
    HDC sdc = GetDC(nullptr);
    void* bits = nullptr; HBITMAP dib = CanvasFor(g_cvVc, sdc, w, h, &bits);
    ReleaseDC(nullptr, sdc);
    if (!dib) return;
    {
        Gdiplus::Bitmap canvas(w, h, w * 4, PixelFormat32bppPARGB, (BYTE*)bits);
        Graphics g(&canvas);
        g.SetSmoothingMode(SmoothingModeAntiAlias); g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit); g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetCompositingMode(CompositingModeSourceCopy); { SolidBrush clr(Color(0, 0, 0, 0)); g.FillRectangle(&clr, 0, 0, w, h); }
        g.SetCompositingMode(CompositingModeSourceOver);
        float vr = g_fPill ? h / 2.f : S(POP_RAD);   // pills: a true capsule
        FillRound(g, bg, RectF(0, 0, (REAL)w, (REAL)h), vr);
        auto content = [&](Graphics& gg, float cw) { if (g_vcKind == POP_LVL) DrawLevelCard(gg, cw, (float)h); else DrawSmallCard(gg, g_vcKind, cw, (float)h, bg); };
        if (!g_vcOld) content(g, (float)w);
        else {   // mid-change: both pictures centred in the card, clipped to its shape
            GraphicsPath clip; AddRound(clip, RectF(0, 0, (REAL)w, (REAL)h), vr); g.SetClip(&clip);
            DrawFaded(g, g_vcOld, RectF((w - g_vcOld->GetWidth()) / 2.f, 0, (REAL)g_vcOld->GetWidth(), (REAL)h), 1 - k);
            Gdiplus::Bitmap nb(w1, h, PixelFormat32bppPARGB);
            { Graphics gn(&nb); gn.SetSmoothingMode(SmoothingModeAntiAlias); gn.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit); gn.SetPixelOffsetMode(PixelOffsetModeHalf);
              FillRound(gn, bg, RectF(0, 0, (REAL)w1, (REAL)h), vr); content(gn, (float)w1); }
            DrawFaded(g, &nb, RectF((w - w1) / 2.f, 0, (REAL)w1, (REAL)h), k);
            g.ResetClip();
            if (g_vcKind == POP_LVL) g_lvlBar.X += (w - w1) / 2.f;   // the bar's click area where it is drawn now
        }
    }
    if (!g_vcOn || g_vcDir == -1) {   // arriving: a moment after the media flyout when that is arriving too
        DWORD now = GetTickCount(); float d = (float)std::max(1, VcDur());
        bool fresh = !g_vcOn;
        g_vcOn = true; g_vcDir = 1;
        if (fresh) { g_vcK = 0; g_vcT0 = now + (g_popDir == 1 ? VC_DELAY : 0); g_lvlEnterT0 = g_vcT0; g_lvlEnterMs = VcDur(); g_lvlShown = (float)g_popLvlPct; }   // its entrance starts as it slides in, and takes as long
        else g_vcT0 = now - (DWORD)lroundf(d * (1 - cbrtf(std::max(0.f, 1 - g_vcK))));   // it was leaving: turn back from where it is
        SetTimer(g_hwnd, TIMER_VCANIM, 8, nullptr);
    }
    VolCardULW();
}
static void VolCardTick() {
    DWORD now = GetTickCount(); float d = (float)std::max(1, VcDur()); bool busy = false;
    if (g_vcDir != 0) {
        int el = (int)(now - g_vcT0); float t = el <= 0 ? 0.f : std::min(1.f, el / d);
        if (VcDur() == 0) t = 1;
        if (g_vcDir == 1) { g_vcK = 1 - powf(1 - t, 3); if (t >= 1) g_vcDir = 0; }   // arriving eases out, leaving eases in, like the flyout
        else { g_vcK = 1 - t * t * t; if (t >= 1) { g_vcDir = 0; g_vcOn = false; g_vcK = 0; if (g_vc) ShowWindow(g_vc, SW_HIDE); } }
        busy = busy || g_vcDir != 0;
    }
    if (g_vcOn && (g_vcOld || (g_vcKind == POP_LVL && LevelMoving()) || (g_vcKind == POP_LOCK && now - g_popLockT0 < 450))) { LevelBesideShow(); busy = true; }   // the entrance, or the lock turning: drawn again each step
    else if (g_vcOn) VolCardULW();
    if (!busy) KillTimer(g_hwnd, TIMER_VCANIM);
}
static void PopRedraw() {   // the flyout's picture changed
    if (!g_pop || !g_popShown) return;
    HDC dc = GetDC(g_pop); PopRender(dc); ReleaseDC(g_pop, dc);
    PopULW();
}
static void PopPlace(bool atRest, float k) {   // k 0..1 of the way in
    int dx = 0, dy = (int)lroundf(g_popSlide * (1 - k));
    g_popCur = POINT{g_popAt.x + dx, g_popAt.y + dy - g_popLift - (int)lroundf(PopMediaLift())}; g_popFade = k;
        SetWindowPos(g_pop, PopAbove(), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        if (g_cvPop.dib && g_cvPop.w == g_popW && g_cvPop.h == g_popH) PopULW(); else PopRedraw();   // sliding and fading only move the picture that's there
}
static void PopTimer() {
    int ms = g_popRs || g_popXf || g_popDir != 0 || (g_popKind == POP_LOCK && GetTickCount() - g_popLockT0 < 450) || g_popDrag >= 0 || PopIslandMoving() || (g_popKind == POP_LVL && LevelMoving()) || (g_popKind == POP_NEXT && NextBgFading()) ? 8 : PopLive() ? 33 : 100;   // resting: a cheap look every 100 ms (time to go, the next second of the song); it redraws only when something changed
    SetTimer(g_pop, 1, ms, nullptr);
}
static void VolCardHide();
static void PopEnd() {   // gone: let go of what only the flyout needed
    KillTimer(g_pop, 1); VolCardHide();
    if (g_tbp) { timeEndPeriod(1); g_tbp = false; }
    KLog(L"FLY", L"gone kind=%d", g_popKind);
    ShowWindow(g_pop, SW_HIDE);
    g_popShown = false; g_popDir = 0; g_popList = false; g_popHot = -1; g_popDrag = -1; g_popTry = false; g_popHover = false;
    if (g_popLv) { g_popLv = false; LevelsStop(); }
    PopXfEnd();
    CanvasFree(g_cvPop);
}
static void PopHide() {
    if (!g_popShown || g_popDir == -1) return;
    if (PopDur() == 0) { PopEnd(); return; }
    KLog(L"FLY", L"hide kind=%d lift=%d", g_popKind, g_popLift);
    g_popDir = -1; g_popT0 = GetTickCount(); PopTimer();
}
static void PopArm() {   // how long it stays: the setting, longer while the mouse is on it; media can stay until closed
    int ms = g_popKind == POP_LOCK || g_popKind == POP_DEV || g_popKind == POP_LVL ? std::max(100, std::min(60000, g_lkStayMs)) : std::max(0, std::min(60000, g_fStayMs));   // the small cards share one time
    if (g_popKind == POP_DEV && g_popDevWarn) ms = std::max(ms, 5000);   // a low battery shouldn't go by unnoticed
    if (!ms && g_popKind != POP_MEDIA) ms = 2000;
    g_popHideAt = ms ? GetTickCount() + ms : 0;
}
static LRESULT CALLBACK PopProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
static void PopApplyStyle() {   // the flyouts are always Solid: a layered window drawn with its own see-through pixels, any shape
    static int lastKey = -1; static HWND lastWnd = nullptr; int key = T.dark ? 2 : 0;
    if (lastWnd == g_pop && lastKey == key) return;   // nothing about the look changed since the last time
    lastWnd = g_pop; lastKey = key;
    LONG ex = GetWindowLongW(g_pop, GWL_EXSTYLE);
    int none = 1; DwmSetWindowAttribute(g_pop, 38, &none, sizeof(none));
    SetAccent(g_pop, 0, 0);
    SetWindowRgn(g_pop, nullptr, FALSE); g_popRgnK = RECT{}; g_popRgnR = -1;
    if (!(ex & WS_EX_LAYERED)) SetWindowLongW(g_pop, GWL_EXSTYLE, ex | WS_EX_LAYERED);
    MARGINS mg = {0, 0, 0, 0}; DwmExtendFrameIntoClientArea(g_pop, &mg);
    BOOL dark = T.dark; DwmSetWindowAttribute(g_pop, 20, &dark, sizeof(dark));
    DWORD pref = 1; DwmSetWindowAttribute(g_pop, 33, &pref, sizeof(pref));   // Knob shapes it itself (Windows only rounds by 8 px)
    COLORREF bc = 0xFFFFFFFE; DwmSetWindowAttribute(g_pop, 34, &bc, sizeof(bc));
}
static void PopShow(int kind) {
    g_crumb = "PopShow";
    if ((kind == POP_MEDIA || kind == POP_NEXT) && !MediaCur() && !g_popTry) return;
    if (FullscreenBusy() && kind != POP_LVL) return;   // a game or full-screen video: no flyouts, except the volume and brightness card
    if (kind == POP_LVL && FullscreenBusy()) {   // what's in front, once per full-screen app: to see why a card might not show over it
        static HWND seen = nullptr; HWND fg = GetForegroundWindow();
        if (fg && fg != seen) {
            seen = fg; wchar_t cls[96] = {}; GetClassNameW(fg, cls, 96);
            QUERY_USER_NOTIFICATION_STATE q = QUNS_ACCEPTS_NOTIFICATIONS; SHQueryUserNotificationState(&q);
            DWORD pid = 0; GetWindowThreadProcessId(fg, &pid); wchar_t exe[MAX_PATH] = L"?"; HANDLE ph = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (ph) { DWORD n = MAX_PATH; if (QueryFullProcessImageNameW(ph, 0, exe, &n)) { const wchar_t* b = wcsrchr(exe, L'\\'); if (b) memmove(exe, b + 1, (wcslen(b + 1) + 1) * sizeof(wchar_t)); } CloseHandle(ph); }
            DWORD band = 0; typedef BOOL (WINAPI* PGB)(HWND, DWORD*); static PGB gb = (PGB)(void*)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetWindowBand"); if (gb) gb(fg, &band);
            LogLine(L"APP", (L"level card over a full-screen app: " + std::wstring(exe) + L" (" + cls + L"), state " + std::to_wstring((int)q) + L", topmost " + ((GetWindowLongW(fg, GWL_EXSTYLE) & WS_EX_TOPMOST) ? L"yes" : L"no") + L", band " + std::to_wstring(band)).c_str());
        }
    }
#ifdef KNOB_DEMO
    if (g_demo && !g_cover) {   // demo: a cover like the design's, so the layouts can be compared side by side
        g_cover = new Gdiplus::Bitmap(128, 128, PixelFormat32bppPARGB); g_coverGen++;
        { Graphics cg(g_cover); cg.SetSmoothingMode(SmoothingModeAntiAlias);
          LinearGradientBrush lb(PointF(0, 0), PointF(128, 128), Color(255, 0x1c, 0x24, 0x33), Color(255, 0xe8, 0x94, 0x4f)); Color cs[3] = {Color(255, 0x1c, 0x24, 0x33), Color(255, 0xb8, 0x57, 0x3a), Color(255, 0xe8, 0x94, 0x4f)}; REAL ps[3] = {0, .65f, 1}; lb.SetInterpolationColors(cs, ps, 3); cg.FillRectangle(&lb, 0, 0, 128, 128);
          auto spot = [&](float x, float y, float r, Color c) { GraphicsPath p; p.AddEllipse(x - r, y - r, 2 * r, 2 * r); PathGradientBrush pg(&p); pg.SetCenterColor(c); Color o(0, c.GetR(), c.GetG(), c.GetB()); int n = 1; pg.SetSurroundColors(&o, &n); cg.FillPath(&pg, &p); };
          spot(38, 32, 48, Color(255, 0xf7, 0xc2, 0x7a)); spot(96, 90, 40, Color(200, 0x7a, 0x2e, 0x2e)); }
        CoverColours(); BuildGlows();
    }
#endif
    if (!g_pop) {
        WNDCLASSW wc = {}; wc.lpfnWndProc = PopProc; wc.hInstance = g_inst; wc.lpszClassName = L"KnobPop"; wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        g_pop = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED, L"KnobPop", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, g_inst, nullptr);
        if (!g_pop) return;
    }
    bool wasShown = g_popShown && g_popDir != -1, sameKind = wasShown && g_popKind == kind;
    if (wasShown && !sameKind && g_popKind == POP_MEDIA && kind == POP_NEXT) return;   // the media flyout is up: it shows the new song itself
    if (wasShown && (g_popKind == POP_MEDIA || g_popKind == POP_NEXT) && (kind == POP_LOCK || kind == POP_DEV || kind == POP_LVL)) {
        g_vcKind = kind; LevelBesideShow(); PopArm(); SetTimer(g_hwnd, TIMER_VCANIM, 8, nullptr); return;   // the media flyout or Up next stays as it is; the small card comes in beside it, where the volume card goes
    }
    if (wasShown && !sameKind && (kind == POP_MEDIA || kind == POP_NEXT || g_popKind == POP_MEDIA || g_popKind == POP_NEXT)) {
        PopEnd(); wasShown = sameKind = false;   // only the small cards (toggles, speaker, volume, brightness) turn into one another; the media flyout and Up next come and go on their own
    }
    if (kind != POP_MEDIA && g_vcOn) VolCardHide();   // another card takes the media flyout's place: the card under it goes with it
    PopApplyStyle();
    HMONITOR hm;
    if (g_fScreen == 1) { POINT pt; GetCursorPos(&pt); hm = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST); }
    else if (g_fScreen == 2) hm = MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY);
    else hm = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    UINT dx = 96, dy = 96; GetDpiForMonitor(hm, MDT_EFFECTIVE_DPI, &dx, &dy);
    if (!g_visible && !g_set) ApplyDpi((int)dx);   // the panel and Settings keep their own size while open; every flyout, with or without them, is drawn at that same size
    MONITORINFO mi = {sizeof(mi)}; GetMonitorInfoW(hm, &mi);
    RECT wa = mi.rcWork;
    int w = (int)S(kind == POP_MEDIA ? 437 : 380), hh = 0;   // the media flyout is 15% longer than Up next and the lock keys
    if (kind == POP_MEDIA) { static const int lh[6] = {158, 160, 136, 136, 142, 58}; hh = (int)S(lh[std::max(0, std::min(5, g_fLayout))]); }   // the island's window is its opened size; the pill sits inside it
    else if (kind == POP_NEXT) hh = (int)S(56);
    else SmallCardSize(kind, w, hh);   // the small cards: the same size on the flyout and beside the media flyout
    if (wasShown && !sameKind) KLog(L"FLY", L"kind swap %d -> %d while %s (size %dx%d -> %dx%d)", g_popKind, kind, g_popDir == 1 ? L"arriving" : g_popDir == -1 ? L"leaving" : L"resting", g_popW, g_popH, w, hh);
    bool lvlSwap = g_lvlSwap && sameKind && kind == POP_LVL; g_lvlSwap = false;
    if (wasShown && g_fXfOn && g_fXfMs > 0 && (!(sameKind && kind != POP_DEV) || lvlSwap) && !(kind == POP_MEDIA && g_fLayout == FL_ISLAND) && g_cvPop.bits && g_cvPop.w > 0 && g_cvPop.h > 0) {
        // something else takes the card's place: keep its current picture to fade out (a toggle or the media flyout updating itself doesn't)
        delete g_popOld; g_popOld = new Gdiplus::Bitmap(g_cvPop.w, g_cvPop.h, PixelFormat32bppPARGB);
        BitmapData bd; Rect rc(0, 0, g_cvPop.w, g_cvPop.h);
        if (g_popOld->LockBits(&rc, ImageLockModeWrite, PixelFormat32bppPARGB, &bd) == Ok) {
            for (int y = 0; y < g_cvPop.h; y++) memcpy((BYTE*)bd.Scan0 + y * bd.Stride, (BYTE*)g_cvPop.bits + (size_t)y * g_cvPop.w * 4, (size_t)g_cvPop.w * 4);
            g_popOld->UnlockBits(&bd);
            g_popXf = true; g_popXfMs = g_fXfMs; { LARGE_INTEGER n; QueryPerformanceCounter(&n); g_popXfQ0 = n.QuadPart; }
            if (!g_tbp) { timeBeginPeriod(1); g_tbp = true; }
        } else PopXfEnd();
    }
    g_popKind = kind;
    bool top = g_fPos >= 3;
    g_popWa = wa; g_popSlide = (int)S(20) * (top ? -1 : 1); g_popBottom = !top;
    if (wasShown && g_fXfOn && g_fXfMs > 0 && (w != g_popW || hh != g_popH) && !(kind == POP_MEDIA && g_fLayout == FL_ISLAND)) {   // already up: grow or shrink to the new size
        g_popRs = true; g_popRsW0 = g_popW; g_popRsH0 = g_popH; g_popRsW1 = w; g_popRsH1 = hh;
        g_popRsMs = g_fXfMs; { LARGE_INTEGER n; QueryPerformanceCounter(&n); g_popRsQ0 = n.QuadPart; }   // its own time in Settings › Flyouts
        if (!g_tbp) { timeBeginPeriod(1); g_tbp = true; }   // finer timer ticks so the change in size isn't stepped
    } else { g_popRs = false; g_popW = w; g_popH = hh; }
    g_popAt = PopAnchor(g_popW, g_popH);
    int x = g_popAt.x, y = g_popAt.y;
    if (!wasShown) { g_isK = 0; g_isLast = 0; }
    if (!wasShown) { g_popLift = 0; if (g_popBottom) g_popLift = PopFixedLift(); }   // already there when the flyout opens: just sit above it
    if (!sameKind) { g_popList = false; g_popHot = -1; }
    { float rad; RectF box = PopBox(rad); PopSetRgn(box, rad); }   // the shape is in place before the window shows or changes size: Glass drew its blur square (or in the last flyout's shape) until the first paint
    KLog(L"FLY", L"show kind=%d %s size=%dx%d at=%d,%d lift=%d pos=%d screen=%d work=%ld..%ld dpi=%u", kind, wasShown ? (sameKind ? L"refresh" : L"swap") : L"new", w, hh, x, y, g_popLift, g_fPos, g_fScreen, wa.top, wa.bottom, dx);
    if (kind == POP_MEDIA && (g_fGlow == 3 || g_fGlow == 4) && !g_popLv) { g_popLv = true; LevelsStart(); }
    if ((kind != POP_MEDIA || !(g_fGlow == 3 || g_fGlow == 4)) && g_popLv) { g_popLv = false; LevelsStop(); }
    PopArm();
    if (wasShown) { if (g_popDir == 0) PopPlace(true, 1); }
    else {
        g_popShown = true;
        if (PopDur() > 0) { g_popDir = 1; g_popT0 = GetTickCount(); PopPlace(true, 0); }
        else { g_popDir = 0; PopPlace(true, 1); }
        ShowWindow(g_pop, SW_SHOWNOACTIVATE);
    }
    PopTimer();
    PopRedraw();
}
static DWORD g_lvlLastT = 0; static bool g_lvlFast = false;   // a new level while the last glide is still running (a held key, a drag): follow it at once
static void LevelNoteChange() { DWORD now = GetTickCount(); g_lvlFast = g_lvlLastT && now - g_lvlLastT < 250; g_lvlLastT = now; }
static bool LevelCardUp() { return (g_vcOn && g_vcKind == POP_LVL) || (g_popShown && g_popDir != -1 && g_popKind == POP_LVL); }
static void LevelGlide(bool wasUp) {   // a new card starts at its level; one that's up glides there (a short timer, only while it moves)
    LevelNoteChange();
    if (!wasUp) { g_lvlShown = (float)g_popLvlPct; g_lvlEnterT0 = GetTickCount(); g_lvlEnterMs = std::max(0, std::min(200, g_fAnimMs)); return; }   // a fresh card: its entrance, as long as its slide (PopDur for the small cards)
    g_lvlShown = (float)g_popLvlPct;   // a card that's up shows the new level at once, exactly as Windows moves it (a held key repeats faster than any glide)
}
static void OsdEnsure();
static void PopLevel(bool bri, int pct, bool mute, const std::wstring& name) {   // the level card: refreshed in place while it's up
    OsdEnsure();
    if (!g_osdReplace) return;   // the switch in Settings: Knob's volume and brightness cards are off
    bool cardUp = LevelCardUp(), up = cardUp && g_popLvlBri == bri;
    bool smallUp = (g_vcOn && g_vcDir != -1) || (g_popShown && g_popDir != -1 && (g_popKind == POP_LOCK || g_popKind == POP_DEV || g_popKind == POP_LVL));   // a small card is up: this one takes its place by crossfade, with no entrance of its own
    g_lvlSwap = cardUp && !up && !(g_vcOn && g_vcKind == POP_LVL);   // volume <-> brightness on a card that's up: the card's picture crossfades, like the other small cards
    g_popLvlBri = bri; g_popLvlPct = pct; g_popLvlMute = mute; g_popLvlName = name;
    LevelGlide(cardUp || smallUp);
    LevelNoteVisual(bri, pct, mute); if (!up) g_lvlMuteT = 0;   // the mute motion only on a card that was already showing
    if (g_popShown && g_popDir != -1 && (g_popKind == POP_MEDIA || g_popKind == POP_NEXT)) { g_vcKind = POP_LVL; LevelBesideShow(); PopArm(); SetTimer(g_hwnd, TIMER_VCANIM, 8, nullptr); return; }   // the media flyout or Up next is up: it stays, the card goes with it
    if (up && g_popShown && g_popKind == POP_LVL && g_popDir != -1) { PopArm(); PopRedraw(); return; }   // already up: just the new level and a fresh stay time, no full re-show (a held key sends 30 a second)
    PopShow(POP_LVL);
}
static int g_volSig = -1; static bool g_volEarly = false;   // the main speaker's last level and mute (set right after the speakers load); a change in Knob's first 5 s
static void PopVolumeChanged(bool own) {   // the volume moved outside the panel (a key, a Knob shortcut, the tray wheel, Windows' slider): the volume card
    DWORD now = GetTickCount();
    if (g_panelVolT && now - g_panelVolT < 1200) return;   // it was Knob's own panel that moved it
    if (g_lvlDrag) return;   // the card's own bar is being dragged: Windows' answer lags behind the mouse
    own = own || (g_volOwnT && now - g_volOwnT < 1200);
    MSess* ms = MediaCur();
    if (g_popMedia && ms && ms->status == 4 && !g_volEarly) {   // a song is playing: the media flyout, and the volume card with it
        KLog(L"FLY", L"volume changed -> media flyout and volume card");
        PopShow(POP_MEDIA);
        if (g_popShown && g_popKind == POP_MEDIA) { VolCardShow(); return; }
        // the media flyout stayed away (full-screen video, a game): the volume card alone
    }
    if (!own && !g_popMedia && !g_osdReplace) {   // keys and Windows' slider: with the media flyout on, or in place of Windows' bar (Knob's own shortcuts always show it, like the speaker card)
        KLog(L"FLY", L"volume changed, no card: media flyout off");
        return;
    }
    int di = DefaultOut(); if (di < 0) return;
    KLog(L"FLY", L"volume changed -> volume card");
    PopLevel(false, (int)lround(g_out[di].level * 100), g_out[di].mute != 0, L"");
}
static void PopBrightnessShortcut() {   // Knob's brightness shortcut: the card, with which screen when there are several
    int n = 0, pick = -1; POINT pt; GetCursorPos(&pt);
    for (int i = 0; i < (int)g_mons.size(); i++) if (g_mons[i].ok) { n++; if (pick < 0 || PtInRect(&g_mons[i].rc, pt)) pick = i; }
    if (pick < 0) return;
    PopLevel(true, g_mons[pick].pct, false, g_mons.size() < 2 ? L"" : n > 1 ? L"All screens" : g_mons[pick].name);
}
// The laptop's own brightness keys: Windows announces the panel's new level (WMI WmiMonitorBrightnessEvent).
// Subscribed only while the Media flyout is on (or Windows' bar is replaced) and there is a built-in screen; nothing runs in between.
struct BriSink : IWbemObjectSink {
    LONG ref = 1;
    virtual ~BriSink() {}
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&ref); }
    ULONG STDMETHODCALLTYPE Release() override { LONG r = InterlockedDecrement(&ref); if (!r) delete this; return (ULONG)r; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** pv) override {
        if (riid == IID_IUnknown || riid == IID_IWbemObjectSink) { *pv = (IWbemObjectSink*)this; AddRef(); return S_OK; }
        *pv = nullptr; return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE Indicate(LONG n, IWbemClassObject** objs) override {   // may come on any thread: only post the level
        for (LONG i = 0; i < n; i++) {
            VARIANT v; VariantInit(&v);
            if (objs[i] && SUCCEEDED(objs[i]->Get(L"Brightness", 0, &v, nullptr, nullptr))) {
                int b = v.vt == VT_UI1 ? v.bVal : v.vt == VT_I4 ? (int)v.lVal : -1;
                if (b >= 0 && g_hwnd) PostMessageW(g_hwnd, WM_APP_BRIKEY, (WPARAM)b, 0);
            }
            VariantClear(&v);
        }
        return WBEM_S_NO_ERROR;
    }
    HRESULT STDMETHODCALLTYPE SetStatus(LONG, HRESULT, BSTR, IWbemClassObject*) override { return WBEM_S_NO_ERROR; }
};
static IWbemServices* g_briSvc = nullptr; static IWbemObjectSink* g_briStub = nullptr; static BriSink* g_briSink = nullptr;
static void BriWatchStop() {
    if (g_briSvc && g_briStub) g_briSvc->CancelAsyncCall(g_briStub);
    if (g_briStub) { g_briStub->Release(); g_briStub = nullptr; }
    if (g_briSink) { g_briSink->Release(); g_briSink = nullptr; }
    if (g_briSvc) { g_briSvc->Release(); g_briSvc = nullptr; }
}
static bool g_hasInternal = false; static int g_intPct = -1;   // a built-in screen exists (known at start, before the monitor list); its last level
static void HasInternalCheck() { g_hasInternal = false; for (auto& kv : QueryDisplayNames()) for (auto& d : kv.second) if (d.internal) g_hasInternal = true; }
static HPOWERNOTIFY g_briPn = nullptr; static DWORD g_briPnT = 0;   // Windows' own "current screen brightness" setting: it changes with the laptop's keys too
static const GUID kBriNow = {0x8ffee2c6, 0x2d01, 0x46be, {0xad, 0xb9, 0x39, 0x8a, 0xdd, 0xc5, 0xb4, 0xff}};   // GUID_VIDEO_CURRENT_MONITOR_BRIGHTNESS
static void BriWatchSync() {
    static bool failed = false;
    bool anyInt = g_hasInternal || std::any_of(g_mons.begin(), g_mons.end(), [](const MonUI& m) { return m.internal; });
    bool wantPn = (g_popMedia || g_osdReplace) && !g_demo && anyInt && g_hwnd;
    if (wantPn && !g_briPn) {   // tells this window at once (with the current level, which is ignored) and then on every change
        g_briPnT = GetTickCount(); g_briPn = RegisterPowerSettingNotification(g_hwnd, &kBriNow, DEVICE_NOTIFY_WINDOW_HANDLE);
        LogLine(L"APP", g_briPn ? L"brightness keys: watching Windows' brightness setting" : L"brightness keys: Windows' brightness setting FAILED");
    } else if (!wantPn && g_briPn) { UnregisterPowerSettingNotification(g_briPn); g_briPn = nullptr; }
    bool want = (g_popMedia || g_osdReplace) && !g_demo && !failed && anyInt;
    if (want == (g_briSvc != nullptr)) return;
    if (!want) { BriWatchStop(); return; }
    IWbemLocator* loc = nullptr; IUnsecuredApartment* ua = nullptr; IUnknown* stubUnk = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator, (void**)&loc);
    if (SUCCEEDED(hr)) { BSTR ns = SysAllocString(L"ROOT\\WMI"); hr = loc->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &g_briSvc); SysFreeString(ns); loc->Release(); }
    if (SUCCEEDED(hr)) hr = CoSetProxyBlanket(g_briSvc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
    if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_UnsecuredApartment, nullptr, CLSCTX_LOCAL_SERVER, IID_IUnsecuredApartment, (void**)&ua);   // WMI calls back through it, so Knob needs no process-wide COM security
    if (SUCCEEDED(hr)) { g_briSink = new BriSink; hr = ua->CreateObjectStub(g_briSink, &stubUnk); ua->Release(); }
    if (SUCCEEDED(hr)) { hr = stubUnk->QueryInterface(IID_IWbemObjectSink, (void**)&g_briStub); stubUnk->Release(); }
    if (SUCCEEDED(hr)) {
        BSTR wql = SysAllocString(L"WQL"), q = SysAllocString(L"SELECT * FROM WmiMonitorBrightnessEvent");
        hr = g_briSvc->ExecNotificationQueryAsync(wql, q, 0, nullptr, g_briStub);
        SysFreeString(wql); SysFreeString(q);
    }
    if (FAILED(hr)) { KLog(L"FLY", L"brightness keys: WMI event FAILED (0x%08lx)", (unsigned long)hr); failed = true; BriWatchStop(); }
    else KLog(L"FLY", L"brightness keys: listening");
}
static void PopLockKey(int k, bool on) {   // a lock key changed: show the old state turning into the new one
    if (!g_popLock || !(g_lkKeys & (1 << k))) return;
    g_popLockKey = k; g_popLockOn = on; g_popLockT0 = GetTickCount(); { LARGE_INTEGER n; QueryPerformanceCounter(&n); g_popLockQ0 = n.QuadPart; }
    if (!g_tbp) { timeBeginPeriod(1); g_tbp = true; }   // finer timer ticks so the animation isn't stepped
    KLog(L"FLY", L"lock key %d %s", k, on ? L"on" : L"off");
    PopShow(POP_LOCK);
}
static void PopDevice(const std::wstring& id, bool warn) {   // the speaker changed without the panel (a shortcut, headphones in or out): which one plays now; warn: its battery is low
    for (auto& o : g_out) if (o.id == id) {
        g_popDevName = OutLabel(o); g_popDevIcon = o.icon; g_popDevBatt = o.bt ? o.battery : -1; g_popDevWarn = warn;
        KLog(L"FLY", L"%s card: %s", warn ? L"low battery" : L"speaker", g_popDevName.c_str());
        PopShow(POP_DEV);   // already up: new name, new size
        return;
    }
}
// Low battery: Bluetooth outputs that report a battery are re-read every few minutes, only while one is connected.
// Two cards: at 20% or lower, and again at 10% or lower; both warn again once the battery is back above 30%, or after the device reconnects.
static DWORD g_startTick = 0;   // when Knob started (GetTickCount counts from Windows' start)
static std::map<std::wstring, int> g_battWarned;   // physical devices (container ids) -> the lowest step already warned about (20 or 10)
static bool g_battTimer = false;
static void PopBattOther(const BtOther& b) {   // a mouse, keyboard or controller running low: the same card as for earbuds
    g_popDevName = b.name; g_popDevIcon = b.icon; g_popDevBatt = b.battery; g_popDevWarn = true;
    KLog(L"FLY", L"low battery card: %s", b.name.c_str());
    PopShow(POP_DEV);
}
static void BattCheck() {
    for (auto it = g_battWarned.begin(); it != g_battWarned.end();) {   // gone: it warns again when it comes back
        bool here = false; for (auto& o : g_out) if (o.bt && o.cont == it->first) here = true;
        for (auto& b : g_btOthers) if (b.cont == it->first) here = true;
        it = here ? std::next(it) : g_battWarned.erase(it);
    }
    if (GetTickCount() - g_startTick < 10000) return;   // just started: the timer's first look comes after this
    for (auto& o : g_out) {
        if (!o.bt || o.cont.empty() || o.battery < 0) continue;
        if (o.battery > 30) { g_battWarned.erase(o.cont); continue; }
        int step = o.battery <= 10 ? 10 : o.battery <= 20 ? 20 : 0;   // connected already below 10%: just the 10% card
        auto it = g_battWarned.find(o.cont);
        if (step && (it == g_battWarned.end() || step < it->second)) {   // its music and calls outputs are one device: one card per step
            g_battWarned[o.cont] = step;
            KLog(L"AUDIO", L"%s battery at %d%%", o.name.c_str(), o.battery);
            PopDevice(o.id, true);
            return;   // one card at a time; another device's turn comes on the next look
        }
    }
    for (auto& b : g_btOthers) {   // the same for a mouse, keyboard or controller
        if (b.battery < 0) continue;
        if (b.battery > 30) { g_battWarned.erase(b.cont); continue; }
        int step = b.battery <= 10 ? 10 : b.battery <= 20 ? 20 : 0;
        auto it = g_battWarned.find(b.cont);
        if (step && (it == g_battWarned.end() || step < it->second)) { g_battWarned[b.cont] = step; PopBattOther(b); return; }
    }
}
static void BattWatch(bool starting = false) {   // after the speakers were read: the timer runs only while a Bluetooth output is connected
    bool any = !g_btOthers.empty(); for (auto& o : g_out) if (o.bt && !o.cont.empty()) any = true;
    if (!any) { if (g_battTimer) KillTimer(g_hwnd, TIMER_BATT); g_battTimer = false; }
    else if (!g_battTimer || starting) { SetTimer(g_hwnd, TIMER_BATT, starting ? 10000 : 180000, nullptr); g_battTimer = true; }
    BattCheck();
}
static void BattTick() {   // every 3 minutes: re-read only the connected Bluetooth outputs' batteries
    SetTimer(g_hwnd, TIMER_BATT, 180000, nullptr);
    std::set<std::wstring> want; for (auto& o : g_out) if (o.bt && !o.cont.empty()) want.insert(o.cont);
    for (auto& b : g_btOthers) want.insert(b.cont);
    if (want.empty()) { KillTimer(g_hwnd, TIMER_BATT); g_battTimer = false; return; }
    RefreshBtContainers(&want);
    bool changed = false;
    for (auto& b : g_btOthers) { auto it = g_btBattery.find(b.cont); if (it != g_btBattery.end() && it->second != b.battery) { b.battery = it->second; changed = true; } }
    for (auto& o : g_out) if (o.bt && want.count(o.cont)) { auto it = g_btBattery.find(o.cont); if (it != g_btBattery.end() && it->second != o.battery) { o.battery = it->second; changed = true; } }
    if (changed) { if (g_visible) InvalidateRect(g_hwnd, nullptr, FALSE); if (g_set) InvalidateRect(g_set, nullptr, FALSE); }
    BattCheck();
}
static void PopClick(int id) {
    MSess* m = MediaCur();
    if (id == 8) { PopHide(); return; }
    if (id == 6 && g_popChipCycles) {   // slim: the next player
        if (g_ms.s.size() > 1) { int i = (g_ms.cur + 1) % (int)g_ms.s.size(); EnterCriticalSection(&g_mcs); g_mediaPick = g_ms.s[i].aumid; LeaveCriticalSection(&g_mcs); g_ms.cur = i; MediaRefresh(); }
        PopRedraw(); return;
    }
    if (id == 6) { g_popList = !g_popList; PopRedraw(); return; }
    if (id >= 100) {   // picked a player: it stays the one shown until you pick another or it closes
        int i = id - 100;
        if (i < (int)g_ms.s.size()) { EnterCriticalSection(&g_mcs); g_mediaPick = g_ms.s[i].aumid; LeaveCriticalSection(&g_mcs); g_ms.cur = i; MediaRefresh(); }
        g_popList = false; PopRedraw(); return;
    }
    g_popList = false;
    if (!m) return;
    if (id == 3) { MediaCmd(MCMD_PLAYPAUSE); m->status = m->status == 4 ? 5 : 4; g_mHold = {GetTickCount(), m->aumid, -1, -1, m->status}; }   // shown at once; the player confirms a moment later, and snapshots from before it did are kept to this, so the button settles instead of juggling
    if (id == 2) MediaCmd(MCMD_PREV);
    if (id == 4) MediaCmd(MCMD_NEXT);
    if (id == 1) { m->shuffle = !m->shuffle; MediaCmd(MCMD_SHUFFLE, m->shuffle); g_mHold = {GetTickCount(), m->aumid, m->shuffle, -1}; }
    if (id == 5) { m->repeat = (m->repeat + 1) % 3; MediaCmd(MCMD_REPEAT, m->repeat == 1 ? 2 : m->repeat == 2 ? 1 : 0); g_mHold = {GetTickCount(), m->aumid, -1, m->repeat}; }
    PopRedraw();
}
static LRESULT CALLBACK PopProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h, &ps); DWORD t0 = GetTickCount();   // the flyout draws through PopRedraw, not here
        DWORD dt = GetTickCount() - t0; if (dt > 30) KLog(L"FLY", L"slow paint: %lu ms (kind %d)", dt, g_popKind); EndPaint(h, &ps); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_TIMER: {
        DWORD now = GetTickCount();
        {   // watch for what went wrong: a window that isn't the size the flyout thinks it is, and ticks that came late
            static DWORD lastTick = 0, lastMis = 0; RECT wr; GetWindowRect(h, &wr);
            if (!g_popRs && (wr.bottom - wr.top != g_popH || wr.right - wr.left != g_popW) && now - lastMis > 500) { lastMis = now; KLog(L"FLY", L"SIZE MISMATCH window %ldx%ld, flyout %dx%d (kind %d)", wr.right - wr.left, wr.bottom - wr.top, g_popW, g_popH, g_popKind); }
            if (g_popDir != 0 && lastTick && now - lastTick > 60 && now - lastTick < 2000) KLog(L"FLY", L"hitch: %lu ms between frames while %s", now - lastTick, g_popDir == 1 ? L"arriving" : L"leaving");
            lastTick = now;
        }
        bool resizing = g_popRs || g_popXf;
        if (g_popRs) PopResizeStep();
        if (g_popDir != 0) {
            float t = std::min(1.f, (now - g_popT0) / (float)std::max(1, PopDur()));
            float k = g_popDir == 1 ? 1 - powf(1 - t, 3) : 1 - t * t * t;   // arriving eases out, leaving eases in
            PopPlace(false, k);
            if (t >= 1) { if (g_popDir == -1) { PopEnd(); return 0; } g_popDir = 0; }
        }
        if (g_popDir == 0 && !g_popHover && g_popDrag < 0 && !g_popList && g_popHideAt && (int)(now - g_popHideAt) >= 0) {
            if (g_vcOn && g_vcDir != -1 && !g_lvlDrag) { VolCardLeave(true); g_popHideAt = now + VC_DELAY; return 0; }   // the card under it goes first, then the flyout
            PopHide(); return 0;
        }
        { static DWORD lastTop = 0; if (now - lastTop > 250) { lastTop = now; SetWindowPos(h, PopAbove(), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); } }   // another always-on-top window (a player, a chat head) that was clicked after the flyout opened sits above it: take the top again
        PopTimer();
        bool tick = false;   // resting: the song's time and progress move once a second, nothing else moves by itself
        if (g_popDir == 0 && (g_popKind == POP_MEDIA || g_popKind == POP_NEXT)) { static DWORD lastSec = 0; DWORD sec = now / 1000; if (sec != lastSec) { lastSec = sec; MSess* ms = MediaCur(); tick = ms && ms->status == 4; } }
        if (g_popKind == POP_NEXT && (NextBgFading() || g_nextBgOld)) tick = true;   // Up next's background crossfading to the new song
        if (g_popKind == POP_LVL && LevelMoving()) tick = true;   // the level card's entrance, and its last frame
        if (resizing || tick || PopLive() || PopIslandMoving() || g_popDrag >= 0 || (g_popKind == POP_LOCK && now - g_popLockT0 < 450)) PopRedraw();   // sliding in or out only moves the window: its picture is already there
        return 0;
    }
    case WM_MOUSEMOVE: {
        float x = (float)GET_X_LPARAM(lp), y = (float)GET_Y_LPARAM(lp);
        if (!g_popHover) { g_popHover = true; TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, h, 0}; TrackMouseEvent(&tme); if (PopIsland()) { PopTimer(); PopRedraw(); } }   // the island opens
        if (g_popDrag == 7) {
            for (auto& ht : g_popHits) if (ht.first == 7) { RectF r = ht.second; g_popSeek = std::max(0.f, std::min(1.f, (x - r.X - S(4)) / (r.Width - S(8)))); }
            PopRedraw(); return 0;
        }
        if (g_popKind == POP_LVL) {   // the level card's bar: click or drag
            if (g_lvlDrag) { LevelSetFrom(x); PopRedraw(); return 0; }
            bool hot = InRect(RectF(g_lvlBar.X - S(6), g_lvlBar.Y - S(12), g_lvlBar.Width + S(12), g_lvlBar.Height + S(24)), x, y);
            if (hot != g_lvlHot) { g_lvlHot = hot; PopRedraw(); }
            return 0;
        }
        int hot = -1; for (auto& ht : g_popHits) if (InRect(ht.second, x, y)) hot = ht.first;
        if (hot != g_popHot) { g_popHot = hot; PopRedraw(); }
        return 0;
    }
    case WM_MOUSELEAVE:
        g_popHover = false; g_popHot = -1; if (!g_vcOn) g_lvlHot = false;
        if (g_popHideAt) g_popHideAt = std::max(g_popHideAt, GetTickCount() + 1200);   // a moment more after the mouse leaves
        PopTimer(); PopRedraw();
        return 0;
    case WM_LBUTTONDOWN: {
        float x = (float)GET_X_LPARAM(lp), y = (float)GET_Y_LPARAM(lp);
        if (g_popKind == POP_LVL) {
            if (InRect(RectF(g_lvlBar.X - S(6), g_lvlBar.Y - S(12), g_lvlBar.Width + S(12), g_lvlBar.Height + S(24)), x, y)) { g_lvlDrag = true; SetCapture(h); KillTimer(g_hwnd, TIMER_LVLANIM); LevelSetFrom(x); PopRedraw(); }
            return 0;
        }
        int hit = -1; for (auto& ht : g_popHits) if (InRect(ht.second, x, y)) hit = ht.first;
        if (hit == 7) {   // drag the progress bar to move in the song
            for (auto& ht : g_popHits) if (ht.first == 7) { RectF r = ht.second; g_popSeek = std::max(0.f, std::min(1.f, (x - r.X - S(4)) / (r.Width - S(8)))); }
            g_popDrag = 7; SetCapture(h); PopTimer(); PopRedraw(); return 0;
        }
        if (hit < 0) { if (g_popList) { g_popList = false; PopRedraw(); } return 0; }
        PopClick(hit);
        return 0;
    }
    case WM_LBUTTONUP:
        if (g_lvlDrag && g_popKind == POP_LVL) { g_lvlDrag = false; ReleaseCapture(); PopRedraw(); UpdateTrayTip(); return 0; }
        if (g_popDrag == 7) {
            g_popDrag = -1; ReleaseCapture();
            if (MSess* m = MediaCur()) {
                INT64 p = (INT64)(g_popSeek * m->end);
                MediaCmd(MCMD_SEEK, (LPARAM)(p + m->start));
                FILETIME ft; GetSystemTimeAsFileTime(&ft); m->pos = p; m->updated = ((INT64)ft.dwHighDateTime << 32) | ft.dwLowDateTime;   // stays where you let go
            }
            PopRedraw();
        }
        return 0;
    case WM_CAPTURECHANGED: if (g_popDrag >= 0 && (HWND)lp != h) g_popDrag = -1; if (g_lvlDrag && !g_vcOn && (HWND)lp != h) g_lvlDrag = false; return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}
static DWORD g_seekT = 0;   // when the position last jumped inside the same song (a seek): the pause/play blip that comes with it isn't news
static int g_flipTo = 0; static std::wstring g_flipId;   // a play/pause change that is waiting a moment to prove it's real
static void MediaApply(MediaSnap* m) {   // a new snapshot from the media thread
    g_crumb = "MediaApply";
    if (m->newCover) { delete g_cover; g_coverGen++; g_cover = m->cover; m->cover = nullptr; CoverColours(); BuildGlows(); }
    int why = m->why;
    std::wstring prevId, prevTitle; int prevSt = -1; INT64 prevPos = 0;
    if (MSess* pc = MediaCur()) { prevId = pc->aumid; prevSt = pc->status; prevTitle = pc->title; prevPos = MediaPos(*pc); }
    g_ms.s = std::move(m->s); g_ms.cur = m->cur;
    delete m->cover; delete m;
    if (g_mHold.t && GetTickCount() - g_mHold.t < 2000) { for (auto& x : g_ms.s) if (x.aumid == g_mHold.aumid) { if (g_mHold.shuffle >= 0) x.shuffle = g_mHold.shuffle != 0; if (g_mHold.repeat >= 0) x.repeat = g_mHold.repeat; if (g_mHold.status) x.status = g_mHold.status; } }
    else g_mHold.t = 0;
    if (MSess* nc = MediaCur()) {   // play or pause, from a key, a website, the player itself: the media flyout shows it
        bool flip = nc->aumid == prevId && ((prevSt == 4 && nc->status == 5) || (prevSt == 5 && nc->status == 4));
        if (nc->aumid != prevId || nc->status != prevSt) KLog(L"MEDIA", L"player%s status %d -> %d%s", nc->aumid != prevId ? L" (another one)" : L"", prevSt, nc->status, flip ? L" (play/pause)" : L"");
        if (nc->aumid == prevId && nc->title == prevTitle && nc->end > 0 && llabs(MediaPos(*nc) - prevPos) > 30000000LL) g_seekT = GetTickCount();   // the position jumped by more than 3 s: someone moved in the song
        if (flip && g_popMedia && !g_visible && GetTickCount() - g_startTick > 5000) {   // (not in Knob's first seconds)
            // a seek makes a player blink paused and playing again within a moment: wait a little and show it only if it really stayed that way
            g_flipTo = nc->status; g_flipId = nc->aumid; SetTimer(g_hwnd, TIMER_MEDIAFLIP, 600, nullptr);
        }
        if (g_flipTo && (nc->aumid != g_flipId || nc->status != g_flipTo)) { g_flipTo = 0; KillTimer(g_hwnd, TIMER_MEDIAFLIP); }   // it went back (a blip) or another player took over
    }
    if (g_ckNow) for (HWND bw : g_blackWnds) if (GetWindowLongPtrW(bw, GWLP_USERDATA) & 1) InvalidateRect(bw, nullptr, FALSE);   // the clock screen shows what's playing
    if (g_ckNow && g_clockPrev) InvalidateRect(g_clockPrev, nullptr, FALSE);
    if (why == 2 && g_popNext) PopShow(POP_NEXT);
    if (g_popShown && g_pop) { if (!MediaCur() && g_popKind != POP_LOCK && g_popKind != POP_DEV && g_popKind != POP_LVL && !g_popTry) PopHide(); else PopRedraw(); }
}
static void FlyoutKeysSync();   // listen to the keyboard only while a flyout that needs it is on

// ---------------------------------------------------------------- Party screen
// A screen of soft light that moves with the music, in the cover's colours. The light is drawn small (320 px wide)
// and blurred on the CPU, then Direct2D stretches it to the screen on the graphics card, so it stays light.
// Only exists while it's on screen: any key or mouse move fades it out and frees everything.
static const wchar_t* PARTY_LOOKS[4] = {L"Glow waves", L"Aurora", L"Light line", L"Trails"};
static HWND g_party = nullptr;
static ID2D1Factory* g_d2f = nullptr;
static ID2D1HwndRenderTarget* g_prt = nullptr;
static ID2D1Bitmap* g_pbmp = nullptr, *g_pinfo = nullptr;
static D2D1_RECT_F PartyInfoRect(float W, float H, D2D1_SIZE_F is, float sx, float sy) {   // where the song box goes
    int p = g_partyNp; bool l = p == 3 || p == 5 || p == 7, r = p == 4 || p == 6 || p == 8, t = p == 1 || p == 5 || p == 6, b = p == 2 || p == 7 || p == 8;
    float x = l ? S(36) : r ? W - S(36) - is.width : (W - is.width) / 2, y = b ? H - S(32) - is.height : t ? S(32) : (H - is.height) / 2;
    return D2D1::RectF(x + sx, y + sy, x + is.width + sx, y + is.height + sy);
}
static ID2D1SolidColorBrush* g_pline = nullptr;
// the full-resolution path: Direct3D + Direct2D 1.1, real Gaussian blur on the graphics card (the old path below is only a fallback)
static ID3D11Device* g_pd3d = nullptr; static ID2D1Factory1* g_pf1 = nullptr; static ID2D1Device* g_pdev = nullptr; static ID2D1DeviceContext* g_pdc = nullptr;
static IDXGISwapChain1* g_psc = nullptr; static ID2D1Bitmap1* g_ptarget = nullptr, *g_pmid = nullptr; static ID2D1Effect* g_pblur = nullptr; static ID2D1Effect* g_pdof[2] = {};
static ID2D1Bitmap1* g_ptrail[2] = {}; static int g_ptrailCur = 0;   // Trails: what the wave left behind, fading and rising (two, drawn one into the other)   // g_pdof: the light line's two back lines, each its own blur
static int g_pw = 0, g_ph = 0, g_pDir = 0, g_pA = 0;   // low-res size; fade direction and alpha
static DWORD g_pT0 = 0, g_pTick = 0; static POINT g_pPt;
static bool g_pvMode = false, g_pCurHid = false; static RECT g_pvMonRc = {0, 0, 0, 0};   // g_pvMode: the Party screen is a preview inside the preview panel (a click or Esc ends it, the cursor stays)
static void PvClose();
static void PvRaise();
static float g_pTime = 0; static bool g_pLive = false;   // fully started (levels on, cursor hidden)
static std::vector<float> g_pbuf;      // r g b per low-res pixel
static std::wstring g_pInfoKey;
static HMONITOR PickMonitor(const std::wstring& name) {   // "" = main screen, else the screen with that name
    if (!name.empty()) for (auto& m : g_mons) if (m.name == name && m.cloneOf < 0) return MonitorFromRect(&m.rc, MONITOR_DEFAULTTONEAREST);
    return MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
}
static void PartyGpuFree() {
    if (g_pdc) g_pdc->SetTarget(nullptr);
    if (g_pblur) { g_pblur->Release(); g_pblur = nullptr; }
    for (auto*& e : g_pdof) if (e) { e->Release(); e = nullptr; }
    for (auto*& b : g_ptrail) if (b) { b->Release(); b = nullptr; }
    if (g_pmid) { g_pmid->Release(); g_pmid = nullptr; }
    if (g_ptarget) { g_ptarget->Release(); g_ptarget = nullptr; }
    if (g_pdc) { g_pdc->Release(); g_pdc = nullptr; }
    if (g_pdev) { g_pdev->Release(); g_pdev = nullptr; }
    if (g_pf1) { g_pf1->Release(); g_pf1 = nullptr; }
    if (g_psc) { g_psc->Release(); g_psc = nullptr; }
    if (g_pd3d) { g_pd3d->Release(); g_pd3d = nullptr; }
}
static void PartyFree() {
    if (g_pinfo) { g_pinfo->Release(); g_pinfo = nullptr; }
    if (g_pline) { g_pline->Release(); g_pline = nullptr; }
    if (g_pbmp) { g_pbmp->Release(); g_pbmp = nullptr; }
    if (g_prt) { g_prt->Release(); g_prt = nullptr; }
    PartyGpuFree();
    std::vector<float>().swap(g_pbuf); g_pInfoKey.clear();
}
static std::vector<std::wstring> ScreenNames() { std::vector<std::wstring> v; for (auto& m : g_mons) if (m.cloneOf < 0 && std::find(v.begin(), v.end(), m.name) == v.end()) v.push_back(m.name); return v; }
static void PartyEnd() {
    if (!g_party || g_pDir == -1) return;
    g_pDir = -1; g_pT0 = GetTickCount();
}
static float NpScale(int sz) { return sz == 2 ? 1.8f : sz == 1 ? 1.4f : 1.f; }   // what's playing: Small, Medium, Large
static void PixelShiftAt(float w, float& dx, float& dy) {   // the slow, whole-pixel creep every always-on screen gets; never more than ~0.6% of the width
    double mn = (double)time(nullptr) / 60.0; float A = std::max(4.f, w * 0.006f);
    dx = roundf(A * (float)sin(mn * 6.2831853 / 97.0)); dy = roundf(A * (float)sin(mn * 6.2831853 / 61.0 + 1.3));
}
static void PartyInfoBitmap() {   // the cover, title and artist for the corner, drawn once per song with GDI+
    MSess* m = MediaCur();
    std::wstring key = m && g_partyInfo ? m->title + L"|" + m->artist + L"|" + m->app + (g_cover ? L"c" : L"") + std::to_wstring(g_partyNpSize) : L"";
    if (key == g_pInfoKey && (g_pinfo || key.empty())) return;
    g_pInfoKey = key;
    if (g_pinfo) { g_pinfo->Release(); g_pinfo = nullptr; }
    if (key.empty() || (!g_prt && !g_pdc)) return;
    const float f = NpScale(g_partyNpSize); auto Sf = [&](float v) { return S(v) * f; };   // Small, Medium or Large
    const int w = (int)Sf(420), h = (int)Sf(48);
    Gdiplus::Bitmap bmp(w, h, PixelFormat32bppPARGB);
    {
        Graphics g(&bmp); g.Clear(Color(0, 0, 0, 0)); g.SetSmoothingMode(SmoothingModeAntiAlias); g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        RectF cr(0, 0, Sf(48), Sf(48)); GraphicsPath p; AddRound(p, cr, Sf(8));
        if (g_cover) { g.SetClip(&p); g.SetInterpolationMode(InterpolationModeHighQualityBicubic); g.DrawImage(g_cover, cr); g.ResetClip(); }
        else { SolidBrush b(PopAcc()); g.FillPath(&b, &p); }
        Font f1(g_famSemi, Sf(14), FontStyleRegular, UnitPixel), f2(g_famText, Sf(12), FontStyleRegular, UnitPixel);
        StringFormat sf; sf.SetTrimming(StringTrimmingEllipsisCharacter); sf.SetFormatFlags(StringFormatFlagsNoWrap);
        SolidBrush b1(Color(191, 255, 255, 255)), b2(Color(134, 255, 255, 255));
        g.DrawString(m->title.c_str(), -1, &f1, RectF(Sf(60), Sf(5), w - Sf(60), Sf(20)), &sf, &b1);
        g.DrawString((m->artist + L" · " + m->app).c_str(), -1, &f2, RectF(Sf(60), Sf(25), w - Sf(60), Sf(18)), &sf, &b2);
    }
    BitmapData bd; Rect rc(0, 0, w, h);
    if (bmp.LockBits(&rc, ImageLockModeRead, PixelFormat32bppPARGB, &bd) == Ok) {
        if (g_pdc) {
            D2D1_BITMAP_PROPERTIES1 bp1 = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
            ID2D1Bitmap1* b1 = nullptr;
            if (SUCCEEDED(g_pdc->CreateBitmap(D2D1::SizeU(w, h), bd.Scan0, bd.Stride, &bp1, &b1))) g_pinfo = b1;
        } else {
            D2D1_BITMAP_PROPERTIES bp = {{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, 96, 96};
            g_prt->CreateBitmap(D2D1::SizeU(w, h), bd.Scan0, bd.Stride, bp, &g_pinfo);
        }
        bmp.UnlockBits(&bd);
    }
}
static bool PartyGpuInit(HWND hw, int w, int h) {
    typedef HRESULT (WINAPI* PFN_D3DCD)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
    typedef HRESULT (WINAPI* PFN_D2DCF)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS*, void**);
    HMODULE d3 = LoadLibraryW(L"d3d11.dll"), d2 = LoadLibraryW(L"d2d1.dll");
    if (!d3 || !d2) return false;
    PFN_D3DCD cd = (PFN_D3DCD)GetProcAddress(d3, "D3D11CreateDevice"); PFN_D2DCF cf = (PFN_D2DCF)GetProcAddress(d2, "D2D1CreateFactory");
    if (!cd || !cf) return false;
    IDXGIDevice* dxd = nullptr; IDXGIAdapter* adp = nullptr; IDXGIFactory2* fac = nullptr; IDXGISurface* surf = nullptr; bool ok = false;
    do {
        if (FAILED(cd(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &g_pd3d, nullptr, nullptr))) break;
        if (FAILED(g_pd3d->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxd))) break;
        if (FAILED(cf(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr, (void**)&g_pf1))) break;
        if (FAILED(g_pf1->CreateDevice(dxd, &g_pdev))) break;
        if (FAILED(g_pdev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &g_pdc))) break;
        if (FAILED(dxd->GetAdapter(&adp))) break;
        if (FAILED(adp->GetParent(__uuidof(IDXGIFactory2), (void**)&fac))) break;
        DXGI_SWAP_CHAIN_DESC1 sd = {}; sd.Width = w; sd.Height = h; sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM; sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.BufferCount = 2; sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;   // the plain copy model: works with the fading window
        if (FAILED(fac->CreateSwapChainForHwnd(g_pd3d, hw, &sd, nullptr, nullptr, &g_psc))) break;
        fac->MakeWindowAssociation(hw, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        if (FAILED(g_psc->GetBuffer(0, __uuidof(IDXGISurface), (void**)&surf))) break;
        D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.f, 96.f);
        if (FAILED(g_pdc->CreateBitmapFromDxgiSurface(surf, &bp, &g_ptarget))) break;
        D2D1_BITMAP_PROPERTIES1 mp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
        if (FAILED(g_pdc->CreateBitmap(D2D1::SizeU(w, h), nullptr, 0, &mp, &g_pmid))) break;
        if (FAILED(g_pdc->CreateEffect(CLSID_D2D1GaussianBlur, &g_pblur))) break;
        g_pdc->SetDpi(96.f, 96.f);
        ok = true;
    } while (0);
    if (surf) surf->Release(); if (fac) fac->Release(); if (adp) adp->Release(); if (dxd) dxd->Release();
    if (!ok) PartyGpuFree();
    return ok;
}
static void HueRot(float r, float g, float b, float deg, float& orr, float& og, float& ob) {   // rotate a colour's hue, keeping its brightness
    float mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b)), d = mx - mn, h = 0;
    if (d > 1e-4f) { if (mx == r) h = fmodf((g - b) / d, 6.f); else if (mx == g) h = (b - r) / d + 2; else h = (r - g) / d + 4; h *= 60; }
    float sat = mx > 0 ? d / mx : 0; sat = std::max(sat, 0.55f);   // grey covers would stay grey: give them some colour to play with
    h = fmodf(h + deg + 360.f, 360.f);
    float c = mx * sat, x = c * (1 - fabsf(fmodf(h / 60.f, 2.f) - 1)), m = mx - c, rr = 0, gg = 0, bb = 0;
    int k = (int)(h / 60.f);
    switch (k) { case 0: rr = c; gg = x; break; case 1: rr = x; gg = c; break; case 2: gg = c; bb = x; break; case 3: gg = x; bb = c; break; case 4: rr = x; bb = c; break; default: rr = c; bb = x; break; }
    orr = rr + m; og = gg + m; ob = bb + m;
}
static ID2D1PathGeometry* g_lineEcho[2] = {};   // the light line's two fainter lines of this frame
static void PartyFrameGpu() {   // the same looks at the screen's own resolution: shapes drawn with gradients, softened by a real Gaussian blur
    ID2D1DeviceContext* dc = g_pdc; if (!dc || !g_ptarget || !g_pmid) return;
    D2D1_SIZE_U psz = g_ptarget->GetPixelSize(); const float W = (float)psz.width, H = (float)psz.height;
    static LARGE_INTEGER q0 = {}; LARGE_INTEGER q, fq; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&fq);
    const float dt = q0.QuadPart ? std::max(0.001f, std::min(0.05f, (float)(q.QuadPart - q0.QuadPart) / (float)fq.QuadPart)) : 1 / 60.f; q0 = q;   // the real time since the last frame
    g_pTime += dt; const float t = g_pTime;
    g_palParty = true; struct PalReset { ~PalReset() { g_palParty = false; } } palReset;   // PalAt follows the Party's own colour switch for this frame
    PartyInfoBitmap();
    float sigma = 0; ID2D1PathGeometry* line = nullptr; ID2D1LinearGradientBrush* gradBr = nullptr;
    dc->SetTarget(g_pmid); dc->BeginDraw(); dc->Clear(D2D1::ColorF(0, 0, 0, 0));
    auto linGrad = [&](ID2D1GradientStopCollection* gs, float x0, float y0, float x1, float y1) { ID2D1LinearGradientBrush* br = nullptr; dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1)), gs, &br); return br; };
    if (g_partyLook == 0) {   // glow waves: a smooth wave through the levels, rising from the bottom, brighter at its base; coloured across the width like the light line
        // (it used to be 32 wide bars under a heavy blur: soft blocks, which read as a low-resolution video)
        // three layers, each following the music at its own speed (the front one at once, the back ones slower and taller), each a little further
        // along the cover's colours: they move apart and together instead of being one shape drawn three times
        const int n = 32, NL = 3; static float sm[NL][n + 1] = {};
        static const float tUp[NL] = {0.035f, 0.15f, 0.35f}, tDown[NL] = {0.2f, 0.55f, 1.0f}, scale[NL] = {0.6f, 0.75f, 0.9f}, alpha[NL] = {0.68f, 0.46f, 0.34f}, shift[NL] = {0.f, 0.33f, 0.67f};
        for (int L = 0; L < NL; L++) {
            const float up = 1 - expf(-dt / tUp[L]), down = 1 - expf(-dt / tDown[L]);
            for (int k = 0; k <= n; k++) {
                float v = 0.5f * (LvBar(std::min(n - 1, k), n) + LvBar(std::max(0, k - 1), n));   // at the edges between bands
                v = std::min(1.f, powf(v, 0.6f) * 1.15f);   // quiet parts lifted: more of the music shows
                sm[L][k] += (v - sm[L][k]) * (v > sm[L][k] ? up : down);
            }
        }
        for (int L = NL - 1; L >= 0; L--) {   // back to front
            D2D1_GRADIENT_STOP st[7];   // the cover's own colours across the width, each layer a little further along them
            // each layer its own take on the cover's colours, so they don't read as copies: a different shade leading at each place (a third of the
            // palette apart), the middle one running the other way across the screen, each drifting at its own pace; the back one a lighter tint,
            // the middle one deeper and richer
            for (int q = 0; q < 7; q++) {
                float x = L == 1 ? 1.f - q / 6.f : q / 6.f, r, g, b; PalAt(x + shift[L], t * (L == 0 ? 1.f : L == 1 ? 1.7f : 0.6f) + L * 9.f, r, g, b);
                if (L == 2) { r += (1 - r) * 0.3f; g += (1 - g) * 0.3f; b += (1 - b) * 0.3f; }   // lighter, a haze behind
                else if (L == 1) { float m = (r + g + b) / 3; r = std::max(0.f, std::min(1.f, (m + (r - m) * 1.35f) * 0.88f)); g = std::max(0.f, std::min(1.f, (m + (g - m) * 1.35f) * 0.88f)); b = std::max(0.f, std::min(1.f, (m + (b - m) * 1.35f) * 0.88f)); }   // deeper, richer
                st[q] = {q / 6.f, D2D1::ColorF(r, g, b, 1.f)};
            }
            ID2D1GradientStopCollection* gs = nullptr; dc->CreateGradientStopCollection(st, 7, &gs);
            ID2D1LinearGradientBrush* br = gs ? linGrad(gs, 0, 0, W, 0) : nullptr;
            if (gs) gs->Release();
            if (!br) continue;
            float x0 = -W * 0.02f, step = W * 1.04f / n; D2D1_POINT_2F P[n + 1];
            for (int k = 0; k <= n; k++) P[k] = D2D1::Point2F(x0 + k * step, H - sm[L][k] * H * scale[L]);
            ID2D1PathGeometry* pg = nullptr; ID2D1GeometrySink* sk = nullptr;
            if (FAILED(g_pf1->CreatePathGeometry(&pg)) || FAILED(pg->Open(&sk))) { if (pg) pg->Release(); break; }
            sk->BeginFigure(D2D1::Point2F(P[0].x, H + 2), D2D1_FIGURE_BEGIN_FILLED); sk->AddLine(P[0]);
            for (int k = 0; k < n; k++) {   // a curve through every point (Catmull-Rom): no corners
                D2D1_POINT_2F a0 = P[std::max(0, k - 1)], a1 = P[k], a2 = P[k + 1], a3 = P[std::min(n, k + 2)];
                sk->AddBezier(D2D1::BezierSegment(D2D1::Point2F(a1.x + (a2.x - a0.x) / 6, a1.y + (a2.y - a0.y) / 6), D2D1::Point2F(a2.x - (a3.x - a1.x) / 6, a2.y - (a3.y - a1.y) / 6), a2));
            }
            sk->AddLine(D2D1::Point2F(P[n].x, H + 2)); sk->EndFigure(D2D1_FIGURE_END_CLOSED); sk->Close(); sk->Release();
            br->SetOpacity(alpha[L]); dc->FillGeometry(pg, br); pg->Release(); br->Release();
        }
        sigma = W * 0.006f;   // a glow around a clear edge, not a smear
    } else if (g_partyLook == 1) {   // aurora: curtains of hundreds of thin rays (real aurora is made of rays): green low down, teal, then purple and pink
        // at the top, rippling slowly; a touch of the cover's colours; the music brightens and lifts the rays where it plays
        // the music doesn't draw bars here: on each beat the sky changes by itself, a curtain or two folding into a new shape (slowly, like the
        // real thing), a patch flaring up somewhere along it; louder parts make the whole sky more active
        struct Curtain { float ph[3], amp[3], fr[3], tph[3], tamp[3], tfr[3], patch, tpatch; };
        static Curtain cu[3]; static bool cuInit = false; static unsigned rng = 0x9E3779B9u;
        static float eAvg = 0, surge = 0, beatCool = 0, energy = 0;
        auto rnd = [&]() { rng = rng * 1664525u + 1013904223u; return (rng >> 8) / 16777216.f; };
        static const float baseAmp[3] = {0.6f, 0.3f, 0.1f}, baseFr[3] = {5.1f, 13.7f, 31.f};
        auto reshape = [&](Curtain& c) { for (int j = 0; j < 3; j++) { c.tph[j] = c.ph[j] + (rnd() - 0.5f) * 3.f; c.tamp[j] = baseAmp[j] * (0.5f + rnd()); c.tfr[j] = baseFr[j] * (0.75f + 0.5f * rnd()); } c.tpatch = 0.08f + 0.84f * rnd(); };
        if (!cuInit) { cuInit = true; rng ^= GetTickCount(); for (auto& c : cu) { for (int j = 0; j < 3; j++) { c.ph[j] = rnd() * 6.28f; c.amp[j] = baseAmp[j]; c.fr[j] = baseFr[j]; } reshape(c); c.patch = c.tpatch; } }
        {
            float e = 0; for (int b = 0; b < 8; b++) e += g_lv[b]; e /= 8;   // the low end: where the beat is
            float all = 0; for (int b = 0; b < LV_N; b++) all += g_lv[b]; all /= LV_N;
            energy += (all - energy) * (1 - expf(-dt / 0.6f));
            eAvg += (e - eAvg) * (1 - expf(-dt / 1.2f)); beatCool -= dt;
            if (e > eAvg * 1.3f + 0.04f && beatCool <= 0) {   // a beat: one curtain (sometimes two) takes a new shape, and the sky flares
                beatCool = 0.28f; surge = std::min(1.f, surge + 0.5f + (e - eAvg));
                reshape(cu[(int)(rnd() * 2.999f)]); if (rnd() < 0.35f) reshape(cu[(int)(rnd() * 2.999f)]);
            }
            surge *= expf(-dt / 0.7f);
            const float k1 = 1 - expf(-dt / 1.1f), k2 = 1 - expf(-dt / 0.8f);   // shapes fold over about a second: never a jump
            for (auto& c : cu) { for (int j = 0; j < 3; j++) { c.ph[j] += (c.tph[j] - c.ph[j]) * k1; c.amp[j] += (c.tamp[j] - c.amp[j]) * k1; c.fr[j] += (c.tfr[j] - c.fr[j]) * k1; } c.patch += (c.tpatch - c.patch) * k2; }
        }
        {   // the night sky: near black, a faint glow low down
            D2D1_GRADIENT_STOP st[2] = {{0.f, D2D1::ColorF(0.02f, 0.05f, 0.07f, 0.9f)}, {1.f, D2D1::ColorF(0.f, 0.f, 0.f, 0.f)}};
            ID2D1GradientStopCollection* gs = nullptr; dc->CreateGradientStopCollection(st, 2, &gs);
            if (gs) { ID2D1RadialGradientBrush* rb = nullptr; dc->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties(D2D1::Point2F(W / 2, H), D2D1::Point2F(0, 0), 0.7f * W, 0.7f * H), gs, &rb);
                      if (rb) { dc->FillRectangle(D2D1::RectF(0, 0, W, H), rb); rb->Release(); } gs->Release(); }
        }
        dc->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_ADD);   // overlapping rays add their light, like the real thing
        const int rays = 260, buckets = 6;
        static const float curtainOp[3] = {1.f, 0.7f, 0.5f};
        for (int l = 0; l < 3; l++) {
            ID2D1LinearGradientBrush* br[buckets] = {};
            for (int bk = 0; bk < buckets; bk++) {   // the colours along a ray change slowly across the sky: greens and teals below, purples and pinks above
                float x = (bk + .5f) / buckets, ph = x * 2.4f + t * 0.05f + l * 1.3f;
                float lo[3] = {0.18f + 0.1f * sinf(ph), 1.f, 0.55f + 0.3f * sinf(ph * 1.3f + 1)};                         // green to cyan
                float mid[3] = {0.12f, 0.75f + 0.15f * sinf(ph + 2), 0.85f};                                                // teal
                float hi[3] = {0.65f + 0.3f * sinf(ph * 0.8f + 0.5f), 0.25f, 0.95f - 0.25f * sinf(ph * 0.8f + 0.5f)};    // violet to pink
                float cr, cg, cb; PalAt(x, t, cr, cg, cb);   // the cover's colour, a quarter of the way in
                for (int q = 0; q < 3; q++) { float pc = q == 0 ? cr : q == 1 ? cg : cb; lo[q] = lo[q] * .8f + pc * .2f; mid[q] = mid[q] * .7f + pc * .3f; hi[q] = hi[q] * .75f + pc * .25f; }
                float top[3] = {0.95f, 0.25f + 0.1f * sinf(ph + 1.7f), 0.4f};   // the faint red fringe at the very top
                D2D1_GRADIENT_STOP st[6] = {{0.f, D2D1::ColorF(lo[0], lo[1], lo[2], 0.f)}, {0.03f, D2D1::ColorF(lo[0], lo[1], lo[2], 1.f)},
                                            {0.28f, D2D1::ColorF(mid[0], mid[1], mid[2], 0.8f)}, {0.58f, D2D1::ColorF(hi[0], hi[1], hi[2], 0.62f)},
                                            {0.85f, D2D1::ColorF(top[0], top[1], top[2], 0.3f)}, {1.f, D2D1::ColorF(top[0], top[1], top[2], 0.f)}};
                ID2D1GradientStopCollection* gs = nullptr; dc->CreateGradientStopCollection(st, 6, &gs);
                if (gs) { br[bk] = linGrad(gs, 0, 0, 0, 1); gs->Release(); }
            }
            float rw = W / rays;
            for (int k = 0; k < rays; k++) {
                float x = (k + .5f) / rays, bk2 = std::min(buckets - 1.f, x * buckets);
                ID2D1LinearGradientBrush* b = br[(int)bk2]; if (!b) continue;
                const Curtain& c = cu[l];
                float fold = sinf(x * c.fr[0] + t * 0.21f + c.ph[0]) * c.amp[0] + sinf(x * c.fr[1] - t * 0.37f + c.ph[1]) * c.amp[1] + sinf(x * c.fr[2] + t * 0.9f + c.ph[2]) * c.amp[2];   // the curtain's folds
                float dxp = x - c.patch, pk = expf(-dxp * dxp / 0.03f);   // where it flares on the beat
                float yb = H * (0.6f + 0.08f * l) + H * 0.08f * fold;   // where the ray starts (its lower edge)
                float rayN = 0.5f + 0.5f * sinf(k * 2.17f + t * 1.7f + l * 3.f) * sinf(k * 0.73f - t * 0.9f);   // each ray its own length: the fine structure
                float hgt = H * (0.3f + 0.06f * l) * (0.5f + 0.5f * rayN) * (0.8f + 0.5f * energy + 0.7f * surge * pk);   // taller where it flares, and when the song is loud
                float op = curtainOp[l] * (0.55f + 0.25f * energy + 0.15f * (0.5f + 0.5f * fold) + 0.5f * surge * pk);
                b->SetStartPoint(D2D1::Point2F(0, yb)); b->SetEndPoint(D2D1::Point2F(0, yb - hgt)); b->SetOpacity(std::min(1.f, op));
                dc->FillRectangle(D2D1::RectF(k * rw, yb - hgt, (k + 1) * rw + 0.5f, yb + H * 0.004f), b);
            }
            for (auto* b : br) if (b) b->Release();
        }
        dc->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
        sigma = W * 0.004f;   // soft rays, but still rays (it was 64 blocks under a 0.7% blur)
    } else if (g_partyLook == 3) {   // trails: a glowing wave in the cover's colours that leaves its past shapes behind, fading and drifting up like smoke
        const int n = 32; static float sm[n + 1] = {};
        const float up = 1 - expf(-dt / 0.05f), down = 1 - expf(-dt / 0.3f);
        for (int k = 0; k <= n; k++) {
            float v = 0.5f * (LvBar(std::min(n - 1, k), n) + LvBar(std::max(0, k - 1), n));
            v = std::min(1.f, powf(v, 0.6f) * 1.15f);
            sm[k] += (v - sm[k]) * (v > sm[k] ? up : down);
        }
        float x0 = -W * 0.02f, step = W * 1.04f / n; D2D1_POINT_2F P[n + 1];
        for (int k = 0; k <= n; k++) P[k] = D2D1::Point2F(x0 + k * step, H * 0.92f - sm[k] * H * 0.5f);
        auto curve = [&](ID2D1GeometrySink* sk) { for (int k = 0; k < n; k++) { D2D1_POINT_2F a0 = P[std::max(0, k - 1)], a1 = P[k], a2 = P[k + 1], a3 = P[std::min(n, k + 2)];
            sk->AddBezier(D2D1::BezierSegment(D2D1::Point2F(a1.x + (a2.x - a0.x) / 6, a1.y + (a2.y - a0.y) / 6), D2D1::Point2F(a2.x - (a3.x - a1.x) / 6, a2.y - (a3.y - a1.y) / 6), a2)); } };
        if (g_pf1 && SUCCEEDED(g_pf1->CreatePathGeometry(&line)) && line) {   // its top edge: what leaves the trails
            ID2D1GeometrySink* sk = nullptr; if (SUCCEEDED(line->Open(&sk)) && sk) { sk->BeginFigure(P[0], D2D1_FIGURE_BEGIN_HOLLOW); curve(sk); sk->EndFigure(D2D1_FIGURE_END_OPEN); sk->Close(); sk->Release(); }
        }
        { D2D1_GRADIENT_STOP gst[7]; for (int q = 0; q < 7; q++) { float r, g, b; PalAt(q / 6.f, t, r, g, b); gst[q] = {q / 6.f, D2D1::ColorF(r, g, b, 1.f)}; }
          ID2D1GradientStopCollection* gsl = nullptr; dc->CreateGradientStopCollection(gst, 7, &gsl);
          if (gsl) { dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(W, 0)), gsl, &gradBr); gsl->Release(); } }
        D2D1_SIZE_U ms = g_pmid->GetPixelSize();
        for (auto*& b : g_ptrail) if (b) { D2D1_SIZE_U bs = b->GetPixelSize(); if (bs.width != ms.width || bs.height != ms.height) { b->Release(); b = nullptr; } }
        static DWORD lastTrail = 0; bool fresh = GetTickCount() - lastTrail > 500; lastTrail = GetTickCount();   // chosen just now (or back after a while): start clean
        bool have = true;
        for (auto*& b : g_ptrail) if (!b) { D2D1_BITMAP_PROPERTIES1 tp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
                                            if (FAILED(dc->CreateBitmap(ms, nullptr, 0, &tp, &b))) { have = false; b = nullptr; } fresh = true; }
        if (have && line && gradBr) {   // last frame's trails, a little fainter and a little higher, then the wave's edge now on top
            dc->EndDraw();
            int nx = 1 - g_ptrailCur;
            dc->SetTarget(g_ptrail[nx]); dc->BeginDraw(); dc->Clear(D2D1::ColorF(0, 0, 0, 0));
            float dy = H * 0.09f * dt;   // they rise about a tenth of the screen a second
            if (!fresh) dc->DrawBitmap(g_ptrail[g_ptrailCur], D2D1::RectF(0, -dy, W, H - dy), expf(-dt / 0.55f), D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            gradBr->SetOpacity(0.9f); dc->DrawGeometry(line, gradBr, W * 0.0035f);
            dc->EndDraw(); g_ptrailCur = nx;
            dc->SetTarget(g_pmid); dc->BeginDraw();
            dc->DrawBitmap(g_ptrail[g_ptrailCur], D2D1::RectF(0, 0, W, H), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);   // the trails glow
        }
        ID2D1PathGeometry* body = nullptr;   // under the edge, a faint body of light like the glow waves
        if (gradBr && g_pf1 && SUCCEEDED(g_pf1->CreatePathGeometry(&body)) && body) {
            ID2D1GeometrySink* sk = nullptr;
            if (SUCCEEDED(body->Open(&sk)) && sk) { sk->BeginFigure(D2D1::Point2F(P[0].x, H + 2), D2D1_FIGURE_BEGIN_FILLED); sk->AddLine(P[0]); curve(sk); sk->AddLine(D2D1::Point2F(P[n].x, H + 2)); sk->EndFigure(D2D1_FIGURE_END_CLOSED); sk->Close(); sk->Release();
                gradBr->SetOpacity(0.22f); dc->FillGeometry(body, gradBr); }
            body->Release();
        }
        sigma = W * 0.007f;
    } else {   // light line: one smooth line across the middle; each part of the song swings it up or down

        // the line, and two fainter ones with it that follow the music more slowly and swing a little differently: depth, one clear line in front
        const int n = 40; static float sm[3][n] = {};
        static const float tUp[3] = {0.03f, 0.16f, 0.32f}, tDown[3] = {0.16f, 0.55f, 0.9f}, amp[3] = {0.44f, 0.38f, 0.32f}, ph[3] = {0.f, 1.3f, -2.1f}, fr[3] = {1.1f, 0.82f, 1.42f}, sp[3] = {2.4f, 1.6f, 3.2f};
        for (int L = 0; L < 3; L++) for (int k = 0; k < n; k++) {
            float v = std::min(1.f, powf(LvBar(k, n), 0.6f) * 1.15f);   // quiet parts lifted: the whole width moves, not only the middle
            sm[L][k] += (v - sm[L][k]) * (v > sm[L][k] ? 1 - expf(-dt / tUp[L]) : 1 - expf(-dt / tDown[L]));
        }
        auto makeLine = [&](int L) -> ID2D1PathGeometry* {
            std::vector<D2D1_POINT_2F> pts; pts.push_back(D2D1::Point2F(0, H / 2.f));
            for (int k = 0; k < n; k++) pts.push_back(D2D1::Point2F((k + .5f) / n * W, H / 2.f - sm[L][k] * H * amp[L] * sinf(k * fr[L] + t * sp[L] + ph[L])));
            pts.push_back(D2D1::Point2F(W, H / 2.f));
            ID2D1PathGeometry* pg = nullptr; ID2D1GeometrySink* sink = nullptr;
            if (!g_pf1 || FAILED(g_pf1->CreatePathGeometry(&pg)) || !pg) return nullptr;
            if (SUCCEEDED(pg->Open(&sink)) && sink) {   // smooth curves through the midpoints of the points
                sink->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_HOLLOW);
                for (size_t i = 1; i + 1 < pts.size(); i++) {
                    D2D1_POINT_2F e = D2D1::Point2F((pts[i].x + pts[i + 1].x) / 2, (pts[i].y + pts[i + 1].y) / 2);
                    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(pts[i], e));
                }
                sink->AddLine(pts.back());
                sink->EndFigure(D2D1_FIGURE_END_OPEN); sink->Close(); sink->Release();
            }
            return pg;
        };
        line = makeLine(0); g_lineEcho[0] = makeLine(1); g_lineEcho[1] = makeLine(2);
        if (line) {
            ID2D1GradientStopCollection* gsl = nullptr;   // the cover's colour, drifting through its neighbours across the width; slowly moves
            { D2D1_GRADIENT_STOP gst[7]; for (int q = 0; q < 7; q++) { float r, g, b; PalAt(q / 6.f, t, r, g, b); gst[q] = {q / 6.f, D2D1::ColorF(r, g, b, 1.f)}; }   // the cover's own colours across the width
              dc->CreateGradientStopCollection(gst, 7, &gsl); }
            if (gsl) { dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(W, 0)), gsl, &gradBr); gsl->Release(); }
            ID2D1Brush* br = gradBr; if (br) br->SetOpacity(0.5f);
            ID2D1StrokeStyle* ss = nullptr; g_pf1->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND, 10.f, D2D1_DASH_STYLE_SOLID, 0.f), nullptr, 0, &ss);
            if (br) { br->SetOpacity(0.62f); dc->DrawGeometry(line, br, W * 0.012f, ss); }   // the main line's glow
            if (ss) ss->Release();
        }
        sigma = W * 0.009f;
    }
    HRESULT hr1 = dc->EndDraw();
    dc->SetTarget(g_ptarget); dc->BeginDraw(); dc->Clear(D2D1::ColorF(0, 0, 0, 1));
    if (SUCCEEDED(hr1) && g_partyLook == 2 && gradBr) {   // the light line's two back lines, behind everything: drawn sharp, then out of focus, the further one more
        static const float dofSigma[2] = {0.0035f, 0.008f}, dofA[2] = {0.5f, 0.28f}, dofW[2] = {0.0024f, 0.0034f};
        for (int L = 1; L >= 0; L--) {
            if (!g_lineEcho[L]) continue;
            if (!g_pdof[L] && FAILED(dc->CreateEffect(CLSID_D2D1GaussianBlur, &g_pdof[L]))) continue;
            ID2D1CommandList* cl = nullptr; if (FAILED(dc->CreateCommandList(&cl)) || !cl) continue;
            dc->EndDraw(); dc->SetTarget(cl); dc->BeginDraw();
            gradBr->SetOpacity(dofA[L]); dc->DrawGeometry(g_lineEcho[L], gradBr, W * dofW[L]);
            dc->EndDraw(); cl->Close(); dc->SetTarget(g_ptarget); dc->BeginDraw();
            g_pdof[L]->SetInput(0, cl);
            g_pdof[L]->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, W * dofSigma[L]);
            dc->DrawImage(g_pdof[L]);
            cl->Release();
        }
    }
    if (SUCCEEDED(hr1)) {
        g_pblur->SetInput(0, g_pmid);
        g_pblur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, sigma);
        g_pblur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
        dc->DrawImage(g_pblur);
    }
    for (auto*& e2 : g_lineEcho) if (e2) { e2->Release(); e2 = nullptr; }   // (the back lines: only out of focus, no sharp copy)
    if (g_partyLook == 3 && g_ptrail[g_ptrailCur]) dc->DrawBitmap(g_ptrail[g_ptrailCur], D2D1::RectF(0, 0, W, H), 0.5f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);   // the trails themselves, clear, over their glow
    if (line) {   // the line itself, sharp, over its glow
        if (gradBr) { gradBr->SetOpacity(1.f); dc->DrawGeometry(line, gradBr, std::max(2.f, W * 0.0016f)); }   // a clear line over its glow
        line->Release();
    }
    if (gradBr) gradBr->Release();
    if (g_pinfo) { D2D1_SIZE_F is = g_pinfo->GetSize(); float sx, sy; PixelShiftAt((float)W, sx, sy); dc->DrawBitmap(g_pinfo, PartyInfoRect((float)W, (float)H, is, sx, sy), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR); }
    HRESULT hr2 = dc->EndDraw();
    if (hr2 == (HRESULT)D2DERR_RECREATE_TARGET || hr1 == (HRESULT)D2DERR_RECREATE_TARGET) { PartyFree(); return; }
    HRESULT hp = g_psc->Present(1, 0);
    if (hp == DXGI_ERROR_DEVICE_REMOVED || hp == DXGI_ERROR_DEVICE_RESET) PartyFree();
}
static void PartyFrame() {
    if (g_pdc) { PartyFrameGpu(); return; }
    if (!g_prt && g_d2f && g_party) {   // the graphics card was reset: make a new target
        RECT rc; GetClientRect(g_party, &rc);
        g_d2f->CreateHwndRenderTarget(D2D1::RenderTargetProperties(), D2D1::HwndRenderTargetProperties(g_party, D2D1::SizeU(rc.right, rc.bottom)), &g_prt);
    }
    if (!g_prt) return;
    if (!g_pbmp) {
        D2D1_BITMAP_PROPERTIES bp = {{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE}, 96, 96};
        if (FAILED(g_prt->CreateBitmap(D2D1::SizeU(g_pw, g_ph), bp, &g_pbmp))) return;
    }
    { static DWORD last = 0; DWORD now = GetTickCount(); if (last && now - last < 30) return; last = now; }   // the CPU fallback: about 30 a second, as before
    g_pTime += 0.033f;
    const int W = g_pw, H = g_ph; float t = g_pTime;
    std::vector<float>& b = g_pbuf; b.assign((size_t)W * H * 3, 0.f);
    Color a = PopAcc(); float ar = a.GetR() / 255.f, ag = a.GetG() / 255.f, ab = a.GetB() / 255.f;
    auto add = [&](int x, int y, float r, float g, float bl, float k) { if (x < 0 || y < 0 || x >= W || y >= H) return; float* p = &b[((size_t)y * W + x) * 3]; p[0] += r * k; p[1] += g * k; p[2] += bl * k; };
    auto blur = [&](int r, int passes) {   // separable box blur on the float buffer
        if (r < 1) return;
        std::vector<float> tmp(b.size());
        for (int pass = 0; pass < passes; pass++) {
            for (int dir = 0; dir < 2; dir++) {
                const std::vector<float>& src = dir ? tmp : b; std::vector<float>& dst = dir ? b : tmp;
                int n = dir ? H : W, lines = dir ? W : H;
                for (int ln = 0; ln < lines; ln++) {
                    float acc[3] = {};
                    auto at = [&](int i) -> const float* { i = std::max(0, std::min(n - 1, i)); return &src[(dir ? ((size_t)i * W + ln) : ((size_t)ln * W + i)) * 3]; };
                    for (int i = -r; i <= r; i++) { const float* p = at(i); acc[0] += p[0]; acc[1] += p[1]; acc[2] += p[2]; }
                    for (int i = 0; i < n; i++) {
                        float* d = &dst[(dir ? ((size_t)i * W + ln) : ((size_t)ln * W + i)) * 3];
                        d[0] = acc[0] / (2 * r + 1); d[1] = acc[1] / (2 * r + 1); d[2] = acc[2] / (2 * r + 1);
                        const float* pa = at(i + r + 1), *pr = at(i - r);
                        for (int k = 0; k < 3; k++) acc[k] += pa[k] - pr[k];
                    }
                }
            }
        }
    };
    float sc = W / 320.f;
    std::vector<D2D1_POINT_2F> line;
    if (g_partyLook == 0) {   // glow waves rise from the bottom
        int n = 32;
        float x0 = -W * 0.04f, span = W * 1.08f, gap = 1.5f * sc, bw = span / n - gap;
        float q1r, q1g, q1b, q2r, q2g, q2b; { float sh = 38.f + 14.f * sinf(g_pTime * 0.35f); HueRot(ar, ag, ab, -sh, q1r, q1g, q1b); HueRot(ar, ag, ab, sh, q2r, q2g, q2b); }
        for (int k = 0; k < n; k++) {
            float hgt = LvBar(k, n) * H, bx = x0 + k * (bw + gap);
            float f = (k + .5f) / n, u = f < .5f ? f * 2 : (f - .5f) * 2;   // coloured like the light line
            float br2 = f < .5f ? q1r + (ar - q1r) * u : ar + (q2r - ar) * u, bg2 = f < .5f ? q1g + (ag - q1g) * u : ag + (q2g - ag) * u, bb2 = f < .5f ? q1b + (ab - q1b) * u : ab + (q2b - ab) * u;
            for (int y = 0; y < H; y++) {
                float fromB = (H - 1 - y) / std::max(1.f, hgt); if (fromB > 1) continue;
                float m = 1 - 0.65f * fromB;
                for (int x = (int)bx; x < (int)(bx + bw); x++) add(x, y, br2, bg2, bb2, m);
            }
        }
        blur((int)lroundf(4 * sc), 3);
        for (auto& v : b) v *= 0.75f;
    } else if (g_partyLook == 1) {   // aurora: three curtains of soft light rays hanging from slow wavy lines; the music lifts the rays
        float bass = (g_lv[0] + g_lv[1] + g_lv[2]) / 3;
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {   // the night sky, a touch of colour low down
            float dx = (x - W / 2.f) / (W * 0.6f), dy = (y - H) / (H * 0.7f), d = std::min(1.f, sqrtf(dx * dx + dy * dy));
            add(x, y, ar * 0.1f + 0.008f, ag * 0.1f + 0.024f, ab * 0.1f + 0.067f, 0.9f * (1 - d));
        }
        static const float base[3][3] = {{0.24f, 1.0f, 0.63f}, {0.18f, 0.85f, 1.0f}, {0.70f, 0.42f, 1.0f}};
        static const float mixA[3] = {0.35f, 0.30f, 0.30f}, op[3] = {1.0f, 0.75f, 0.55f};
        for (int l = 0; l < 3; l++) {
            float cr = ar * mixA[l] + base[l][0] * (1 - mixA[l]), cg = ag * mixA[l] + base[l][1] * (1 - mixA[l]), cb = ab * mixA[l] + base[l][2] * (1 - mixA[l]);
            const int rays = 64;
            for (int k = 0; k < rays; k++) {
                float x = k / (float)(rays - 1), bi = LvBar((int)(x * 31), 32);
                float bottom = (34 + l * 9 + sinf(x * 3.1f + t * .32f + l * 1.9f) * 10 + sinf(x * 7.3f - t * .47f + l) * 4) / 100.f * H;
                float hgt = (14 + l * 4 + bi * (34 - l * 6) + sinf(k * .9f + t * 1.3f + l) * 3 + bass * 6) / 100.f * H;
                float cx = x * W, half = W * 0.012f;
                for (int yy = 0; yy < (int)hgt; yy++) {
                    float u = yy / std::max(1.f, hgt);   // 0 at the bottom of the ray
                    float m = u < .06f ? u / .06f : u < .35f ? 1 - (u - .06f) / .29f * .45f : .55f * (1 - (u - .35f) / .65f);
                    int y = (int)(H - bottom - yy);
                    for (int xx = (int)(cx - half); xx <= (int)(cx + half); xx++) add(xx, y, cr, cg, cb, m * op[l] * 0.55f);
                }
            }
        }
        blur((int)lroundf(2 * sc), 2);
    } else {   // light line: one smooth line across the middle; each part of the song swings it up or down
        const int n = 40;
        std::vector<PointF> pts; pts.push_back(PointF(0, H / 2.f));
        for (int k = 0; k < n; k++) pts.push_back(PointF((k + .5f) / n * W, H / 2.f - LvBar(k, n) * H * 0.44f * sinf(k * 1.1f + t * 2.4f)));
        pts.push_back(PointF((float)W, H / 2.f));
        std::vector<PointF> curve;   // quadratic curves through the midpoints
        curve.push_back(pts[0]);
        for (size_t i = 1; i + 1 < pts.size(); i++) {
            PointF p0 = curve.back(), c = pts[i], e((pts[i].X + pts[i + 1].X) / 2, (pts[i].Y + pts[i + 1].Y) / 2);
            for (int s = 1; s <= 4; s++) { float u = s / 4.f, v = 1 - u; curve.push_back(PointF(v * v * p0.X + 2 * v * u * c.X + u * u * e.X, v * v * p0.Y + 2 * v * u * c.Y + u * u * e.Y)); }
        }
        curve.push_back(pts.back());
        float rad = 4.8f * sc;
        for (size_t i = 0; i + 1 < curve.size(); i++) {   // the wide glow, stamped along the line
            PointF p0 = curve[i], p1 = curve[i + 1]; int steps = std::max(1, (int)(hypotf(p1.X - p0.X, p1.Y - p0.Y)));
            for (int s = 0; s < steps; s++) {
                float px = p0.X + (p1.X - p0.X) * s / steps, py = p0.Y + (p1.Y - p0.Y) * s / steps;
                for (int y = (int)(py - rad); y <= (int)(py + rad); y++) for (int x = (int)(px - rad); x <= (int)(px + rad); x++) {
                    if (x < 0 || y < 0 || x >= W || y >= H) continue;
                    float* p = &b[((size_t)y * W + x) * 3]; float k = 0.5f * (1 - hypotf(x - px, y - py) / rad); if (k <= 0) continue;
                    p[0] = std::max(p[0], ar * k); p[1] = std::max(p[1], ag * k); p[2] = std::max(p[2], ab * k);
                }
            }
        }
        blur((int)lroundf(3 * sc), 3);
        float kx = 0, ky = 0; RECT rc; GetClientRect(g_party, &rc); kx = (rc.right - rc.left) / (float)W; ky = (rc.bottom - rc.top) / (float)H;
        for (auto& p : curve) line.push_back(D2D1::Point2F(p.X * kx, p.Y * ky));
    }
    std::vector<UINT32> px((size_t)W * H);
    for (size_t i = 0; i < px.size(); i++) {
        auto c8 = [](float v) { return (UINT32)std::max(0, std::min(255, (int)(v * 255))); };
        px[i] = 0xFF000000u | (c8(b[i * 3]) << 16) | (c8(b[i * 3 + 1]) << 8) | c8(b[i * 3 + 2]);
    }
    g_pbmp->CopyFromMemory(nullptr, px.data(), W * 4);
    PartyInfoBitmap();
    g_prt->BeginDraw();
    D2D1_SIZE_F sz = g_prt->GetSize();
    g_prt->DrawBitmap(g_pbmp, D2D1::RectF(0, 0, sz.width, sz.height), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    if (!line.empty()) {
        if (!g_pline) g_prt->CreateSolidColorBrush(D2D1::ColorF(ar, ag, ab, 1.f), &g_pline);
        if (g_pline) { g_pline->SetColor(D2D1::ColorF(ar, ag, ab, 1.f)); for (size_t i = 0; i + 1 < line.size(); i++) g_prt->DrawLine(line[i], line[i + 1], g_pline, S(3)); }
    }
    if (g_pinfo) { D2D1_SIZE_F is = g_pinfo->GetSize(); float sx, sy; PixelShiftAt((float)sz.width, sx, sy); g_prt->DrawBitmap(g_pinfo, PartyInfoRect((float)sz.width, (float)sz.height, is, sx, sy), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR); }
    if (g_prt->EndDraw() == (HRESULT)D2DERR_RECREATE_TARGET) PartyFree();
}
static LRESULT CALLBACK PartyProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND: { RECT r; GetClientRect(h, &r); FillRect((HDC)wp, &r, (HBRUSH)GetStockObject(BLACK_BRUSH)); return 1; }
    case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h, &ps); EndPaint(h, &ps); return 0; }
    case WM_SETCURSOR: SetCursor(g_pvMode ? LoadCursor(nullptr, IDC_ARROW) : nullptr); return TRUE;
    case WM_TIMER: {
        if (g_pDir != 0) {
            float k = std::min(1.f, (GetTickCount() - g_pT0) / (float)BLACK_FADE), e = k * k * (3 - 2 * k);
            g_pA = g_pDir == 1 ? (int)(255 * e) : (int)(255 * (1 - e));
            SetLayeredWindowAttributes(h, 0, (BYTE)g_pA, LWA_ALPHA);
            if (k >= 1) { if (g_pDir == -1) { DestroyWindow(h); return 0; } g_pDir = 0; }
        }
        PartyFrame();
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (g_pvMode || g_partyClose == 1 || GetTickCount() - g_pTick < 800) return 0;   // Esc only, or ignore the click that started it
        POINT p; GetCursorPos(&p);
        if (abs(p.x - g_pPt.x) > 6 || abs(p.y - g_pPt.y) > 6) PartyEnd();
        return 0;
    }
    case WM_KEYDOWN: case WM_SYSKEYDOWN: case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_MOUSEWHEEL:
        if (g_pvMode) { if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN) PvRaise(); if (msg == WM_KEYDOWN && wp == VK_ESCAPE) { if (GetTickCount() - g_pTick > 300) PvClose(); } return 0; }   // a preview: Esc or a click ends it, whatever the real screen is set to
        if (g_partyClose == 1 && !(msg == WM_KEYDOWN && wp == VK_ESCAPE)) return 0;   // Esc only: other keys and the mouse do nothing
        if (GetTickCount() - g_pTick > 300) PartyEnd();
        return 0;
    case WM_DESTROY:
        KillTimer(h, 1);
        PartyFree();
        if (g_d2f) { g_d2f->Release(); g_d2f = nullptr; }
        g_party = nullptr; g_pDir = 0;
        if (g_pLive) { g_pLive = false; LevelsStop(); if (g_pCurHid) { ShowCursor(TRUE); g_pCurHid = false; } ApplyKeepAwake(); }   // the screen may sleep again (unless Keep awake is on)
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}
static void PartyStart() {
    if (g_party) { PartyEnd(); return; }   // the shortcut again ends it
    static bool reg = false;
    if (!reg) { WNDCLASSW wc = {}; wc.lpfnWndProc = PartyProc; wc.hInstance = g_inst; wc.lpszClassName = L"KnobParty"; wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH); RegisterClassW(&wc); reg = true; }
    if (!g_d2f) {   // Direct2D is loaded only for the party screen
        typedef HRESULT (WINAPI* PFN_D2DCF)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS*, void**);
        static HMODULE d2d = LoadLibraryW(L"d2d1.dll");
        PFN_D2DCF cf = d2d ? (PFN_D2DCF)GetProcAddress(d2d, "D2D1CreateFactory") : nullptr;
        if (!cf || FAILED(cf(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, (void**)&g_d2f))) return;
    }
    MediaStart(); MediaRefresh();
    HMONITOR hm = g_pvMode ? MonitorFromRect(&g_pvMonRc, MONITOR_DEFAULTTONEAREST) : PickMonitor(g_partyScr);
    MONITORINFO mi = {sizeof(mi)}; GetMonitorInfoW(hm, &mi);
    RECT r = mi.rcMonitor; int w = r.right - r.left, h = r.bottom - r.top;
    g_party = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED, L"KnobParty", L"", WS_POPUP, r.left, r.top, w, h, nullptr, nullptr, g_inst, nullptr);
    if (!g_party) return;
    SetLayeredWindowAttributes(g_party, 0, 0, LWA_ALPHA);
    if (!PartyGpuInit(g_party, w, h)) {   // no full-resolution path on this PC: the older, lower-resolution one
        D2D1_RENDER_TARGET_PROPERTIES rp = D2D1::RenderTargetProperties();
        if (FAILED(g_d2f->CreateHwndRenderTarget(rp, D2D1::HwndRenderTargetProperties(g_party, D2D1::SizeU(w, h)), &g_prt))) { DestroyWindow(g_party); return; }
    }
    g_pw = 320; g_ph = std::max(90, 320 * h / std::max(1, w));
    g_pTime = 0; g_pInfoKey.clear();
    ShowWindow(g_party, SW_SHOW); SetForegroundWindow(g_party);
    if (!g_pvMode) { ShowCursor(FALSE); g_pCurHid = true; }   // undone in WM_DESTROY (g_pLive)
    GetCursorPos(&g_pPt); g_pTick = GetTickCount();
    g_pDir = 1; g_pT0 = GetTickCount(); g_pA = 0;
    SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);   // a party: the screen stays on
    LevelsStart(); g_pLive = true;
    SetTimer(g_party, 1, 15, nullptr);   // as often as the screen refreshes (each frame waits for the refresh, so never faster than it)
}

// ---------------------------------------------------------------- Turn off displays: the timer, and the clock on the black screen
// Something is being watched: an app has asked Windows to keep the screen on (browsers and players do while a video plays where it can
// be seen, and stop for a video in a background tab or a minimized window), or the player of the song that's playing is the window in front.
static bool WatchingSomething() {
    if (g_keepAwake) return true;   // Keep awake is on: the screens stay on
    typedef LONG (WINAPI* PCNPI)(int, PVOID, ULONG, PVOID, ULONG);
    static PCNPI cnpi = (PCNPI)(void*)GetProcAddress(LoadLibraryW(L"powrprof.dll"), "CallNtPowerInformation");
    static DWORD said = 0; DWORD now = GetTickCount(); bool say = !said || now - said > 600000;   // logged at most every 10 minutes (this is asked every 15 s)
    ULONG es = 0;
    if (cnpi && cnpi(16 /* SystemExecutionState */, nullptr, 0, &es, sizeof(es)) == 0 && (es & ES_DISPLAY_REQUIRED)) { if (say) { said = now; KLog(L"OFF", L"idle, but an app keeps the screen on (a video): not turned off"); } return true; }
    HWND fg = GetForegroundWindow(); MSess* m = MediaCur();
    if (fg && !IsIconic(fg) && m && m->status == 4) {   // playing, and its player in front?
        DWORD pid = 0; GetWindowThreadProcessId(fg, &pid); wchar_t exe[MAX_PATH] = {}; HANDLE ph = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (ph) { DWORD n = MAX_PATH; if (!QueryFullProcessImageNameW(ph, 0, exe, &n)) exe[0] = 0; CloseHandle(ph); }
        std::wstring e = exe; size_t sl = e.find_last_of(L'\\'); if (sl != std::wstring::npos) e = e.substr(sl + 1);
        size_t dot = e.rfind(L'.'); if (dot != std::wstring::npos) e = e.substr(0, dot);
        std::wstring a = m->aumid;
        for (auto& c : e) c = towlower(c); for (auto& c : a) c = towlower(c);
        if (e.size() >= 3 && a.find(e) != std::wstring::npos) { if (say) { said = now; KLog(L"OFF", L"idle, but the playing player is in front: not turned off"); } return true; }
    }
    return false;
}
static void ScreenOffNow() { HideFlyout(); SetTimer(g_hwnd, TIMER_SCREENOFF, 500, nullptr); }   // after the click settles
static bool IsClockScreen(const RECT& rc) {   // does this screen show the clock on the black screen?
    if (!g_offClock) return false;
    if (g_clockScr == L"*") return true;
    HMONITOR want = PickMonitor(g_clockScr);
    MONITORINFO mi = {sizeof(mi)}; GetMonitorInfoW(want, &mi);
    return EqualRect(&mi.rcMonitor, &rc) != 0;
}
static Gdiplus::Bitmap* ClockPic(int slot) {   // a chosen picture (0 full screen, 1 small), read once (at most 1920 wide) so the file isn't kept open
    static Gdiplus::Bitmap* bmp[2] = {}; static std::wstring loaded[2];
    const std::wstring& f = slot ? g_picFile2 : g_picFile;
    if (f != loaded[slot]) {
        delete bmp[slot]; bmp[slot] = nullptr; loaded[slot] = f;
        if (!f.empty()) {
            Gdiplus::Bitmap src(f.c_str());
            if (src.GetLastStatus() == Ok && src.GetWidth() > 0 && src.GetHeight() > 0) {
                float k = std::min(1.f, 1920.f / std::max(src.GetWidth(), src.GetHeight()));
                int nw = std::max(1, (int)(src.GetWidth() * k)), nh = std::max(1, (int)(src.GetHeight() * k));
                Gdiplus::Bitmap* out = new Gdiplus::Bitmap(nw, nh, PixelFormat32bppPARGB);
                { Graphics gg(out); gg.SetInterpolationMode(InterpolationModeHighQualityBicubic); gg.SetPixelOffsetMode(PixelOffsetModeHalf); gg.DrawImage(&src, RectF(0, 0, (float)nw, (float)nh), 0, 0, (float)src.GetWidth(), (float)src.GetHeight(), UnitPixel); }
                bmp[slot] = out;
            }
        }
    }
    return bmp[slot];
}
static Gdiplus::Bitmap* ClockPicLow(int slot) {   // a small copy (at most 480 px) for previews and the editor: dragging stays smooth
    static Gdiplus::Bitmap* low[2] = {}; static std::wstring from[2]; static Gdiplus::Bitmap* src[2] = {};
    Gdiplus::Bitmap* full = ClockPic(slot);
    const std::wstring& f = slot ? g_picFile2 : g_picFile;
    if (!full) { delete low[slot]; low[slot] = nullptr; from[slot].clear(); src[slot] = nullptr; return nullptr; }
    if (!low[slot] || from[slot] != f || src[slot] != full) {
        delete low[slot]; from[slot] = f; src[slot] = full;
        float k = std::min(1.f, 960.f / (float)std::max(full->GetWidth(), full->GetHeight()));   // 960: zoomed in while it moves, 480 was a blur
        int nw = std::max(1, (int)(full->GetWidth() * k)), nh = std::max(1, (int)(full->GetHeight() * k));
        low[slot] = new Gdiplus::Bitmap(nw, nh, PixelFormat32bppPARGB);
        Graphics gg(low[slot]); gg.SetInterpolationMode(InterpolationModeHighQualityBicubic); gg.SetPixelOffsetMode(PixelOffsetModeHalf); gg.DrawImage(full, RectF(0, 0, (float)nw, (float)nh), 0, 0, (float)full->GetWidth(), (float)full->GetHeight(), UnitPixel);
    }
    return low[slot];
}
static RectF PicDest(int slot, float pw, float ph, RectF fr, float extra) {   // where a picture goes so it fills its frame: zoomed, then moved by what the person set (it can be moved anywhere, leaving blank space)
    float z = std::max(slot == 0 ? 1.f : 0.25f, g_picZ[slot] / 100.f), k = std::max(fr.Width / pw, fr.Height / ph) * z * extra, iw = pw * k, ih = ph * k;   // below 100 % the picture is smaller than its frame, so all of it can be brought in
    float ox = fr.Width * g_picX[slot] / 1000.f, oy = fr.Height * g_picY[slot] / 1000.f;
    if (slot == 0) { float cw2 = iw / extra, ch2 = ih / extra; ox = std::max(-(cw2 - fr.Width) / 2, std::min((cw2 - fr.Width) / 2, ox)); oy = std::max(-(ch2 - fr.Height) / 2, std::min((ch2 - fr.Height) / 2, oy)); }   // (the room the pixel shift needs isn't room to move it: at 1× a picture the screen's shape doesn't move at all)   // only the PiP may leave blank space: the background always covers the whole screen   // free, in tenths of a percent: 1000 moves it a whole frame, so it can leave blank space behind
    return RectF(fr.X + (fr.Width - iw) / 2 + ox, fr.Y + (fr.Height - ih) / 2 + oy, iw, ih);
}
static void DrawDimmed(Graphics& g, Gdiplus::Bitmap* b, RectF dst, float k) {   // a picture at a fraction of its brightness
    ColorMatrix cm = {{{k, 0, 0, 0, 0}, {0, k, 0, 0, 0}, {0, 0, k, 0, 0}, {0, 0, 0, 1, 0}, {0, 0, 0, 0, 1}}};
    ImageAttributes ia; ia.SetColorMatrix(&cm); ia.SetWrapMode(WrapModeTileFlipXY);
    g.DrawImage(b, dst, 0, 0, (float)b->GetWidth(), (float)b->GetHeight(), UnitPixel, &ia);
}
static const wchar_t* CkName(int v) { return v == 0 ? L"Grey" : v == 1 ? L"Warm" : v == 2 ? L"Cool" : v == 3 ? L"Windows accent" : L"Custom colour"; }
static Color CkSwatch(int v, bool picked) {   // the colour a swatch shows (3 is the accent, 8 the picker: its own colour once picked)
    switch (v) { case 0: return Color(255, 200, 200, 200); case 1: return Color(255, 255, 199, 140); case 2: return Color(255, 184, 217, 255);
    case 4: return Color(255, 255, 112, 112); case 5: return Color(255, 126, 224, 148); case 6: return Color(255, 188, 150, 255); case 7: return Color(255, 255, 150, 205); case 3: return T.accent; }
    return picked ? Color(255, GetRValue(g_ckCustom), GetGValue(g_ckCustom), GetBValue(g_ckCustom)) : Color(255, 70, 70, 74);
}
static const std::vector<std::wstring>& CkFonts() {   // the clock's fonts that are installed here
    static std::vector<std::wstring> v;
    if (v.empty()) {
        for (const wchar_t* n : {L"Segoe UI Variable", L"Segoe UI", L"Bahnschrift", L"Arial", L"Calibri", L"Candara", L"Consolas", L"Corbel", L"Georgia", L"Trebuchet MS", L"Verdana", L"Times New Roman", L"Courier New"}) {
            FontFamily ff(wcscmp(n, L"Segoe UI Variable") == 0 ? L"Segoe UI Variable Display" : n);
            if (ff.IsAvailable()) v.push_back(n);
        }
        if (v.empty()) v.push_back(L"Segoe UI");
    }
    return v;
}
static int CkFontIdx() { auto& f = CkFonts(); for (int i = 0; i < (int)f.size(); i++) if (f[i] == g_ckFont) return i; return 0; }
static FontFamily* CkFam(int* style, float* stroke) {   // family, style and an extra outline (as a share of the size) for the chosen font and weight; a weight a font lacks falls back to the nearest it has
    struct E { FontFamily* f; int st; float sk; };
    static std::map<std::wstring, E> cache;
    const std::wstring f = CkFonts()[CkFontIdx()]; std::wstring key = f + L"|" + std::to_wstring(g_ckWt);
    auto it = cache.find(key);
    if (it == cache.end()) {
        bool var = f == L"Segoe UI Variable"; std::wstring base = var ? L"Segoe UI Variable Display" : f;
        std::vector<std::pair<std::wstring, int>> c; float sk = 0;
        int w = g_ckWt;
        if (w <= 2) {
            if (var) { if (w <= 1) { c.push_back({L"Segoe UI Variable Display Light", 0}); c.push_back({L"Segoe UI Light", 0}); } else { c.push_back({L"Segoe UI Variable Display Semilight", 0}); c.push_back({L"Segoe UI Semilight", 0}); } }
            else for (const wchar_t* x : {L" Light", L" SemiLight", L" Semilight"}) c.push_back({f + x, 0});
            if (w == 1) sk = 0.012f;
        } else if (w >= 4) { c.push_back({base, FontStyleBold}); if (w == 5) sk = 0.022f; }
        c.push_back({base, w >= 4 ? (int)FontStyleBold : (int)FontStyleRegular});
        FontFamily* got = nullptr; int st = 0;
        for (auto& x : c) { FontFamily* ff = new FontFamily(x.first.c_str()); if (ff->IsAvailable() && ff->IsStyleAvailable(x.second)) { got = ff; st = x.second; break; } delete ff; }
        if (!got) { got = PickFamily({L"Segoe UI"}); st = FontStyleRegular; }
        it = cache.emplace(key, E{got, st, sk}).first;
    }
    *style = it->second.st; *stroke = it->second.sk; return it->second.f;
}
static float NpScale(int sz);
static float g_scPsx = 0, g_scPsy = 0, g_scLev = 1, g_scPipPs = 0;   // what the full-size scene last used, so the graphics card draws the pictures the same way
static void DrawClockScene(Graphics& g, int w, int hh, LONG_PTR seed, bool preview, int layer = 0) {   // the whole black screen: picture, clock, what's playing. Also drawn small for the preview in Settings.
    // layer 1: everything but the two pictures, on a see-through background (the preview's graphics card draws the pictures under and over it)
    {
        g.Clear(layer ? Color(0, 0, 0, 0) : Color(255, 0, 0, 0)); g.SetTextRenderingHint(preview ? TextRenderingHintAntiAlias : TextRenderingHintAntiAliasGridFit); g.SetSmoothingMode(SmoothingModeAntiAlias);
        static FontFamily* thin = nullptr; if (!thin) thin = PickFamily({L"Segoe UI Variable Display Light", L"Segoe UI Light", L"Segoe UI"});
        static FontFamily* semi = nullptr; if (!semi) semi = PickFamily({L"Segoe UI Variable Display Semibold", L"Segoe UI Semibold", L"Segoe UI"});
        float lv = g_ckBright / 100.f, lev = lv < 0.5f ? 0.36f + 0.26f * lv * 2 : 0.62f + 0.28f * (lv - 0.5f) * 2;   // anywhere from dim to bright; the old three steps are 0, 50 and 100
        float cr = 1, cg = 1, cb = 1;
        if (g_ckColour == 1) { cr = 1.f; cg = 0.78f; cb = 0.55f; }
        else if (g_ckColour == 2) { cr = 0.72f; cg = 0.85f; cb = 1.f; }
        else if (g_ckColour >= 4 && g_ckColour <= 8) { Color a = CkSwatch(g_ckColour, true); float m = std::max(1.f, (float)std::max(a.GetR(), std::max(a.GetG(), a.GetB()))); cr = a.GetR() / m; cg = a.GetG() / m; cb = a.GetB() / m; }
        else if (g_ckColour == 3) { Color a = T.accent; float m = std::max(1.f, (float)std::max(a.GetR(), std::max(a.GetG(), a.GetB()))); cr = a.GetR() / m; cg = a.GetG() / m; cb = a.GetB() / m; }
        auto tone = [&](float k) { return Color(255, (BYTE)(cr * lev * k * 255), (BYTE)(cg * lev * k * 255), (BYTE)(cb * lev * k * 255)); };
        static const float driftK[2] = {0.f, 0.035f};
        static const float gridX[9] = {0.5f, 0.5f, 0.5f, 0.2f, 0.8f, 0.2f, 0.8f, 0.2f, 0.8f}, gridY[9] = {0.5f, 0.2f, 0.8f, 0.5f, 0.5f, 0.2f, 0.2f, 0.8f, 0.8f};   // centre, top, bottom, left, right, then the corners
        int gp = g_ckDrift ? 0 : std::max(0, std::min(8, g_ckPos));
        float dk = preview ? 0.f : driftK[g_ckDrift];   // (the preview stands still)
        float wx = ((seed % 97) / 48.f - 1) * w * dk, wy = (((seed / 97) % 97) / 48.f - 1) * hh * dk;
        float psx = 0, psy = 0;   // pixel shift: a slow Lissajous path, whole pixels, never more than ~0.6% of the width, so no stroke stays on the same pixels
        if (g_ckShift && !preview) PixelShiftAt((float)w, psx, psy);
        if (!preview) { g_scPsx = psx; g_scPsy = psy; g_scLev = lev; }
        float dx = w * (gridX[gp] - 0.5f) + wx + psx, dy = hh * (gridY[gp] - 0.5f) + wy + psy;
        bool moving = !preview && PvGesturing(), lowPics = preview || moving;   // while a picture moves in the preview, the small copies keep it smooth
        Gdiplus::Bitmap* picF = lowPics ? ClockPicLow(0) : ClockPic(0), *picS = lowPics ? ClockPicLow(1) : ClockPic(1);
        if (picF && g_picFull) {   // the picture over the whole screen, cropped to fit, dimmed
            float pw = (float)picF->GetWidth(), ph = (float)picF->GetHeight(), k = 0;   // (a little over when shifting, so shifting never shows an edge)
            (void)k; g.SetInterpolationMode(moving ? InterpolationModeBilinear : InterpolationModeHighQualityBilinear);
            RectF d = PicDest(0, pw, ph, RectF(0, 0, (float)w, (float)hh), g_ckShift && !preview ? 1.022f : 1.f);
            if (d.Width >= w) d.X = std::max(w - d.Width, std::min(0.f, d.X + psx)); else d.X += psx;
            if (d.Height >= hh) d.Y = std::max(hh - d.Height, std::min(0.f, d.Y + psy)); else d.Y += psy;
            if (!preview) { g_scPw[0] = pw; g_scPh[0] = ph; }   // (only the full-size preview: Settings' small copy must not move where a click lands)
            if (!layer) DrawDimmed(g, picF, d, 0.05f + g_picDim / 100.f * 0.55f);
            if (!layer && !preview && g_pvEdit == 1) { Pen op(Color(90, 255, 255, 255), std::max(1.f, 1.5f * g_scale)); op.SetDashStyle(DashStyleDash); g.DrawRectangle(&op, d.X, d.Y, d.Width, d.Height); }
        }
        float szv = g_ckSize / 100.f, sz = szv < 0.5f ? 0.7f + 0.3f * szv * 2 : 1.f + 0.35f * (szv - 0.5f) * 2;
        float big = std::max(64.f * g_scale, std::min(150.f * g_scale, w * 0.11f)) * sz * (g_ckStack ? 0.8f : 1.f);
        float small = std::max(14.f * g_scale, std::min(20.f * g_scale, w * 0.016f)) * std::min(1.25f, std::max(0.85f, sz));
        wchar_t tb[64] = {}, db[128] = {}; SYSTEMTIME st; GetLocalTime(&st);
        if (g_ckHour == 1) swprintf(tb, 64, L"%d:%02d", st.wHour % 12 ? st.wHour % 12 : 12, st.wMinute);
        else if (g_ckHour == 2) swprintf(tb, 64, L"%02d:%02d", st.wHour, st.wMinute);
        else GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS | TIME_NOTIMEMARKER, nullptr, nullptr, tb, 64);
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, nullptr, L"dddd, MMMM d", db, 128, nullptr);
        std::wstring ts = tb; while (!ts.empty() && ts.back() == L' ') ts.pop_back();
        int fst0 = 0; float stk0 = 0; FontFamily* fam = CkFam(&fst0, &stk0);
        Font ft(fam, big, fst0, UnitPixel), fd(g_famText, small, FontStyleRegular, UnitPixel);
        StringFormat sf; sf.SetAlignment(StringAlignmentCenter);
        SolidBrush b1(tone(1.f)), b2(tone(0.8f));
        float cy = hh / 2.f + dy;
        // GDI+'s own centring leaves padding and ignores the glyphs' side gaps, so the clock looked off to one side and low: centre the real ink, both ways
        auto drawInk = [&](const std::wstring& t, FontFamily* ff, int fs, float emSize, float cxm, float cyc, SolidBrush& br) -> RectF {
            StringFormat tf(StringFormat::GenericTypographic()); tf.SetFormatFlags(tf.GetFormatFlags() | StringFormatFlagsNoWrap | StringFormatFlagsMeasureTrailingSpaces);
            GraphicsPath gp; gp.AddString(t.c_str(), -1, ff, fs, emSize, PointF(0, 0), &tf);
            RectF bb; gp.GetBounds(&bb);
            if (g_ckItal) { Matrix sh(1.f, 0.f, -0.2f, 1.f, 0.2f * (bb.Y + bb.Height / 2), 0.f); gp.Transform(&sh); gp.GetBounds(&bb); }   // italic: the letters leaned over
            Matrix mx; mx.Translate(cxm - (bb.X + bb.Width / 2), cyc - (bb.Y + bb.Height / 2)); gp.Transform(&mx);
            g.FillPath(&br, &gp); if (stk0 > 0.f) { Color bc; br.GetColor(&bc); Pen sp(bc, emSize * stk0 * 2.f); sp.SetLineJoin(LineJoinRound); g.DrawPath(&sp, &gp); } gp.GetBounds(&bb); return bb;
        };
        auto drawMid = [&](const wchar_t* t, Font& f, float cxm, float yTop, SolidBrush& br) {   // plain text, centred on its advance width
            StringFormat tf(StringFormat::GenericTypographic()); tf.SetFormatFlags(tf.GetFormatFlags() | StringFormatFlagsNoWrap | StringFormatFlagsMeasureTrailingSpaces);
            RectF mb; g.MeasureString(t, -1, &f, PointF(0, 0), &tf, &mb);
            g.DrawString(t, -1, &f, PointF(cxm - mb.Width / 2, yTop), &tf, &br);
        };
        float cxm = w / 2.f + dx; int fst = fst0;
        float inkT, inkB, inkL, inkR;
        if (g_ckStack) {   // hours over minutes
            std::wstring a1, a2; size_t i = 0; while (i < ts.size() && iswdigit(ts[i])) i++;
            a1 = ts.substr(0, i); while (i < ts.size() && !iswdigit(ts[i])) i++; a2 = ts.substr(i);
            float lh = big * 0.95f;
            RectF r1 = drawInk(a1, fam, fst, big, cxm, cy - lh / 2, b1), r2 = drawInk(a2, fam, fst, big, cxm, cy + lh / 2, b1);
            inkT = r1.Y; inkB = r2.Y + r2.Height; inkL = std::min(r1.X, r2.X); inkR = std::max(r1.X + r1.Width, r2.X + r2.Width);
        } else {
            RectF r1 = drawInk(ts, fam, fst, big, cxm, cy, b1);
            inkT = r1.Y; inkB = r1.Y + r1.Height; inkL = r1.X; inkR = r1.X + r1.Width;
        }
        if (g_ckDate) drawMid(db, fd, cxm, inkB + small * 0.85f, b2);
        float glyphTop = inkT;
        bool pipReal = picS && g_picSmall, pipHold = preview && g_picFile2.empty();   // the placeholder shows where it goes until a picture is chosen
        if (pipReal || pipHold) {   // a small picture, stuck to the clock: above it, or on its line to the left or right
            float ps = std::min(w, hh) * 0.17f * (sz < 1.f ? 0.85f + 0.15f * (sz - 0.7f) / 0.3f : 1.f + 0.15f * (sz - 1.f) / 0.35f), gap = hh * 0.03f;
            RectF pr(cxm - ps / 2, std::max(hh * 0.02f, glyphTop - gap - ps), ps, ps);
            if (g_pipPos == 1 || g_pipPos == 2) {
                float pi = std::min(ps, (inkB - inkT) * 1.5f), gx = hh * 0.04f, px = g_pipPos == 1 ? inkL - gx - pi : inkR + gx;
                pr = RectF(std::max(w * 0.02f, std::min(px, w * 0.98f - pi)), (inkT + inkB) / 2 - pi / 2, pi, pi); ps = pi;
            } else if (g_pipPos == 3) {   // free: anywhere on the screen, set by dragging it in the preview
                float fx = w * g_pipFX / 100.f + psx, fy = hh * g_pipFY / 100.f + psy;
                pr = RectF(std::max(0.f, std::min(fx - ps / 2, w - ps)), std::max(0.f, std::min(fy - ps / 2, hh - ps)), ps, ps);
            }
            if (!preview) { g_scPipRc = pr; g_scPipPs = ps; }
            GraphicsPath cp; AddRound(cp, pr, ps * g_pipRound / 100.f);
            if (pipReal && layer) { if (!preview) { g_scPw[1] = (float)picS->GetWidth(); g_scPh[1] = (float)picS->GetHeight(); } }
            else if (pipReal) {
                GraphicsState gs0 = g.Save(); g.SetClip(&cp); g.SetInterpolationMode(moving ? InterpolationModeBilinear : InterpolationModeHighQualityBicubic);
                float pw = (float)picS->GetWidth(), ph = (float)picS->GetHeight();
                if (!preview) { g_scPw[1] = pw; g_scPh[1] = ph; }
                DrawDimmed(g, picS, PicDest(1, pw, ph, pr, 1.f), std::min(1.f, lev + 0.1f));
                g.Restore(gs0);
                if (!preview && g_pvEdit == 2) { Pen op(Color(90, 255, 255, 255), std::max(1.f, 1.5f * g_scale)); op.SetDashStyle(DashStyleDash); g.DrawPath(&op, &cp); }
            } else {
                SolidBrush hb(tone(0.12f)); g.FillPath(&hb, &cp);
                Pen dp(tone(0.5f), std::max(1.f, 1.5f * g_scale)); dp.SetDashStyle(DashStyleDash); g.DrawPath(&dp, &cp);
                Font fp(g_famSemi, std::max(9.f, ps * 0.2f), FontStyleRegular, UnitPixel); SolidBrush tb(tone(0.6f));
                drawMid(L"PiP", fp, pr.X + ps / 2, pr.Y + ps / 2 - ps * 0.13f, tb);
            }
        }
        if (g_ckNow) {   // what's playing, small in the lower left (it drifts a little too)
            std::wstring nt, na; Gdiplus::Bitmap* cv = nullptr; MSess* m = MediaCur();
            if (m && !m->title.empty()) { nt = m->title; na = m->artist; cv = g_cover; }
            else if (preview) { nt = L"Song title"; na = L"Artist"; }
            if (!nt.empty()) {
                const float ns = g_scale * NpScale(g_npSize);   // its size: Small, Medium or Large
                float cs = 48.f * ns, gap = 12.f * ns, tmax = 360.f * ns;   // the same size as on the Party screen
                Font f1(g_famSemi, 14.f * ns, FontStyleRegular, UnitPixel), f2(g_famText, 12.f * ns, FontStyleRegular, UnitPixel);
                RectF m1, m2; { StringFormat mf; mf.SetFormatFlags(StringFormatFlagsNoWrap); g.MeasureString(nt.c_str(), -1, &f1, PointF(0, 0), &mf, &m1); g.MeasureString(na.c_str(), -1, &f2, PointF(0, 0), &mf, &m2); }
                bool hasCv = cv || preview; float tw2 = std::min(tmax, std::max(m1.Width, m2.Width) + 2.f), lead = hasCv ? cs + gap : 0.f, bwid = lead + tw2;
                int np = std::max(0, std::min(9, g_npPos)); if (np == 9) { int c[4] = {5, 6, 7, 8}, n = 0, ok[4]; for (int q = 0; q < 4; q++) if (g_ckDrift || c[q] != gp) ok[n++] = c[q]; np = ok[(seed / 7) % n]; }   // hops between the corners, not the one the clock is in
                static const float nx[9] = {1.f, 1.f, 1.f, 0.f, 2.f, 0.f, 2.f, 0.f, 2.f}, ny[9] = {1.f, 0.f, 2.f, 1.f, 1.f, 0.f, 0.f, 2.f, 2.f};   // 0 start, 1 middle, 2 end
                float x = nx[np] == 0 ? w * 0.03f : nx[np] == 1 ? (w - bwid) / 2 : w * 0.97f - bwid, y = ny[np] == 0 ? hh * 0.04f : ny[np] == 1 ? (hh - cs) / 2 : hh * 0.96f - cs;
                x += psx; y += psy;
                if (np == 0 && gp == 0) { x = cxm - bwid / 2; y = std::min(hh * 0.96f - cs, (g_ckDate ? inkB + small * 0.85f + small * 1.6f : inkB) + hh * 0.05f); }   // centre, with the clock in the centre too: what's playing sits centred below the clock and its date
                if (cv) { GraphicsPath cp; AddRound(cp, RectF(x, y, cs, cs), cs * 0.14f); GraphicsState gs0 = g.Save(); g.SetClip(&cp); g.SetInterpolationMode(InterpolationModeHighQualityBicubic); DrawDimmed(g, cv, RectF(x, y, cs, cs), std::min(1.f, lev + 0.1f)); g.Restore(gs0); }
                
                else if (preview) { GraphicsPath cp; AddRound(cp, RectF(x, y, cs, cs), cs * 0.14f); SolidBrush sb(tone(0.35f)); g.FillPath(&sb, &cp); }
                StringFormat lf; lf.SetAlignment(StringAlignmentNear); lf.SetTrimming(StringTrimmingEllipsisCharacter); lf.SetFormatFlags(StringFormatFlagsNoWrap);
                float tx = x + lead;
                g.DrawString(nt.c_str(), -1, &f1, RectF(tx, y + cs * 0.5f - 21.f * ns, tw2, 20.f * ns), &lf, &b1);
                g.DrawString(na.c_str(), -1, &f2, RectF(tx, y + cs * 0.5f + 1.f * ns, tw2, 18.f * ns), &lf, &b2);
            }
        }
    }
}
static void PaintClock(HWND h, HDC dc) {   // on the black screen
    RECT rc; GetClientRect(h, &rc); int w = rc.right, hh = rc.bottom;
    HDC mdc = CreateCompatibleDC(dc); HBITMAP bm = CreateCompatibleBitmap(dc, w, hh); HGDIOBJ old = SelectObject(mdc, bm);
    { Graphics g(mdc); DrawClockScene(g, w, hh, GetWindowLongPtrW(h, GWLP_USERDATA) >> 1, false); }   // (the seed moves the clock a little each minute)
    BitBlt(dc, 0, 0, w, hh, mdc, 0, 0, SRCCOPY);
    SelectObject(mdc, old); DeleteObject(bm); DeleteDC(mdc);
}

// ---- the full-screen preview on the graphics card. The clock, date and what's playing are drawn by GDI+ (above) into one layer, kept
// as is while a picture moves; the background and the PiP are sent to the graphics card once and only placed there each frame, so a zoom
// or a drag costs almost nothing. It uses the graphics chip that drives the preview's screen (checked each time, so a switched-off GPU
// never matters), falls back to Windows' software renderer, and if none of it works, to the CPU drawing above. Gone when the preview closes.
struct PvGpu { HWND hw = nullptr; int w = 0, h = 0; bool failed = false;
               ID3D11Device* d3d = nullptr; ID2D1Factory1* f = nullptr; ID2D1Device* dev = nullptr; ID2D1DeviceContext* dc = nullptr; IDXGISwapChain1* sc = nullptr;
               ID2D1Bitmap1* target = nullptr, *over = nullptr, *pic[2] = {}; Gdiplus::Bitmap* picFrom[2] = {}; std::wstring picFile[2]; Gdiplus::Bitmap* overCpu = nullptr; ID2D1StrokeStyle* dash = nullptr; };
static PvGpu g_cg;
static void CgFree() {
    auto rel = [](auto*& x) { if (x) { x->Release(); x = nullptr; } };
    if (g_cg.dc) g_cg.dc->SetTarget(nullptr);
    rel(g_cg.dash); rel(g_cg.over); rel(g_cg.pic[0]); rel(g_cg.pic[1]); rel(g_cg.target); rel(g_cg.dc); rel(g_cg.dev); rel(g_cg.f); rel(g_cg.sc); rel(g_cg.d3d);
    delete g_cg.overCpu; g_cg.overCpu = nullptr; g_cg.picFrom[0] = g_cg.picFrom[1] = nullptr; g_cg.picFile[0].clear(); g_cg.picFile[1].clear(); g_cg.hw = nullptr; g_cg.w = g_cg.h = 0;
}
static IDXGIAdapter* CgAdapterFor(HWND hw) {   // the graphics chip wired to the screen this window is on (null: let Windows choose)
    typedef HRESULT (WINAPI* PFN_CDF1)(REFIID, void**);
    static HMODULE dx = LoadLibraryW(L"dxgi.dll"); PFN_CDF1 cf = dx ? (PFN_CDF1)GetProcAddress(dx, "CreateDXGIFactory1") : nullptr;
    IDXGIFactory1* f = nullptr; if (!cf || FAILED(cf(__uuidof(IDXGIFactory1), (void**)&f))) return nullptr;
    HMONITOR hm = MonitorFromWindow(hw, MONITOR_DEFAULTTONEAREST); IDXGIAdapter1* found = nullptr;
    for (UINT i = 0; !found; i++) {
        IDXGIAdapter1* a = nullptr; if (f->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND || !a) break;
        for (UINT o = 0; !found; o++) { IDXGIOutput* out = nullptr; if (a->EnumOutputs(o, &out) == DXGI_ERROR_NOT_FOUND || !out) break; DXGI_OUTPUT_DESC od; if (SUCCEEDED(out->GetDesc(&od)) && od.Monitor == hm) found = a; out->Release(); }
        if (!found) a->Release();
    }
    f->Release(); return found;
}
static bool CgInit(HWND hw, int w, int h) {
    typedef HRESULT (WINAPI* PFN_D3DCD)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
    typedef HRESULT (WINAPI* PFN_D2DCF)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS*, void**);
    static HMODULE d3 = LoadLibraryW(L"d3d11.dll"), d2 = LoadLibraryW(L"d2d1.dll");
    PFN_D3DCD cd = d3 ? (PFN_D3DCD)GetProcAddress(d3, "D3D11CreateDevice") : nullptr; PFN_D2DCF cf = d2 ? (PFN_D2DCF)GetProcAddress(d2, "D2D1CreateFactory") : nullptr;
    if (!cd || !cf) return false;
    IDXGIAdapter* ad = CgAdapterFor(hw); const wchar_t* how = ad ? L"the screen's own graphics chip" : L"Windows' choice";
    HRESULT hr = cd(ad, ad ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &g_cg.d3d, nullptr, nullptr);
    if (ad) ad->Release();
    if (FAILED(hr) && ad) { how = L"Windows' choice"; hr = cd(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &g_cg.d3d, nullptr, nullptr); }
    if (FAILED(hr)) { how = L"Windows' software renderer"; hr = cd(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &g_cg.d3d, nullptr, nullptr); }
    IDXGIDevice* dxd = nullptr; IDXGIAdapter* adp = nullptr; IDXGIFactory2* fac = nullptr; IDXGISurface* surf = nullptr; bool ok = false;
    do {
        if (FAILED(hr) || !g_cg.d3d) break;
        if (FAILED(g_cg.d3d->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxd))) break;
        if (FAILED(cf(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr, (void**)&g_cg.f))) break;
        if (FAILED(g_cg.f->CreateDevice(dxd, &g_cg.dev))) break;
        if (FAILED(g_cg.dev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &g_cg.dc))) break;
        if (FAILED(dxd->GetAdapter(&adp)) || FAILED(adp->GetParent(__uuidof(IDXGIFactory2), (void**)&fac))) break;
        DXGI_SWAP_CHAIN_DESC1 sd = {}; sd.Width = w; sd.Height = h; sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM; sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.BufferCount = 2; sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;   // the copy model, like the Party screen: works with the window's fade-in
        if (FAILED(fac->CreateSwapChainForHwnd(g_cg.d3d, hw, &sd, nullptr, nullptr, &g_cg.sc))) break;
        fac->MakeWindowAssociation(hw, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        if (FAILED(g_cg.sc->GetBuffer(0, __uuidof(IDXGISurface), (void**)&surf))) break;
        D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.f, 96.f);
        if (FAILED(g_cg.dc->CreateBitmapFromDxgiSurface(surf, &bp, &g_cg.target))) break;
        float dashes[2] = {4.f, 3.f};
        g_cg.f->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_LINE_JOIN_MITER, 10.f, D2D1_DASH_STYLE_CUSTOM, 0.f), dashes, 2, &g_cg.dash);
        g_cg.dc->SetDpi(96.f, 96.f);
        ok = true;
    } while (0);
    if (surf) surf->Release(); if (fac) fac->Release(); if (adp) adp->Release(); if (dxd) dxd->Release();
    if (!ok) { CgFree(); return false; }
    g_cg.hw = hw; g_cg.w = w; g_cg.h = h;
    KLog(L"PV", L"preview draws on the graphics card (%s), %dx%d", how, w, h);
    return true;
}
static ID2D1Bitmap1* CgUpload(Gdiplus::Bitmap* src) {   // a GDI+ picture (premultiplied) as a graphics-card picture
    if (!src) return nullptr;
    BitmapData bd; Rect rc(0, 0, (INT)src->GetWidth(), (INT)src->GetHeight()); ID2D1Bitmap1* out = nullptr;
    if (src->LockBits(&rc, ImageLockModeRead, PixelFormat32bppPARGB, &bd) != Ok) return nullptr;
    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
    g_cg.dc->CreateBitmap(D2D1::SizeU(rc.Width, rc.Height), bd.Scan0, bd.Stride, &bp, &out);
    src->UnlockBits(&bd);
    return out;
}
static bool PaintClockGpu(HWND h, LONG_PTR seed) {   // false: draw it the old way
    if (g_cg.failed) return false;
    RECT rc; GetClientRect(h, &rc); int w = rc.right, hh = rc.bottom; if (w < 1 || hh < 1) return false;
    if (g_cg.hw != h || g_cg.w != w || g_cg.h != hh) { CgFree(); if (!CgInit(h, w, hh)) { g_cg.failed = true; KLog(L"PV", L"no graphics card path: the preview draws on the CPU"); return false; } }
    ID2D1DeviceContext* dc = g_cg.dc; bool moving = PvGesturing();
    if (!g_cg.over || !moving) {   // the clock, date, what's playing (and the PiP's place before it has a picture): redrawn only when nothing is moving
        if (!g_cg.overCpu) g_cg.overCpu = new Gdiplus::Bitmap(w, hh, PixelFormat32bppPARGB);
        { Graphics g(g_cg.overCpu); DrawClockScene(g, w, hh, seed, false, 1); }
        BitmapData bd; Rect r2(0, 0, w, hh);
        if (g_cg.overCpu->LockBits(&r2, ImageLockModeRead, PixelFormat32bppPARGB, &bd) == Ok) {
            if (g_cg.over) g_cg.over->CopyFromMemory(nullptr, bd.Scan0, bd.Stride);
            else { D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f); dc->CreateBitmap(D2D1::SizeU(w, hh), bd.Scan0, bd.Stride, &bp, &g_cg.over); }
            g_cg.overCpu->UnlockBits(&bd);
        }
    }
    auto pic = [&](int sl) -> ID2D1Bitmap1* {   // each picture goes to the graphics card once
        Gdiplus::Bitmap* src = ClockPic(sl); const std::wstring& f = sl ? g_picFile2 : g_picFile;
        if (!src) { if (g_cg.pic[sl]) { g_cg.pic[sl]->Release(); g_cg.pic[sl] = nullptr; } g_cg.picFrom[sl] = nullptr; return nullptr; }
        if (g_cg.pic[sl] && g_cg.picFrom[sl] == src && g_cg.picFile[sl] == f) return g_cg.pic[sl];
        if (g_cg.pic[sl]) g_cg.pic[sl]->Release();
        g_cg.pic[sl] = CgUpload(src); g_cg.picFrom[sl] = src; g_cg.picFile[sl] = f; return g_cg.pic[sl];
    };
    const float W = (float)w, H = (float)hh, lw = std::max(1.f, 1.5f * g_scale);
    const D2D1_INTERPOLATION_MODE im = moving ? D2D1_INTERPOLATION_MODE_LINEAR : D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC;   // sharp once it stops
    ID2D1SolidColorBrush* edge = nullptr; dc->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f, 90 / 255.f), &edge);
    dc->SetTarget(g_cg.target); dc->BeginDraw(); dc->Clear(D2D1::ColorF(0, 0, 0, 1));
    if (g_picFull) if (ID2D1Bitmap1* b = pic(0)) {   // the background, placed and dimmed exactly as the CPU drawing does it (dimming = drawn see-through over black)
        D2D1_SIZE_U ps = b->GetPixelSize(); g_scPw[0] = (float)ps.width; g_scPh[0] = (float)ps.height;
        RectF d = PicDest(0, (float)ps.width, (float)ps.height, RectF(0, 0, W, H), g_ckShift ? 1.022f : 1.f);
        if (d.Width >= W) d.X = std::max(W - d.Width, std::min(0.f, d.X + g_scPsx)); else d.X += g_scPsx;
        if (d.Height >= H) d.Y = std::max(H - d.Height, std::min(0.f, d.Y + g_scPsy)); else d.Y += g_scPsy;
        D2D1_RECT_F dr = D2D1::RectF(d.X, d.Y, d.X + d.Width, d.Y + d.Height);
        dc->DrawBitmap(b, &dr, 0.05f + g_picDim / 100.f * 0.55f, im, nullptr, nullptr);
        if (g_pvEdit == 1 && edge) dc->DrawRectangle(dr, edge, lw, g_cg.dash);
    }
    if (g_cg.over) { D2D1_RECT_F all = D2D1::RectF(0, 0, W, H); dc->DrawBitmap(g_cg.over, &all, 1.f, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, nullptr, nullptr); }
    if (g_picSmall && !g_picFile2.empty()) if (ID2D1Bitmap1* b = pic(1)) {   // the PiP, in its rounded frame, over the clock layer as before
        RectF pr = g_scPipRc;
        if (g_pipPos == 3 && g_scPipPs > 0) {   // free: its frame follows a drag here, without redrawing the clock layer
            float ps = g_scPipPs, fx = W * g_pipFX / 100.f + g_scPsx, fy = H * g_pipFY / 100.f + g_scPsy;
            pr = RectF(std::max(0.f, std::min(fx - ps / 2, W - ps)), std::max(0.f, std::min(fy - ps / 2, H - ps)), ps, ps); g_scPipRc = pr;
        }
        D2D1_SIZE_U ps = b->GetPixelSize(); g_scPw[1] = (float)ps.width; g_scPh[1] = (float)ps.height;
        RectF d = PicDest(1, (float)ps.width, (float)ps.height, pr, 1.f);
        float rad = std::min(pr.Width * g_pipRound / 100.f, pr.Width / 2);
        ID2D1RoundedRectangleGeometry* geo = nullptr; g_cg.f->CreateRoundedRectangleGeometry(D2D1::RoundedRect(D2D1::RectF(pr.X, pr.Y, pr.X + pr.Width, pr.Y + pr.Height), rad, rad), &geo);
        if (geo) {
            dc->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), geo), nullptr);
            D2D1_RECT_F dr = D2D1::RectF(d.X, d.Y, d.X + d.Width, d.Y + d.Height);
            dc->DrawBitmap(b, &dr, std::min(1.f, g_scLev + 0.1f), im, nullptr, nullptr);
            dc->PopLayer();
            if (g_pvEdit == 2 && edge) dc->DrawGeometry(geo, edge, lw, g_cg.dash);
            geo->Release();
        }
    }
    if (edge) edge->Release();
    HRESULT hr = dc->EndDraw();
    if (SUCCEEDED(hr)) hr = g_cg.sc->Present(1, 0);   // at the screen's refresh: one frame per refresh, never a queue
    if (FAILED(hr)) {   // the graphics chip changed, reset or was switched off: start again on whatever is there now
        KLog(L"PV", L"graphics card lost (0x%08lX): starting again", (unsigned long)hr);
        CgFree(); InvalidateRect(h, nullptr, FALSE);
    }
    return true;
}
static bool g_pvPanel_alive();
static void PvRaise();
static void PvChanged();
static void PvEditSet(int e);   // which picture is being adjusted on the preview (0 none, 1 the background, 2 the PiP); the panel follows
static DWORD g_ckFadeT0 = 0;
// ---- adjusting a picture on the preview, the way a photo app does: the wheel zooms in eased steps around the mouse, a touchpad pinch
// zooms with the fingers (Windows sends it as Ctrl + very small wheel steps), two fingers move it, and dragging moves it too
static float g_pzT = 100; static int g_pzSlot = 0; static PointF g_pzAt; static bool g_pzAnim = false;   // the eased wheel zoom: where it's going, for which picture, around which point
static int g_pvFrames = 0; static float g_pvFrameSum = 0, g_pvFrameMax = 0;   // how long the preview's frames took while a picture moved (logged once it stops)
static DWORD g_pvGestT = 0;   // the last gesture: small copies keep it smooth while it moves, the sharp picture and the save come once it stops
static bool PvGesturing() { return g_pzAnim || g_pvDragging || GetTickCount() - g_pvGestT < 180; }
static RectF PicFrame(HWND h, int sl) { RECT cr; GetClientRect(h, &cr); return sl == 0 ? RectF(0, 0, (float)cr.right, (float)cr.bottom) : g_scPipRc; }
static float PicExtra(int sl) { return sl == 0 && g_ckShift ? 1.022f : 1.f; }   // just enough beyond the screen for the pixel shift (0.6% of the width each way): no edge ever shows
static void PicClampPan(int sl, RectF fr) {   // the background can't be pulled past its edges once it covers the screen (it's drawn that way, so moving further did nothing)
    g_picX[sl] = std::max(-1000.f, std::min(1000.f, g_picX[sl])); g_picY[sl] = std::max(-1000.f, std::min(1000.f, g_picY[sl]));
    if (sl != 0 || fr.Width < 1 || fr.Height < 1) return;
    RectF d = PicDest(0, g_scPw[0], g_scPh[0], fr, PicExtra(0));
    auto lim = [&](float& v, float frw, float size) { if (size < frw) return; float half = (size - frw) / 2 / frw * 1000.f; v = std::max(-half, std::min(half, v)); };
    lim(g_picX[0], fr.Width, d.Width / PicExtra(0)); lim(g_picY[0], fr.Height, d.Height / PicExtra(0));   // (not into the pixel shift's margin)
}
static void PicZoomAt(int sl, float z, PointF at, RectF fr) {   // a new zoom, keeping the point under the mouse (or between the fingers) where it is
    z = std::max(sl == 0 ? 100.f : 25.f, std::min(400.f, z));
    if (fr.Width < 1 || fr.Height < 1 || g_scPw[sl] <= 0 || g_scPh[sl] <= 0) { g_picZ[sl] = z; return; }
    RectF d0 = PicDest(sl, g_scPw[sl], g_scPh[sl], fr, PicExtra(sl));
    float u = (at.X - d0.X) / std::max(1.f, d0.Width), v = (at.Y - d0.Y) / std::max(1.f, d0.Height);
    g_picZ[sl] = z;
    RectF d1 = PicDest(sl, g_scPw[sl], g_scPh[sl], fr, PicExtra(sl));
    g_picX[sl] += (at.X - u * d1.Width - d1.X) / fr.Width * 1000.f; g_picY[sl] += (at.Y - v * d1.Height - d1.Y) / fr.Height * 1000.f;
    PicClampPan(sl, fr);
}
static int PvPicAt(int x, int y) {   // which picture is under a point of the preview (the PiP is on top)
    if (g_picSmall && !g_picFile2.empty() && x >= g_scPipRc.X && x < g_scPipRc.X + g_scPipRc.Width && y >= g_scPipRc.Y && y < g_scPipRc.Y + g_scPipRc.Height) return 2;
    if (g_picFull && !g_picFile.empty()) return 1;
    return 0;
}
static LARGE_INTEGER g_pzQ = {};   // when the eased zoom last stepped
static void PvGestureTick(HWND h);
static void PvZoomStep(HWND h) {   // the eased wheel zoom, by the time that passed (not per tick): smooth at any refresh rate, and the same speed on every screen
    if (!g_pzAnim) return;
    LARGE_INTEGER q, fq; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&fq);
    float dt = g_pzQ.QuadPart ? std::min(0.05f, (float)(q.QuadPart - g_pzQ.QuadPart) / (float)fq.QuadPart) : 1 / 120.f; g_pzQ = q;
    float z = g_picZ[g_pzSlot], r = logf(g_pzT / std::max(1.f, z));
    if (fabsf(r) < 0.002f || !g_pvEdit) { if (g_pvEdit) PicZoomAt(g_pzSlot, g_pzT, g_pzAt, PicFrame(h, g_pzSlot)); g_pzAnim = false; g_pzQ.QuadPart = 0; KillTimer(h, 3); }
    else PicZoomAt(g_pzSlot, z * expf(r * (1 - expf(-dt / 0.06f))), g_pzAt, PicFrame(h, g_pzSlot));   // most of the way in ~0.15 s, in proportion (1x to 2x feels like 2x to 4x)
    PvGestureTick(h);
}
static void PvGestureTick(HWND h) { g_pvGestT = GetTickCount(); SetTimer(h, 4, 220, nullptr); InvalidateRect(h, nullptr, FALSE); }   // timer 4: it stopped, so redraw sharp and save
static void PvWheel(HWND h, int delta, bool horiz, bool ctrl, POINT pt) {   // pt: in the preview's own coordinates
    int at = PvPicAt(pt.x, pt.y), e = at ? at : g_pvEdit;
    if (!e || (e == 2 && (!g_picSmall || g_picFile2.empty())) || (e == 1 && (!g_picFull || g_picFile.empty()))) return;
    if (e != g_pvEdit) PvEditSet(e);
    int sl = e - 1; RectF fr = PicFrame(h, sl);
    if (at != e) pt = POINT{(LONG)(fr.X + fr.Width / 2), (LONG)(fr.Y + fr.Height / 2)};
    bool fine = delta % WHEEL_DELTA != 0;   // a precision touchpad (or a free-spinning wheel) sends small steps; a mouse wheel sends whole notches
    if (horiz || (fine && !ctrl)) {   // two fingers: move it, the way the fingers go
        float px = horiz ? -delta / 120.f * S(60) : 0, py = horiz ? 0 : delta / 120.f * S(60);
        g_pzAnim = false; KillTimer(h, 3);
        g_picX[sl] += px / std::max(1.f, fr.Width) * 1000.f; g_picY[sl] += py / std::max(1.f, fr.Height) * 1000.f; PicClampPan(sl, fr);
    } else if (fine) {   // a pinch: straight away, so it stays under the fingers
        g_pzAnim = false; KillTimer(h, 3);
        PicZoomAt(sl, g_picZ[sl] * powf(1.25f, delta / 120.f), PointF((float)pt.x, (float)pt.y), fr);
    } else {   // a wheel notch: 12% further each notch, eased there around the mouse (notches in a row add up)
        float from = g_pzAnim && g_pzSlot == sl ? g_pzT : g_picZ[sl];
        g_pzT = std::max(25.f, std::min(400.f, from * powf(1.12f, delta / 120.f))); g_pzSlot = sl; g_pzAt = PointF((float)pt.x, (float)pt.y);
        if (!g_pzAnim) { g_pzAnim = true; g_pzQ.QuadPart = 0; SetTimer(h, 3, 16, nullptr); InvalidateRect(h, nullptr, FALSE); }   // each frame steps it (below); the timer only keeps it going if frames stop
    }
    PvGestureTick(h);
}
static LRESULT CALLBACK ClockPrevProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        LARGE_INTEGER q0, q1, fq; QueryPerformanceCounter(&q0);
        if (!PaintClockGpu(h, GetWindowLongPtrW(h, GWLP_USERDATA) >> 1)) PaintClock(h, dc);
        EndPaint(h, &ps);
        QueryPerformanceCounter(&q1); QueryPerformanceFrequency(&fq);
        if (PvGesturing()) { float ms = (float)(q1.QuadPart - q0.QuadPart) * 1000.f / (float)fq.QuadPart; g_pvFrames++; g_pvFrameSum += ms; g_pvFrameMax = std::max(g_pvFrameMax, ms); }
        PvZoomStep(h);   // the next step of a wheel zoom, right after this frame went out at the screen's refresh
        return 0;
    }
    case WM_TIMER:
        if (wp == 2) { float t = std::min(1.f, (GetTickCount() - g_ckFadeT0) / 260.f); SetLayeredWindowAttributes(h, 0, (BYTE)(255 * t), LWA_ALPHA); if (t >= 1) KillTimer(h, 2); return 0; }
        if (wp == 3) { PvZoomStep(h); return 0; }
        if (wp == 4) { if (PvGesturing()) return 0; KillTimer(h, 4);
            if (g_pvFrames) { KLog(L"PV", L"picture moved: %d frames, %.1f ms each on average, slowest %.1f ms (%s)", g_pvFrames, g_pvFrameSum / g_pvFrames, g_pvFrameMax, g_cg.dc && !g_cg.failed ? L"graphics card" : L"CPU"); g_pvFrames = 0; g_pvFrameSum = g_pvFrameMax = 0; }
            SaveSettings(); InvalidateRect(h, nullptr, FALSE); PvChanged(); return 0; }   // it stopped: sharp again, saved, and the panel's sliders catch up
        if (!g_pvPanel_alive()) DestroyWindow(h); else InvalidateRect(h, nullptr, FALSE); return 0;   // the minute changes, or the preview panel was closed
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_SETCURSOR: {   // over the picture being adjusted: it moves; over another picture: a click picks it
        POINT pt; GetCursorPos(&pt); ScreenToClient(h, &pt); int at = PvPicAt(pt.x, pt.y);
        SetCursor(LoadCursor(nullptr, g_pvDragging || (at && at == g_pvEdit) ? IDC_SIZEALL : at ? IDC_HAND : IDC_ARROW)); return TRUE;
    }
    case WM_LBUTTONDOWN: {   // a click on a picture adjusts it; a click where there is none stops (only Close or Esc ends the preview)
        PvRaise();   // the panel stays on top and keeps the keys
        int at = PvPicAt((short)LOWORD(lp), (short)HIWORD(lp));
        if (at != g_pvEdit) PvEditSet(at);
        if (g_pvEdit) { g_pzAnim = false; KillTimer(h, 3); g_pvDragging = true; g_pvDragLast = {(short)LOWORD(lp), (short)HIWORD(lp)}; SetCapture(h); }
        return 0;
    }
    case WM_MOUSEMOVE:
        if (g_pvDragging && g_pvEdit) {
            int mx = (short)LOWORD(lp), my = (short)HIWORD(lp); float dx = (float)(mx - g_pvDragLast.x), dy = (float)(my - g_pvDragLast.y); g_pvDragLast = {mx, my};
            RECT cr; GetClientRect(h, &cr); float cw = (float)cr.right, ch = (float)cr.bottom;
            if (g_pvEdit == 2 && !g_pvPipCrop && g_pipPos == 3) {   // a free PiP: dragging moves the frame itself, pixel by pixel
                g_pipFX = std::max(0.f, std::min(100.f, g_pipFX + dx / cw * 100.f)); g_pipFY = std::max(0.f, std::min(100.f, g_pipFY + dy / ch * 100.f));
            } else {
                int sl = g_pvEdit == 1 ? 0 : 1; RectF fr = sl == 0 ? RectF(0, 0, cw, ch) : g_scPipRc;
                g_picX[sl] += dx / std::max(1.f, fr.Width) * 1000.f; g_picY[sl] += dy / std::max(1.f, fr.Height) * 1000.f; PicClampPan(sl, fr);
            }
            g_pvGestT = GetTickCount(); InvalidateRect(h, nullptr, FALSE); return 0;
        }
        break;
    case WM_LBUTTONUP: if (g_pvDragging) { g_pvDragging = false; ReleaseCapture(); PvGestureTick(h); } return 0;
    case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: {
        POINT pt = {(short)LOWORD(lp), (short)HIWORD(lp)}; ScreenToClient(h, &pt);   // (wheel positions come in screen coordinates)
        PvWheel(h, GET_WHEEL_DELTA_WPARAM(wp), msg == WM_MOUSEHWHEEL, (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) != 0, pt); return 0;
    }
    case WM_DESTROY: KillTimer(h, 1); KillTimer(h, 3); KillTimer(h, 4); g_pzAnim = false; if (g_cg.hw == h) CgFree(); g_cg.failed = false; if (g_clockPrev == h) g_clockPrev = nullptr; return 0;   // the graphics card's copies go with it
    }
    return DefWindowProcW(h, msg, wp, lp);
}
// ---------------------------------------------------------------- the preview panel: one translucent panel over a full-screen preview of the clock screen or the Party screen,
// with a Clock | Party switch. Every option of the shown screen is in it, so changes show up at once and nothing hides the picture (it can be hidden with the arrow).
static HWND g_pvPanel = nullptr; static int g_pvView = 0;   // 0 clock, 1 party
static bool g_pvHidden = false, g_pvManual = false, g_pvDrag = false; static int g_pvStep = 0;   // g_pvStep: the id of the size or brightness slider being dragged
static float g_pvScroll = 0, g_pvScrollT = 0, g_pvHeadH = 0, g_pvContentH = 0, g_pvViewH = 0, g_pvSbOff = 0; static bool g_pvSecOpen[3] = {true, false, false}; static float g_pvSecA[3] = {1.f, 0.f, 0.f}; static int g_pvSb = 0;   // the panel scrolls: eased towards a target; sections (clock, background, PiP) fold
static int g_pvOpen = -1, g_pvHot = -1, g_pvW = 0, g_pvH = 0; static POINT g_pvPos = {0, 0}, g_pvDragOff = {0, 0};
struct PvRow { int kind; int id; int idx; std::wstring label, val; RectF r; bool on; float clipB = 0; };   // kinds: 10 Clock tab, 11 Party tab, 12 hide arrow, 13 Close, 1 dropdown row, 7 dropdown button, 2 switch, 4 note, 9 tab of a choice, 14 label, 16 colour,
                                                                                                    // 20 header switch, 22 button (icon when val is set), 24 folding header, 26 card, 30 slider, 31 italic, 32 picture
static std::vector<PvRow> g_pvRows;
static const wchar_t* PV_POS[10] = {L"Centre", L"Top", L"Bottom", L"Left", L"Right", L"Top left", L"Top right", L"Bottom left", L"Bottom right", L"Move around"};
static void PvDestroyScenes();
static DWORD g_pvOpenT = 0;
static HWND g_pvOld = nullptr;   // the scene being left stays under the new one until it has faded in
static void PvFlushOld() { if (g_pvOld && IsWindow(g_pvOld)) DestroyWindow(g_pvOld); g_pvOld = nullptr; if (g_pvPanel) KillTimer(g_pvPanel, 5); }
static void PvClose() {
    if (!g_pvPanel && !g_pvMode) return;
    HWND p = g_pvPanel; g_pvPanel = nullptr;
    PvDestroyScenes(); g_pvMode = false; g_pvEdit = 0; g_pvDragging = false;
    if (p) DestroyWindow(p);
    g_pvOpen = -1;
    if (g_set && IsWindow(g_set)) InvalidateRect(g_set, nullptr, FALSE);
}
static void PvDestroyScenes() {
    PvFlushOld();
    if (g_clockPrev) DestroyWindow(g_clockPrev);
    if (g_party) DestroyWindow(g_party);   // straight away: a preview doesn't fade out
}
static std::vector<std::wstring> PvOpts(int id) {
    switch (id) {
    case 40: return {L"Normal", L"Stacked"};
    case 52: return {L"Extra thin", L"Thin", L"Light", L"Regular", L"Bold", L"Extra bold"};
    case 53: return CkFonts();
    case 41: return {L"Small", L"Medium", L"Large"};
    case 42: return {L"Dim", L"Medium", L"Bright"};
    case 43: return {L"Grey", L"Warm", L"Cool", L"Accent"};
    case 44: return {L"12-hour", L"24-hour"};
    case 46: case 47: return std::vector<std::wstring>(PV_POS, PV_POS + 10);
    case 49: return {L"Above", L"Left", L"Right", L"Free"};
    case 56: return std::vector<std::wstring>(PV_POS, PV_POS + 9);
    case 51: return {L"Move", L"Crop"};
    case 58: case 62: return {L"Small", L"Medium", L"Large"};
    case 19: return {PARTY_LOOKS[0], PARTY_LOOKS[1], PARTY_LOOKS[2], PARTY_LOOKS[3]};
    case 27: return {L"Album cover", L"Rainbow"};
    }
    return {};
}
static int PvCur(int id) {
    switch (id) {
    case 40: return g_ckStack; case 52: return g_ckWt; case 53: return CkFontIdx();
    case 41: return g_ckSize; case 42: return g_ckBright; case 43: return g_ckColour; case 44: return g_ckHour == 2 ? 1 : 0;
    case 46: return g_ckDrift ? 9 : g_ckPos; case 47: return g_npPos; case 49: return g_pipPos; case 56: return g_partyNp; case 19: return g_partyLook; case 27: return g_partyCover ? 0 : 1; case 50: return g_pipRound * 2; case 54: case 55: return (int)lroundf(logf(std::max(25.f, g_picZ[id - 54]) / 25.f) / logf(16.f) * 100.f); case 51: return g_pvPipCrop; case 57: return g_picDim; case 58: return g_npSize; case 62: return g_partyNpSize;
    }
    return 0;
}
static void PvChanged();
static HWND g_cp = nullptr; static float g_cpH = 0.6f, g_cpS = 1.f, g_cpV = 1.f; static int g_cpDrag = 0;   // the colour picker: hue, saturation, value; what is being dragged
static Gdiplus::Bitmap* g_cpSV = nullptr; static float g_cpSVh = -1.f;
static void CpRgb(float h, float s2, float v, int& r, int& g2, int& b) {
    float hh = fmodf(h, 1.f) * 6.f; int i = (int)hh; float f = hh - i, p = v * (1 - s2), q = v * (1 - s2 * f), t = v * (1 - s2 * (1 - f)), R, G, B;
    switch (i % 6) { case 0: R = v; G = t; B = p; break; case 1: R = q; G = v; B = p; break; case 2: R = p; G = v; B = t; break; case 3: R = p; G = q; B = v; break; case 4: R = t; G = p; B = v; break; default: R = v; G = p; B = q; }
    r = (int)lroundf(R * 255); g2 = (int)lroundf(G * 255); b = (int)lroundf(B * 255);
}
static void CpFromRgb(int r, int g2, int b) {
    float R = r / 255.f, G = g2 / 255.f, B = b / 255.f, mx = std::max(R, std::max(G, B)), mn = std::min(R, std::min(G, B)), d = mx - mn, h = 0;
    if (d > 0) { if (mx == R) h = fmodf((G - B) / d, 6.f); else if (mx == G) h = (B - R) / d + 2; else h = (R - G) / d + 4; h /= 6.f; if (h < 0) h += 1.f; }
    g_cpH = d > 0 ? h : g_cpH; g_cpS = mx > 0 ? d / mx : 0; g_cpV = mx;
}
static void CpCommit() {
    int r, g2, b; CpRgb(g_cpH, g_cpS, g_cpV, r, g2, b);
    g_ckCustom = RGB(r, g2, b); g_ckColour = 8; SaveSettings();
    if (g_clockPrev) InvalidateRect(g_clockPrev, nullptr, FALSE);
    if (g_set && IsWindow(g_set)) InvalidateRect(g_set, nullptr, FALSE);
    PvChanged();
    if (g_cp) InvalidateRect(g_cp, nullptr, FALSE);
}
static RectF CpSVRect() { return RectF(S(16), S(16), S(232), S(140)); }
static RectF CpHueRect() { return RectF(S(16), S(16) + S(140) + S(14), S(232), S(14)); }
static RectF CpDoneRect() { return RectF(S(264) - S(16) - S(72), S(16) + S(140) + S(14) + S(14) + S(16), S(72), S(30)); }
static void CpPaint(HWND h, HDC dc) {
    int W = (int)lroundf(S(264)), H = (int)lroundf(S(16) + S(140) + S(14) + S(14) + S(16) + S(30) + S(16));
    Bitmap bmp(W, H, PixelFormat32bppPARGB); Graphics g(&bmp);
    g.SetSmoothingMode(SmoothingModeAntiAlias); g.SetTextRenderingHint(TextRenderingHintAntiAlias);
    g.Clear(T.dark ? Color(255, 38, 38, 40) : Color(255, 250, 250, 250));
    RectF sv = CpSVRect(), hu = CpHueRect();
    if (!g_cpSV || g_cpSVh != g_cpH) {   // the saturation / value square for this hue, small and stretched up
        delete g_cpSV; g_cpSV = new Gdiplus::Bitmap(64, 40, PixelFormat32bppARGB); g_cpSVh = g_cpH;
        for (int yy = 0; yy < 40; yy++) for (int xx = 0; xx < 64; xx++) { int r, g2, b; CpRgb(g_cpH, xx / 63.f, 1.f - yy / 39.f, r, g2, b); g_cpSV->SetPixel(xx, yy, Color(255, r, g2, b)); }
    }
    { GraphicsPath p; AddRound(p, sv, S(6)); GraphicsState gs = g.Save(); g.SetClip(&p); g.SetInterpolationMode(InterpolationModeHighQualityBilinear); g.SetPixelOffsetMode(PixelOffsetModeHalf);
      g.DrawImage(g_cpSV, sv, 0, 0, 64, 40, UnitPixel); g.Restore(gs); }
    { float cx = sv.X + g_cpS * sv.Width, cy = sv.Y + (1 - g_cpV) * sv.Height; Pen o(Color(120, 0, 0, 0), S(3.f)), w(Color(255, 255, 255, 255), S(1.8f)); g.DrawEllipse(&o, cx - S(6), cy - S(6), S(12), S(12)); g.DrawEllipse(&w, cx - S(6), cy - S(6), S(12), S(12)); }
    { GraphicsPath p; AddRound(p, hu, S(7)); LinearGradientBrush lb(PointF(hu.X, 0), PointF(hu.X + hu.Width, 0), Color(255, 255, 0, 0), Color(255, 255, 0, 0));
      Color cs[7] = {Color(255, 255, 0, 0), Color(255, 255, 255, 0), Color(255, 0, 255, 0), Color(255, 0, 255, 255), Color(255, 0, 0, 255), Color(255, 255, 0, 255), Color(255, 255, 0, 0)};
      REAL pos[7] = {0, 1 / 6.f, 2 / 6.f, 3 / 6.f, 4 / 6.f, 5 / 6.f, 1}; lb.SetInterpolationColors(cs, pos, 7); g.FillPath(&lb, &p);
      float hx = hu.X + g_cpH * hu.Width, hy = hu.Y + hu.Height / 2; Pen o(Color(120, 0, 0, 0), S(3.f)), w(Color(255, 255, 255, 255), S(2.f)); g.DrawEllipse(&o, hx - S(7), hy - S(7), S(14), S(14)); g.DrawEllipse(&w, hx - S(7), hy - S(7), S(14), S(14)); }
    int r, g2, b; CpRgb(g_cpH, g_cpS, g_cpV, r, g2, b);
    RectF dn = CpDoneRect(); float ry = dn.Y;
    { SolidBrush sb(Color(255, r, g2, b)); g.FillEllipse(&sb, S(16), ry + S(1), S(28), S(28)); Pen rp(T.subtle3, S(1.f)); g.DrawEllipse(&rp, S(16), ry + S(1), S(28), S(28)); }
    wchar_t hex[16]; swprintf(hex, 16, L"#%02X%02X%02X", r, g2, b);
    Text(g, hex, g_fName, T.t1, RectF(S(54), ry, S(110), S(30)));
    POINT pt; GetCursorPos(&pt); ScreenToClient(h, &pt); bool hot = pt.x >= dn.X && pt.x < dn.X + dn.Width && pt.y >= dn.Y && pt.y < dn.Y + dn.Height;
    FillRound(g, hot ? T.subtle3 : T.subtle2, dn, S(6)); Text(g, L"Done", g_fName, T.t1, dn, StringAlignmentCenter);
    Graphics wg(dc); wg.DrawImage(&bmp, 0, 0);
}
static void CpMove(HWND h, int x, int y) {
    (void)h; RectF sv = CpSVRect(), hu = CpHueRect();
    if (g_cpDrag == 1) { g_cpS = std::max(0.f, std::min(1.f, (x - sv.X) / sv.Width)); g_cpV = 1.f - std::max(0.f, std::min(1.f, (y - sv.Y) / sv.Height)); CpCommit(); }
    else if (g_cpDrag == 2) { g_cpH = std::max(0.f, std::min(0.9999f, (x - hu.X) / hu.Width)); CpCommit(); }
}
static LRESULT CALLBACK CpProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); CpPaint(h, dc); EndPaint(h, &ps); return 0; }
    case WM_LBUTTONDOWN: {
        float x = (float)(short)LOWORD(lp), y = (float)(short)HIWORD(lp); RectF sv = CpSVRect(), hu = CpHueRect(), dn = CpDoneRect();
        if (x >= dn.X && x < dn.X + dn.Width && y >= dn.Y && y < dn.Y + dn.Height) { DestroyWindow(h); return 0; }
        if (x >= sv.X - S(6) && x <= sv.X + sv.Width + S(6) && y >= sv.Y - S(6) && y <= sv.Y + sv.Height + S(6)) g_cpDrag = 1;
        else if (x >= hu.X - S(8) && x <= hu.X + hu.Width + S(8) && y >= hu.Y - S(8) && y <= hu.Y + hu.Height + S(8)) g_cpDrag = 2;
        if (g_cpDrag) { SetCapture(h); CpMove(h, (int)x, (int)y); }
        return 0;
    }
    case WM_MOUSEMOVE: if (g_cpDrag) CpMove(h, (short)LOWORD(lp), (short)HIWORD(lp)); else InvalidateRect(h, nullptr, FALSE); return 0;
    case WM_LBUTTONUP: if (g_cpDrag) { g_cpDrag = 0; ReleaseCapture(); } return 0;
    case WM_ACTIVATE: if (LOWORD(wp) == WA_INACTIVE && !g_cpDrag) DestroyWindow(h); return 0;
    case WM_KEYDOWN: if (wp == VK_ESCAPE || wp == VK_RETURN) { DestroyWindow(h); return 0; } break;
    case WM_DESTROY: if (g_cp == h) g_cp = nullptr; delete g_cpSV; g_cpSV = nullptr; g_cpSVh = -1.f; return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}
static void OpenColourPicker() {   // the app's own colour picker: drag in the square and along the hue bar, the clock follows live
    if (g_cp) { DestroyWindow(g_cp); return; }
    static bool reg = false;
    if (!reg) { WNDCLASSW wc = {}; wc.lpfnWndProc = CpProc; wc.hInstance = g_inst; wc.lpszClassName = L"KnobColourPick"; wc.hCursor = LoadCursor(nullptr, IDC_ARROW); RegisterClassW(&wc); reg = true; }
    CpFromRgb(GetRValue(g_ckCustom), GetGValue(g_ckCustom), GetBValue(g_ckCustom));
    int W = (int)lroundf(S(264)), H = (int)lroundf(S(16) + S(140) + S(14) + S(14) + S(16) + S(30) + S(16));
    POINT pt; GetCursorPos(&pt); HMONITOR hm = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST); MONITORINFO mi = {sizeof(mi)}; GetMonitorInfoW(hm, &mi);
    int x = std::max<int>(mi.rcWork.left, std::min<int>(pt.x - W / 2, mi.rcWork.right - W)), y = pt.y + (int)S(16);
    if (y + H > mi.rcWork.bottom) y = pt.y - H - (int)S(16);
    y = std::max<int>(mi.rcWork.top, y);
    g_cp = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"KnobColourPick", L"", WS_POPUP, x, y, W, H, nullptr, nullptr, g_inst, nullptr);
    if (!g_cp) return;
    DWORD pref = 2; DwmSetWindowAttribute(g_cp, 33, &pref, sizeof(pref));   // rounded corners, like the flyouts
    BOOL dark = T.dark; DwmSetWindowAttribute(g_cp, 20, &dark, sizeof(dark));
    ShowWindow(g_cp, SW_SHOW); SetForegroundWindow(g_cp);
}
// ---------------------------------------------------------------- the earbuds window
// What the maker's phone app sets, beside the panel, as tall as the panel and always the same size. Battery and noise control stay at
// the top; the rest is a few sections of which one is open, so the window is always full and never long. A realme speaker uses the same
// window with the little it has. Drawn and laid out in one pass (BwDraw): each control also leaves its click area, so the two never
// disagree. Only what the connected device answered is shown.
enum { BW_CLOSE = 1, BW_RETRY, BW_ANC, BW_LEVEL, BW_EQ, BW_CEQ, BW_BASS, BW_BASSLV, BW_SPATIAL, BW_LAG, BW_INEAR, BW_DUAL, BW_DEV, BW_CODEC, BW_GTAB, BW_GSET, BW_RING, BW_FIT, BW_SEC, BW_DEVS, BW_MENU, BW_NOMENU, BW_PIC, BW_PICX, BW_REQ, BW_RLAG };
enum { BS_SOUND, BS_CONN, BS_TOUCH, BS_FIND, BS_N };
struct BwHit { RectF r; int id, k; };
struct BwTw { float from, to, now; DWORD t0; };
static HWND g_bw = nullptr; static int g_bwDev = 1; static Canvas g_cvBw; static std::vector<BwHit> g_bwHits; static std::map<int, BwTw> g_bwTw;
static int g_bwHov = -1, g_bwHovK = 0, g_bwDrag = 0, g_bwDragK = 0, g_bwGTab = 0, g_bwRingAsk = -1; static DWORD g_bwRingT = 0;
static bool g_bwMoving = false, g_bwGone = false, g_bwDevs = false; static std::wstring g_bwName;
static int g_bwSec = BS_SOUND; static float g_bwFrom[BS_N] = {1, 0, 0, 0}, g_bwK[BS_N] = {1, 0, 0, 0}; static DWORD g_bwSecT = 0;   // the open section, and how open each one is
static float g_bwScroll = 0, g_bwScrollTo = 0, g_bwOver = 0;   // the open section's own scroll, when it holds more than fits
static int g_bwMenu = 0, g_bwMenuK = 0;   // the open list: which choice it is for (BW_EQ, BW_GSET, BW_REQ) and its key
static int g_bwInX = 0, g_bwInY = 0, g_bwInFrom = 0; static DWORD g_bwInT = 0;   // coming out from the panel's side
static Gdiplus::Bitmap* g_bwPic = nullptr; static std::wstring g_bwPicKey;
static const float BW_W = 340, BW_HEAD = 46;
static float BwCubic(DWORD t0, DWORD ms) { float p = std::min(1.f, (GetTickCount() - t0) / (float)ms); return p < .5f ? 4 * p * p * p : 1 - powf(-2 * p + 2, 3) / 2; }   // slow-fast-slow, like the speaker rows
static float BwEase(int key, float to) {   // a value on its way to where it should be
    DWORD now = GetTickCount(); auto it = g_bwTw.find(key);
    if (it == g_bwTw.end()) { g_bwTw[key] = {to, to, to, now}; return to; }
    BwTw& w = it->second; if (w.to != to) { w.from = w.now; w.to = to; w.t0 = now; }
    w.now = w.from + (w.to - w.from) * BwCubic(w.t0, 200); if (now - w.t0 < 200) g_bwMoving = true;
    return w.now;
}
static const wchar_t* BudsAct(int a) {
    switch (a) {
    case 1: return L"Nothing"; case 2: return L"Play / pause"; case 8: return L"Previous"; case 9: return L"Next"; case 11: return L"Assistant"; case 17: return L"Low lag on / off";
    case 18: return L"Volume up"; case 19: return L"Volume down"; case 23: return L"Volume"; case 10: return L"All noise modes"; case 22: return L"Cancel / transparent"; case 20: return L"Cancel / off"; case 21: return L"Transparent / off";
    default: return L"Set in the phone app"; }
}
struct BudsGes { int part, type; const wchar_t* n; std::vector<int> o; };
static const std::vector<BudsGes>& BudsGestures() {   // what each tap can do (part 2 and 3 the earbuds, 4 the smart dial)
    static const std::vector<BudsGes> GD = {
        {2, 2, L"Double tap", {2, 9, 8, 11, 1}}, {2, 3, L"Triple tap", {9, 8, 11, 1}}, {2, 7, L"Tap and hold", {22, 20, 21, 10, 11, 1}}, {2, 9, L"Double tap, hold", {18, 19, 11, 1}},
        {4, 1, L"Press", {2, 9, 8, 11, 17, 1}}, {4, 2, L"Double press", {2, 9, 8, 11, 17, 1}}, {4, 3, L"Triple press", {2, 9, 8, 11, 17, 1}}, {4, 7, L"Press and hold", {22, 20, 21, 10, 11, 17, 1}}, {4, 10, L"Turn", {23, 1}}};
    return GD;
}
static const wchar_t* BudsEqName(int k) { static const wchar_t* n[7] = {L"Dirac", L"Rock", L"Electronic", L"Pop", L"Vocals", L"Classical", L"Custom"}; return k >= 0 && k < 7 ? n[k] : L"\u2013"; }
static const wchar_t* RmEqName(int k) { static const wchar_t* n[3] = {L"Bass Boost+", L"Dynamic", L"Bright"}; return k >= 0 && k < 3 ? n[k] : L"Another one"; }   // in the order the maker lists them
static bool BwPro2() { return ToLower(g_bwName).find(L"buds pro 2") != std::wstring::npos; }
static std::vector<std::pair<int, const wchar_t*>> BwMenuItems(int& sel) {
    std::vector<std::pair<int, const wchar_t*>> v; sel = -1;
    if (g_bwMenu == BW_EQ) { for (int k : {0, 3, 1, 2, 4, 5, 6}) v.push_back({k, BudsEqName(k)}); sel = g_buds.eq; }
    else if (g_bwMenu == BW_REQ) { for (int k : {0, 1, 2}) v.push_back({k, RmEqName(k)}); sel = g_rm.eq; }
    else if (g_bwMenu == BW_GSET) { int part = g_bwMenuK >> 16; for (auto& d : BudsGestures()) if (d.part == (part == 4 ? 4 : 2) && d.type == (g_bwMenuK & 0xFF)) for (int a : d.o) v.push_back({a, BudsAct(a)}); auto it = g_buds.ges.find(g_bwMenuK); if (it != g_buds.ges.end()) sel = it->second; }
    return v;
}
static Gdiplus::Bitmap* BwPicture(int w, int h) {   // your picture, fitted once to the size it's drawn at
    const std::wstring& f = g_devPic[g_bwDev - 1]; std::wstring key = f.empty() ? L"" : f + L"|" + std::to_wstring(w);
    if (key == g_bwPicKey) return g_bwPic;
    delete g_bwPic; g_bwPic = nullptr; g_bwPicKey = key; if (f.empty()) return nullptr;
    Gdiplus::Bitmap src(f.c_str()); int sw = src.GetLastStatus() == Ok ? (int)src.GetWidth() : 0, sh = sw ? (int)src.GetHeight() : 0; if (!sw || !sh) return nullptr;
    g_bwPic = new Gdiplus::Bitmap(w, h, PixelFormat32bppPARGB); Graphics g(g_bwPic); g.SetInterpolationMode(InterpolationModeHighQualityBicubic); g.SetPixelOffsetMode(PixelOffsetModeHalf); g.SetSmoothingMode(SmoothingModeAntiAlias);
    float k = std::min(w / (float)sw, h / (float)sh), dw = sw * k, dh = sh * k; RectF d((w - dw) / 2, (h - dh) / 2, dw, dh);
    Gdiplus::Bitmap fit((int)std::max(1.f, dw), (int)std::max(1.f, dh), PixelFormat32bppPARGB); { Graphics fg(&fit); fg.SetInterpolationMode(InterpolationModeHighQualityBicubic); fg.SetPixelOffsetMode(PixelOffsetModeHalf); fg.DrawImage(&src, Rect(0, 0, fit.GetWidth(), fit.GetHeight()), 0, 0, sw, sh, UnitPixel); }
    TextureBrush tb(&fit); tb.TranslateTransform(d.X, d.Y); GraphicsPath p; AddRound(p, d, S(8)); g.FillPath(&tb, &p);   // rounded, so a photo on white looks fine too
    return g_bwPic;
}
static void BwDraw(Graphics& g, float W, float H) {
    BudsState& b = g_buds; g_bwHits.clear(); g_bwMoving = false; const bool rm = g_bwDev == 2;
    const Color bg = T.dark ? Color(255, 32, 32, 32) : Color(255, 243, 243, 243), red(255, 226, 74, 63), green(255, 63, 185, 80);
    g.Clear(bg);
    const float M = S(12), P = S(12), cw = W - 2 * M;
    bool live = true; float clipT = 0, clipB = H; RectF menuAt;
    auto hov = [&](int id, int k) { return g_bwHov == id && g_bwHovK == k; };
    auto hit = [&](RectF r, int id, int k) { if (!live) return; float t = std::max(r.Y, clipT), bt = std::min(r.Y + r.Height, clipB); if (bt > t) g_bwHits.push_back({RectF(r.X, t, r.Width, bt - t), id, k}); };
    auto seg = [&](float x, float yy, float w, float h, const std::vector<const wchar_t*>& l, int sel, int id, int tw, float on = 1) {   // one pill, the chosen part slides; on: how lit it is
        float pw = w / l.size(); FillRound(g, T.subtle2, RectF(x, yy, w, h), h / 2);
        if (sel >= 0) { float p = BwEase(tw, (float)sel); FillRound(g, LerpColor(T.dark ? Color(255, 74, 74, 74) : Color(255, 205, 205, 205), T.accent, on), RectF(x + p * pw + S(2), yy + S(2), pw - S(4), h - S(4)), h / 2 - S(2)); }
        for (int i = 0; i < (int)l.size(); i++) { RectF r(x + i * pw, yy, pw, h); PillText(g, l[i], g_f11, i == sel ? LerpColor(T.t1, T.onAccent, on) : hov(id, i) ? T.t1 : T.t2, r, StringAlignmentCenter); hit(r, id, i); }
    };
    auto swAt = [&](float right, float cy, bool v, int id) {   // a switch
        float k = BwEase(1000 + id, v ? 1.f : 0.f), sx = right - S(36); FillRound(g, LerpColor(T.dark ? Color(255, 92, 92, 92) : Color(255, 170, 170, 170), T.accent, k), RectF(sx, cy - S(9), S(36), S(18)), S(9));
        SolidBrush kb(LerpColor(Color(255, 255, 255, 255), T.onAccent, k)); g.FillEllipse(&kb, sx + S(3) + k * S(18), cy - S(6), S(12), S(12));
    };
    auto button = [&](RectF r, const wchar_t* t, int id, int k, bool on, Color c) { FillRound(g, on ? T.accent : hov(id, k) ? T.subtle3 : T.subtle2, r, r.Height / 2); PillText(g, t, g_f11, on ? T.onAccent : c, r, StringAlignmentCenter); hit(r, id, k); };
    auto drop = [&](RectF r, const wchar_t* t, int id, int k) {   // the chosen one; a click opens the list
        bool open = g_bwMenu == id && g_bwMenuK == k, hv = hov(id, k); FillRound(g, hv || open ? T.subtle3 : T.subtle2, r, r.Height / 2);
        PillText(g, t, g_f11, T.t1, RectF(r.X + S(12), r.Y, r.Width - S(34), r.Height)); Icon(g, "chevron", S(12), T.t2, r.X + r.Width - S(15), r.Y + r.Height / 2, open ? 180.f : 0.f); hit(r, id, k); if (open) menuAt = r;
    };
    auto tile = [&](RectF r, const wchar_t* t, const wchar_t* d, bool on, int id) {   // a name, what it does; filled while on
        float k = BwEase(2000 + id, on ? 1.f : 0.f); FillRound(g, LerpColor(hov(id, 0) ? T.subtle3 : T.subtle2, T.accent, k), r, S(10));
        Text(g, t, g_f11, LerpColor(T.t1, T.onAccent, k), RectF(r.X + S(11), r.Y + S(5), r.Width - S(16), S(18))); Text(g, d, g_fSmall, LerpColor(T.t3, WithAlpha(T.onAccent, 200), k), RectF(r.X + S(11), r.Y + S(22), r.Width - S(16), S(17))); hit(r, id, 0);
    };
    // the top: name and close
    Text(g, g_bwName.c_str(), g_fName600, T.t1, RectF(M + S(4), S(13), W - S(70), S(22)));
    { RectF x(W - S(42), S(8), S(32), S(32)); if (hov(BW_CLOSE, 0)) FillRound(g, T.hover, x, S(8)); Icon(g, "exit", S(13), T.t2, x.X + S(16), x.Y + S(16)); hit(x, BW_CLOSE, 0); }
    float y = S(BW_HEAD);
    if (!(rm ? g_rmLive : g_budsLive)) {
        bool run = rm ? g_rmRunning : g_budsRunning; y = H / 2 - S(66);
        Icon(g, rm ? "speakerBox" : "earbuds", S(38), T.t3, W / 2, y + S(18)); y += S(48);
        Text(g, run ? L"Connecting\u2026" : L"Not connected", g_fName, T.t1, RectF(M, y, cw, S(22)), StringAlignmentCenter); y += S(24);
        Text(g, run ? L"Some settings restart them for a few seconds" : rm ? L"Close realme Link on your phone if it's open" : L"Close other apps that control them", g_fSmall, T.t3, RectF(M, y, cw, S(18)), StringAlignmentCenter); y += S(28);
        if (!run) button(RectF(W / 2 - S(52), y, S(104), S(30)), L"Try again", BW_RETRY, 0, false, T.accent);
        return;
    }
    {   // battery, beside your picture of them
        float h = S(82); FillRound(g, T.subtle, RectF(M, y, cw, h), S(12)); RectF pr(M + S(6), y + S(6), S(92), h - S(12)); bool hv = hov(BW_PIC, 0) || hov(BW_PICX, 0); if (hv) FillRound(g, T.subtle2, pr, S(9));
        Gdiplus::Bitmap* pic = BwPicture((int)(pr.Width - S(8)), (int)(pr.Height - S(8))); hit(pr, BW_PIC, 0);
        if (pic) { g.DrawImage(pic, RectF(floorf(pr.X + S(4)), floorf(pr.Y + S(4)), (REAL)pic->GetWidth(), (REAL)pic->GetHeight())); if (hv) { RectF x(pr.X + pr.Width - S(20), pr.Y + S(2), S(18), S(18)); FillRound(g, hov(BW_PICX, 0) ? red : T.dark ? Color(230, 60, 60, 60) : Color(230, 225, 225, 225), x, S(9)); Icon(g, "exit", S(8), hov(BW_PICX, 0) ? Color(255, 255, 255, 255) : T.t1, x.X + S(9), x.Y + S(9)); hit(x, BW_PICX, 0); } }
        else { Icon(g, rm ? "speakerBox" : "earbuds", S(34), T.t2, pr.X + pr.Width / 2, pr.Y + S(27)); Text(g, L"Add picture", g_fSmall, hv ? T.t1 : T.t3, RectF(pr.X, pr.Y + S(49), pr.Width, S(16)), StringAlignmentCenter); }
        const wchar_t* nm[3] = {rm ? L"Battery" : L"Left", L"Right", L"Case"}; int v[3] = {rm ? g_rm.batt : b.bl, b.br, b.bc}; bool ch[3] = {rm ? g_rm.chg : b.cl, b.cr, b.cc}; int n = rm ? 1 : 3;
        float x0 = pr.X + pr.Width + S(12), w = (M + cw - S(12) - x0 - (n - 1) * S(12)) / n;
        for (int i = 0; i < n; i++) {
            float x = x0 + i * (w + S(12)); bool low = v[i] >= 0 && v[i] <= 20 && !ch[i];
            Text(g, nm[i], g_fSmall, T.t3, RectF(x, y + S(13), w, S(16))); std::wstring t = v[i] < 0 ? L"\u2013" : std::to_wstring(v[i]) + L"%"; Text(g, t.c_str(), g_fName600, low ? red : T.t1, RectF(x, y + S(30), w + S(8), S(20)));
            RectF br(x + S(2), y + S(59), w - S(4), S(4)); FillRound(g, T.subtle3, br, S(2)); if (v[i] > 0) { br.Width = std::max(S(4), br.Width * v[i] / 100.f); FillRound(g, low ? red : ch[i] ? green : T.accent, br, S(2)); }   // green while charging
        }
        y += h + S(8);
    }
    if (rm) {   // the speaker: its two settings, no sections needed
        int n = (g_rm.eq >= 0) + (g_rm.lag >= 0); if (n) FillRound(g, T.subtle, RectF(M, y, cw, n * S(42) + S(4)), S(12)); y += S(2);
        if (g_rm.eq >= 0) { Text(g, L"Audio mode", g_fName, T.t1, RectF(M + P, y + S(11), S(130), S(20))); drop(RectF(M + cw - P - S(140), y + S(7), S(140), S(28)), RmEqName(g_rm.eq), BW_REQ, 0); y += S(42); }
        if (g_rm.lag >= 0) { Text(g, L"Low lag", g_fName, T.t1, RectF(M + P, y + S(11), S(200), S(20))); swAt(M + cw - P, y + S(21), g_rm.lag == 1, BW_RLAG); hit(RectF(M, y, cw, S(42)), BW_RLAG, 0); y += S(42); }
    } else {
        if (b.anc >= 0) {
            float h = S(84), x = M + S(10), w = cw - S(20); FillRound(g, T.subtle, RectF(M, y, cw, h), S(12));
            seg(x, y + S(10), w, S(30), {L"Cancelling", L"Transparent", L"Off"}, b.anc, BW_ANC, 2);
            seg(x, y + S(46), w, S(28), {L"High", L"Mid", L"Low", L"Adaptive"}, std::max(0, std::min(3, b.ancLevel - 1)), BW_LEVEL, 3, BwEase(1, b.anc == 0 ? 1.f : 0.f)); y += h + S(8);   // how strong; grey while cancelling is off, and a click turns it on
        }
        bool has[BS_N] = {b.eq >= 0 || b.bass >= 0 || b.spatial >= 0, b.lag >= 0 || b.inEar >= 0 || b.dual >= 0 || b.codec >= 0, false, true};
        auto part = [&](int p) { for (auto& k : b.ges) if (k.first >> 16 == p) return true; return false; }; has[BS_TOUCH] = BwPro2() && part(2);
        if (!has[g_bwSec]) for (int i = 0; i < BS_N; i++) if (has[i]) { g_bwSec = i; for (int j = 0; j < BS_N; j++) g_bwK[j] = g_bwFrom[j] = j == i; break; }
        float e = BwCubic(g_bwSecT, 240); if (GetTickCount() - g_bwSecT < 240) g_bwMoving = true;
        for (int i = 0; i < BS_N; i++) g_bwK[i] = g_bwFrom[i] + ((i == g_bwSec ? 1.f : 0.f) - g_bwFrom[i]) * e;   // one closes exactly as much as the other opens
        static const wchar_t* SN[BS_N] = {L"Sound", L"Connection", L"Touch controls", L"Find and fit"};
        int n = 0; for (bool q : has) n += q; const float HH = S(38), GAP = S(6), body = H - M - y - n * HH - (n - 1) * GAP;
        for (int i = 0; i < BS_N; i++) {
            if (!has[i]) continue;
            float k = g_bwK[i], h = HH + body * k; RectF card(M, y, cw, h), hd(M, y, cw, HH); FillRound(g, hov(BW_SEC, i) && i != g_bwSec ? T.subtle2 : T.subtle, card, S(12));
            Text(g, SN[i], g_fName, T.t1, RectF(M + P, y + S(9), S(150), S(20)));
            std::wstring sum; if (i == BS_SOUND) sum = b.eq >= 0 ? BudsEqName(b.eq) : L""; else if (i == BS_CONN && b.dual == 1) { int on = 0; for (auto& d : b.devs) on += d.on; if (on) sum = std::to_wstring(on) + (on == 1 ? L" device" : L" devices"); }
            if (!sum.empty() && k < 1) Text(g, sum.c_str(), g_fSmall, WithAlpha(T.t3, (int)(T.t3.GetA() * (1 - k))), RectF(M + cw - S(174), y + S(10), S(140), S(18)), StringAlignmentFar);
            Icon(g, "chevron", S(13), T.t3, M + cw - P - S(6), y + HH / 2, 180.f * roundf(k * 12) / 12); hit(hd, BW_SEC, i);
            if (k > 0.001f) {
                GraphicsState gs = g.Save(); RectF cl(M, y + HH, cw, h - HH - S(2)); g.SetClip(cl); bool l0 = live; live = i == g_bwSec && k > 0.97f; clipT = cl.Y; clipB = cl.Y + cl.Height;
                float yy = y + HH - (i == g_bwSec ? g_bwScroll : 0), y0 = yy; const float x = M + P, w = cw - 2 * P, col = (w - S(6)) / 2;
                if (i == BS_SOUND) {
                    if (b.eq >= 0) {
                        Text(g, L"Audio mode", g_f11, T.t1, RectF(x, yy + S(7), S(110), S(20))); drop(RectF(x + w - S(146), yy + S(3), S(146), S(28)), BudsEqName(b.eq), BW_EQ, 0); yy += S(38);
                        float ck = BwEase(4, b.eq == 6 && !b.ceqRaw.empty() ? 1.f : 0.f);   // Custom: three sliders side by side
                        if (ck > 0.001f) {
                            GraphicsState g2 = g.Save(); g.SetClip(RectF(M, yy, cw, S(46) * ck), CombineModeIntersect); bool l1 = live; live = live && ck > 0.97f; static const wchar_t* bn[3] = {L"Bass", L"Mid", L"Treble"}; float sw = (w - 2 * S(12)) / 3;
                            for (int q = 0; q < 3; q++) { float sx = x + q * (sw + S(12)); wchar_t t[12]; int v = (int)lroundf(b.ceq[q]); swprintf(t, 12, v > 0 ? L"+%d" : L"%d", v); Text(g, bn[q], g_fSmall, T.t3, RectF(sx, yy - S(1), sw, S(16))); Text(g, t, g_fSmall, T.t1, RectF(sx, yy - S(1), sw, S(16)), StringAlignmentFar);
                                RectF r(sx, yy + S(14), sw, S(26)); DrawSlider(g, r, (b.ceq[q] + 6) / 12, false, g_bwDrag == BW_CEQ && g_bwDragK == q ? 2 : hov(BW_CEQ, q) ? 1 : 0); hit(r, BW_CEQ, q); }
                            live = l1; g.Restore(g2); yy += S(46) * ck;
                        }
                    }
                    if (b.bass >= 0) {   // five steps and the switch, on one line
                        float cy = yy + S(18), on = BwEase(5, b.bass == 1 ? 1.f : 0.f), bw = S(18), gp = S(4), bx = x + w - S(36) - S(14) - 5 * bw - 4 * gp; Text(g, L"Ultra Bass", g_f11, T.t1, RectF(x, yy + S(8), S(110), S(20)));
                        hit(RectF(M, yy, cw, S(36)), BW_BASS, 0);
                        for (int q = 1; q <= 5; q++) { RectF r(bx + (q - 1) * (bw + gp), cy - S(4), bw, S(8)); bool hv = hov(BW_BASSLV, q); FillRound(g, q <= b.bassLv ? LerpColor(T.dark ? Color(255, 92, 92, 92) : Color(255, 170, 170, 170), T.accent, on) : hv ? T.t3 : T.subtle3, r, S(4)); hit(RectF(r.X - gp / 2, yy + S(4), bw + gp, S(28)), BW_BASSLV, q); }
                        swAt(x + w, cy, b.bass == 1, BW_BASS); yy += S(36);
                    }
                    if (b.spatial >= 0) { Text(g, L"Spatial audio", g_f11, T.t1, RectF(x, yy + S(8), S(140), S(20))); swAt(x + w, yy + S(18), b.spatial == 1, BW_SPATIAL); hit(RectF(M, yy, cw, S(36)), BW_SPATIAL, 0); yy += S(36); }
                } else if (i == BS_CONN) {
                    int q = 0; auto put = [&](int v, const wchar_t* t, const wchar_t* d, bool on, int id) { if (v < 0) return; tile(RectF(x + (q & 1) * (col + S(6)), yy + q / 2 * S(50), col, S(44)), t, d, on, id); q++; };
                    put(b.lag, L"Low lag", L"Games and video", b.lag == 1, BW_LAG); put(b.inEar, L"In-ear pause", L"Pauses the music", b.inEar == 1, BW_INEAR); put(b.dual, L"Two devices", L"Restarts the earbuds", b.dual == 1, BW_DUAL); put(b.codec, L"LDAC", L"Phones; restarts them", b.codec == 2, BW_CODEC);
                    yy += (q + 1) / 2 * S(50);
                    if (b.dual == 1 && !b.devs.empty()) {   // the devices they know: folded until you want them
                        int on = 0; for (auto& d : b.devs) on += d.on; std::wstring t = std::to_wstring(on) + L" of " + std::to_wstring(b.devs.size()) + L" connected"; RectF r(x, yy, w, S(34)); if (hov(BW_DEVS, 0)) FillRound(g, T.subtle2, r, S(10)); float dk = BwEase(6, g_bwDevs ? 1.f : 0.f);
                        Text(g, L"Devices", g_f11, T.t1, RectF(x + S(11), yy + S(7), S(90), S(20))); Text(g, t.c_str(), g_fSmall, T.t3, RectF(x + w - S(170), yy + S(8), S(142), S(18)), StringAlignmentFar); Icon(g, "chevron", S(12), T.t3, x + w - S(14), yy + S(17), 180.f * roundf(dk * 12) / 12); hit(r, BW_DEVS, 0); yy += S(36);
                        float dh = S(34) * b.devs.size();
                        if (dk > 0.001f) {
                            GraphicsState g2 = g.Save(); g.SetClip(RectF(M, yy, cw, dh * dk), CombineModeIntersect); bool l1 = live; live = live && dk > 0.97f;
                            for (int z = 0; z < (int)b.devs.size(); z++) { float ry = yy + z * S(34); const BudsDev& d = b.devs[z]; SolidBrush db(d.on ? green : T.t3); g.FillEllipse(&db, x + S(12), ry + S(14), S(6), S(6)); Text(g, d.name.c_str(), g_fSmall, T.t1, RectF(x + S(26), ry + S(8), w - S(118), S(18)));
                                RectF br(x + w - S(84), ry + S(4), S(84), S(26)); if (d.self) Text(g, L"This PC", g_fSmall, T.t3, RectF(br.X, ry + S(8), br.Width - S(8), S(18)), StringAlignmentFar); else button(br, d.on ? L"Disconnect" : L"Connect", BW_DEV, z, false, T.t1); }
                            live = l1; g.Restore(g2); yy += dh * dk;
                        }
                    }
                } else if (i == BS_TOUCH) {
                    std::vector<const wchar_t*> tabs = {L"Left", L"Right"}; if (part(4)) tabs.push_back(L"Smart dial"); seg(x, yy, w, S(28), tabs, g_bwGTab, BW_GTAB, 7); yy += S(35);
                    int pt = 2 + g_bwGTab, q = 0;
                    for (auto& d : BudsGestures()) {   // two side by side: the tap, and what it does
                        int key = pt << 16 | 0x100 | d.type; auto it = b.ges.find(key); if (d.part != (pt == 4 ? 4 : 2) || it == b.ges.end()) continue;
                        RectF r(x + (q & 1) * (col + S(6)), yy + q / 2 * S(42), col, S(37)); bool open = g_bwMenu == BW_GSET && g_bwMenuK == key; FillRound(g, hov(BW_GSET, key) || open ? T.subtle3 : T.subtle2, r, S(10));
                        Text(g, d.n, g_fSmall, T.t3, RectF(r.X + S(10), r.Y + S(3), col - S(28), S(16))); Text(g, BudsAct(it->second), g_fSmall, T.t1, RectF(r.X + S(10), r.Y + S(18), col - S(26), S(16))); Icon(g, "chevron", S(11), T.t3, r.X + col - S(13), r.Y + S(18.5f), open ? 180.f : 0.f); hit(r, BW_GSET, key); if (open) menuAt = r; q++;
                    }
                    yy += (q + 1) / 2 * S(42) - S(4);
                } else {
                    bool ask = g_bwRingAsk >= 0, pro = !b.ges.empty(); float ch = S(104), fw = pro ? col : w; RectF r(x, yy, fw, ch); FillRound(g, T.subtle2, r, S(10));
                    Text(g, L"Find them", g_f11, T.t1, RectF(r.X + S(11), r.Y + S(7), fw - S(16), S(18))); TextWrap(g, ask ? L"Loud! Take them out, then press again" : L"They play a loud sound", g_fSmall, ask ? red : T.t3, RectF(r.X + S(11), r.Y + S(26), fw - S(16), S(38)));
                    float bw = (fw - S(18) - S(6)) / 2; for (int q = 0; q < 2; q++) { bool on = q ? b.ringR : b.ringL; button(RectF(r.X + S(9) + q * (bw + S(6)), r.Y + ch - S(35), bw, S(26)), on ? L"Stop" : q ? L"Right" : L"Left", BW_RING, q, on, g_bwRingAsk == q ? red : T.t1); }
                    if (pro) {
                        auto res = [](int v) { return v == 0 ? L"good seal" : v == 1 ? L"try another tip" : L"couldn't tell"; }; RectF f(x + col + S(6), yy, col, ch); FillRound(g, T.subtle2, f, S(10));
                        std::wstring t = b.fitT ? L"Testing\u2026 keep both in" : b.fitL >= 0 ? std::wstring(L"Left: ") + res(b.fitL) + L"\nRight: " + res(b.fitR) : L"Wear both; a short sound plays";
                        Text(g, L"Ear tip fit", g_f11, T.t1, RectF(f.X + S(11), f.Y + S(7), col - S(16), S(18))); TextWrap(g, t.c_str(), g_fSmall, T.t3, RectF(f.X + S(11), f.Y + S(26), col - S(16), S(38))); button(RectF(f.X + S(9), f.Y + ch - S(35), col - S(18), S(26)), L"Test", BW_FIT, 0, false, T.t1);
                    }
                    yy += ch + S(8); if (!b.fw.empty()) { Text(g, (L"Firmware " + b.fw + L" \u00B7 update it in the phone app").c_str(), g_fSmall, T.t3, RectF(x, yy, w, S(18)), StringAlignmentCenter); yy += S(22); }
                }
                if (i == g_bwSec) { g_bwOver = std::max(0.f, yy - y0 + S(2) - body); if (g_bwOver < S(4)) g_bwOver = 0; if (g_bwOver > 0 && k > 0.97f) { float th = body * body / (body + g_bwOver); FillRound(g, T.subtle3, RectF(M + cw - S(6), y + HH + (body - th) * std::min(1.f, g_bwScroll / g_bwOver), S(3), th - S(4)), S(1.5f)); } }
                g.Restore(gs); live = l0; clipT = 0; clipB = H;
            }
            y += h + GAP;
        }
    }
    if (g_bwMenu && menuAt.Width > 0) {   // the open list, over everything else
        int sel; auto v = BwMenuItems(sel); float ih = S(29), w = std::max(menuAt.Width, S(150)), h = v.size() * ih + S(8), x = std::min(menuAt.X + menuAt.Width - w < M ? menuAt.X : menuAt.X + menuAt.Width - w, W - M - w), my = menuAt.Y + menuAt.Height + S(4);
        if (my + h > H - S(6)) my = menuAt.Y - S(4) - h >= S(6) ? menuAt.Y - S(4) - h : std::max(S(6), H - S(6) - h);
        g_bwHits.clear(); hit(RectF(0, 0, W, H), BW_NOMENU, 0); RectF r(x, my, w, h); FillRound(g, T.dark ? Color(255, 48, 48, 48) : Color(255, 252, 252, 252), r, S(10)); { Pen pn(T.subtle3, S(1)); GraphicsPath p; AddRound(p, r, S(10)); g.DrawPath(&pn, &p); }
        for (int i = 0; i < (int)v.size(); i++) { RectF ir(x + S(4), my + S(4) + i * ih, w - S(8), ih); bool on = v[i].first == sel; if (hov(BW_MENU, v[i].first)) FillRound(g, T.subtle2, ir, S(7)); Text(g, v[i].second, g_f11, on ? T.accent : T.t1, RectF(ir.X + S(8), ir.Y, ir.Width - S(12), ih)); hit(ir, BW_MENU, v[i].first); }
    } else g_bwMenu = 0;
}
static void BwRedraw() { if (g_bw) InvalidateRect(g_bw, nullptr, FALSE); }
static int BudsWinOpen() { return g_bw ? g_bwDev : 0; }
static void BudsWinClose() { if (g_bw) DestroyWindow(g_bw); }
static void BudsWinRefresh(bool gone) {
    if (!g_bw) return;
    bool lv = g_bwDev == 2 ? g_rmLive : g_budsLive;
    if (gone && !lv) { g_bwGone = true; g_bwRingAsk = -1; g_bwMenu = 0; SetTimer(g_bw, 3, 4000, nullptr); }   // some settings restart them: look again by itself
    else if (g_bwGone && lv) { g_bwGone = false; if (g_bwDev == 1) BudsAskAll(); }   // back after a restart: read everything again
    BwRedraw();
}
static void BwDragTo(float x) {
    for (auto& h : g_bwHits) if (h.id == g_bwDrag && h.k == g_bwDragK) { g_buds.ceq[g_bwDragK] = roundf(std::max(0.f, std::min(1.f, (x - h.r.X) / h.r.Width)) * 12) - 6; BwRedraw(); return; }
}
static void BwScrollTo(float v) { g_bwScrollTo = std::max(0.f, v); SetTimer(g_bw, 1, 10, nullptr); }
static void BwPick() {   // your own picture of the device
    wchar_t f[MAX_PATH] = {}; OPENFILENAMEW of = {sizeof(of)}; of.hwndOwner = g_bw; of.lpstrFilter = L"Pictures\0*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.tiff\0All files\0*.*\0"; of.lpstrFile = f; of.nMaxFile = MAX_PATH;
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR; of.lpstrTitle = L"A picture of your device"; int d = g_bwDev - 1;
    if (GetOpenFileNameW(&of)) { g_devPic[d] = f; SaveSettings(); }
}
static void BwClick(int id, int k) {
    BudsState& b = g_buds;
    switch (id) {
    case BW_CLOSE: DestroyWindow(g_bw); return;
    case BW_RETRY: if (g_bwDev == 2) g_rmNo = 0; BudsSync(); break;
    case BW_PIC: BwPick(); break;
    case BW_PICX: g_devPic[g_bwDev - 1].clear(); SaveSettings(); break;
    case BW_SEC: if (k != g_bwSec) { for (int i = 0; i < BS_N; i++) g_bwFrom[i] = g_bwK[i]; g_bwSec = k; g_bwSecT = GetTickCount(); g_bwScroll = g_bwScrollTo = 0; } break;
    case BW_EQ: case BW_REQ: case BW_GSET: g_bwMenu = id; g_bwMenuK = k; break;
    case BW_NOMENU: g_bwMenu = 0; break;
    case BW_MENU: { int m = g_bwMenu; g_bwMenu = 0; if (m == BW_EQ) { if (k == 6 && BwPro2()) BudsFlatCurve(); BudsSetEq(k); } else if (m == BW_REQ) RmSetEq(k); else if (m == BW_GSET) BudsSetGes(g_bwMenuK, k); break; }
    case BW_RLAG: RmSetLag(g_rm.lag != 1); break;
    case BW_DEVS: g_bwDevs = !g_bwDevs; if (g_bwDevs) SetTimer(g_bw, 5, 210, nullptr); else BwScrollTo(0); break;   // opened: bring the list into view
    case BW_ANC: BudsSetAnc(k); break;
    case BW_LEVEL: BudsSetAnc(0, k + 1); break;
    case BW_BASS: BudsSetBass(b.bass != 1, b.bassLv); break;
    case BW_BASSLV: BudsSetBass(true, k); break;
    case BW_SPATIAL: b.spatial = b.spatial != 1; BudsPut(0xF052, {(BYTE)b.spatial, 0}); BudsPut(0xC04F, {}, 500); break;
    case BW_LAG: b.lag = b.lag != 1; BudsPut(0xF040, {(BYTE)(b.lag ? 1 : 2), 0}); BudsPut(0xC041, {}, 500); break;
    case BW_INEAR: b.inEar = b.inEar != 1; BudsPut(0xF004, {1, 1, (BYTE)b.inEar}); BudsPut(0xC00E, {}, 500); break;
    case BW_DUAL: b.dual = b.dual != 1; BudsPut(0xF01A, {(BYTE)b.dual}); BudsPut(0xC027, {}, 800); break;
    case BW_CODEC: b.codec = b.codec == 2 ? 0 : 2; BudsPut(0xF01C, {(BYTE)b.codec}); BudsPut(0xC029, {}, 800); break;
    case BW_DEV: if (k < (int)b.devs.size()) { BudsDev& d = b.devs[k]; std::vector<BYTE> p = {(BYTE)!d.on}; p.insert(p.end(), d.mac, d.mac + 6); BudsPut(0xF01B, p); } break;
    case BW_GTAB: g_bwGTab = k; break;
    case BW_RING: {
        bool on = k == 0 ? b.ringL : b.ringR;
        if (on) BudsRing(k == 0, false);
        else if (g_bwRingAsk == k) { g_bwRingAsk = -1; BudsRing(k == 0, true); }   // the second press: it's loud enough to hurt in an ear
        else { g_bwRingAsk = k; g_bwRingT = GetTickCount(); SetTimer(g_bw, 2, 500, nullptr); }
        break;
    }
    case BW_FIT: if (!b.fitT) { b.fitL = b.fitR = -1; b.fitT = GetTickCount() | 1; BudsPut(0xF014, {1}); SetTimer(g_bw, 2, 500, nullptr); } break;
    }
    BwRedraw();
}
static LRESULT CALLBACK BwProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    auto at = [&](float x, float y) -> const BwHit* { for (int i = (int)g_bwHits.size() - 1; i >= 0; i--) if (InRect(g_bwHits[i].r, x, y)) return &g_bwHits[i]; return nullptr; };
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); RECT r; GetClientRect(h, &r); void* bits = nullptr; HBITMAP dib = CanvasFor(g_cvBw, dc, r.right, r.bottom, &bits);
        if (dib) {
            { Gdiplus::Bitmap cv(r.right, r.bottom, r.right * 4, PixelFormat32bppPARGB, (BYTE*)bits); Graphics g(&cv); g.SetSmoothingMode(SmoothingModeAntiAlias); g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit); BwDraw(g, (float)r.right, (float)r.bottom); }
            HDC m = CreateCompatibleDC(dc); HGDIOBJ o = SelectObject(m, dib); BitBlt(dc, 0, 0, r.right, r.bottom, m, 0, 0, SRCCOPY); SelectObject(m, o); DeleteDC(m);
        }
        EndPaint(h, &ps);
        if (!g_bwMoving && g_bwScrollTo > g_bwOver) g_bwScrollTo = g_bwOver;
        if (g_bwMoving || fabsf(g_bwScroll - g_bwScrollTo) > 0.3f) SetTimer(h, 1, 10, nullptr);
        return 0;
    }
    case WM_ACTIVATE:   // another app came to the front: the panel and this go together
        if (LOWORD(wp) == WA_INACTIVE && !g_set) { DWORD op = 0; if (lp) GetWindowThreadProcessId((HWND)lp, &op); if (op != GetCurrentProcessId()) PostMessageW(h, WM_APP + 1, 0, 0); }
        return 0;
    case WM_APP + 1: { DWORD op = 0; HWND fg = GetForegroundWindow(); if (fg) GetWindowThreadProcessId(fg, &op); if (fg && op != GetCurrentProcessId()) HideFlyout(); return 0; }
    case WM_TIMER:
        if (wp == 1) { KillTimer(h, 1); float d = g_bwScrollTo - g_bwScroll; g_bwScroll = fabsf(d) < 0.5f ? g_bwScrollTo : g_bwScroll + d * 0.25f; InvalidateRect(h, nullptr, FALSE); }
        else if (wp == 3) { KillTimer(h, 3); if (!(g_bwDev == 2 ? g_rmLive || g_rmRunning : g_budsLive || g_budsRunning)) { if (g_bwDev == 2) g_rmNo = 0; BudsSync(); } InvalidateRect(h, nullptr, FALSE); }
        else if (wp == 5) { KillTimer(h, 5); if (g_bwDevs) BwScrollTo(g_bwOver); }
        else if (wp == 6) {   // coming out from the panel's side, with a fade, like the panel itself
            float t = std::min(1.f, (GetTickCount() - g_bwInT) / 200.f), k = 1 - powf(1 - t, 3); SetWindowPos(h, nullptr, g_bwInX + (int)lroundf(g_bwInFrom * (1 - k)), g_bwInY, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            if (t < 1) SetLayeredWindowAttributes(h, 0, (BYTE)lroundf(255 * k), LWA_ALPHA);
            else { KillTimer(h, 6); SetWindowLongPtrW(h, GWL_EXSTYLE, GetWindowLongPtrW(h, GWL_EXSTYLE) & ~WS_EX_LAYERED); RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_FRAME); }
        }
        else if (wp == 4) {   // what they answered, once per opening: numbers only, no device names
            KillTimer(h, 4); const BudsState& b = g_buds;
            if (g_bwDev == 2) KLog(L"AUDIO", L"realme speaker window: battery %d, preset %d, low lag %d", g_rm.batt, g_rm.eq, g_rm.lag);
            else KLog(L"AUDIO", L"earbuds window: firmware %s; battery %d/%d/%d, noise %d at %d, preset %d (curve %d bytes), bass %d at %d, spatial %d, low lag %d, in-ear %d, two devices %d (%d known), codec %d, touch slots %d", b.fw.c_str(), b.bl, b.br, b.bc, b.anc, b.ancLevel, b.eq, (int)b.ceqRaw.size(), b.bass, b.bassLv, b.spatial, b.lag, b.inEar, b.dual, (int)b.devs.size(), b.codec, (int)b.ges.size());
        }
        else if (wp == 2) {   // the "press again" and a fit test without an answer don't stay forever
            DWORD now = GetTickCount(); if (g_bwRingAsk >= 0 && now - g_bwRingT > 6000) g_bwRingAsk = -1;
            if (g_buds.fitT && now - g_buds.fitT > 30000) { g_buds.fitT = 0; g_buds.fitL = g_buds.fitR = 2; }
            if (g_bwRingAsk < 0 && !g_buds.fitT) KillTimer(h, 2);
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEMOVE: {
        float x = (float)GET_X_LPARAM(lp), y = (float)GET_Y_LPARAM(lp);
        if (g_bwDrag) { BwDragTo(x); return 0; }
        TRACKMOUSEEVENT t = {sizeof(t), TME_LEAVE, h, 0}; TrackMouseEvent(&t);
        const BwHit* b = at(x, y); int id = b ? b->id : -1, k = b ? b->k : 0;
        if (id != g_bwHov || k != g_bwHovK) { g_bwHov = id; g_bwHovK = k; InvalidateRect(h, nullptr, FALSE); }
        return 0;
    }
    case WM_MOUSELEAVE: if (g_bwHov != -1) { g_bwHov = -1; InvalidateRect(h, nullptr, FALSE); } return 0;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: {
        float x = (float)GET_X_LPARAM(lp), y = (float)GET_Y_LPARAM(lp); const BwHit* b = at(x, y); if (!b) return 0;
        if (b->id == BW_CEQ) { g_bwDrag = b->id; g_bwDragK = b->k; SetCapture(h); BwDragTo(x); return 0; }
        int id = b->id, k = b->k; BwClick(id, k); return 0;
    }
    case WM_LBUTTONUP: if (g_bwDrag) { g_bwDrag = 0; ReleaseCapture(); BudsSetCustom(); BwRedraw(); } return 0;
    case WM_MOUSEWHEEL: if (!g_bwMenu) BwScrollTo(std::min(g_bwOver, g_bwScrollTo - GET_WHEEL_DELTA_WPARAM(wp) / 120.f * S(50))); return 0;
    case WM_KEYDOWN: if (wp == VK_ESCAPE) { if (g_bwMenu) { g_bwMenu = 0; BwRedraw(); } else DestroyWindow(h); return 0; } break;
    case WM_DESTROY:
        if (g_buds.ringL) BudsRing(true, false);
        if (g_buds.ringR) BudsRing(false, false);
        g_bw = nullptr; g_bwHits.clear(); g_bwTw.clear(); g_bwHov = -1; g_bwDrag = 0; g_bwRingAsk = -1; g_bwMenu = 0; g_bwDevs = false; delete g_bwPic; g_bwPic = nullptr; g_bwPicKey.clear(); CanvasFree(g_cvBw);
        if (g_visible) InvalidateRect(g_hwnd, nullptr, FALSE);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}
static void OpenBudsWin(int dev) {   // beside the panel; the same button again closes it
    if (!dev) dev = g_budsLive ? 1 : 2;
    int was = BudsWinOpen(); BudsWinClose(); if (was == dev) return;
    if (!g_visible) ShowFlyout();   // from the tray menu: the panel comes too
    static bool reg = false;
    if (!reg) { WNDCLASSW wc = {}; wc.lpfnWndProc = BwProc; wc.hInstance = g_inst; wc.lpszClassName = L"KnobEarbuds"; wc.hCursor = LoadCursor(nullptr, IDC_ARROW); RegisterClassW(&wc); reg = true; }
    g_bwDev = dev; g_bwName = dev == 2 ? L"Speaker" : L"Earbuds"; for (auto& o : g_out) if (o.id == (dev == 2 ? g_rmOut : g_budsOut)) g_bwName = dev == 2 || ToLower(o.name).find(L"buds") != std::wstring::npos || o.detail.empty() ? o.name : o.detail;
    if (dev == 1 && g_buds.eq == 6 && BwPro2()) BudsFlatCurve();
    RECT pr; GetWindowRect(g_hwnd, &pr); int ph = pr.bottom - pr.top; if (GetWindowLongPtrW(g_hwnd, GWL_EXSTYLE) & WS_EX_LAYERED) pr.top = g_panelInY;   // where the panel is going, if it's still coming in
    MONITORINFO mi = {sizeof(mi)}; GetMonitorInfoW(MonitorFromRect(&pr, MONITOR_DEFAULTTONEAREST), &mi);
    int w = (int)S(BW_W), hh = ph, gap = (int)S(8); if (dev == 2) hh = std::min(ph, (int)S(BW_HEAD + 82 + 8 + 12 + (g_rm.eq >= 0 || g_rm.lag >= 0 ? 4 : 0) + 42 * ((g_rm.eq >= 0) + (g_rm.lag >= 0))));
    int x = pr.left - gap - w; bool left = true; if (x < mi.rcWork.left) { x = std::min<int>(pr.right + gap, mi.rcWork.right - w); left = false; }
    g_bwInX = x; g_bwInY = pr.top + ph - hh; g_bwInFrom = (int)S(left ? 20 : -20); g_bwScroll = g_bwScrollTo = 0; g_bwGone = false; g_bwSecT = GetTickCount() - 1000;
    for (int i = 0; i < BS_N; i++) g_bwFrom[i] = g_bwK[i] = i == g_bwSec;
    BOOL anim = TRUE; SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim, 0);
    g_bw = CreateWindowExW(WS_EX_TOOLWINDOW | (g_set ? 0 : WS_EX_TOPMOST) | (anim ? WS_EX_LAYERED : 0), L"KnobEarbuds", g_bwName.c_str(), WS_POPUP, x + (anim ? g_bwInFrom : 0), g_bwInY, w, hh, g_hwnd, nullptr, g_inst, nullptr);
    if (!g_bw) return;
    DWORD pref = 2; DwmSetWindowAttribute(g_bw, 33, &pref, sizeof(pref)); BOOL dark = T.dark; DwmSetWindowAttribute(g_bw, 20, &dark, sizeof(dark));
    if (!g_demo) { if (dev == 1) BudsAskAll(); SetTimer(g_bw, 4, 3000, nullptr); }
    if (anim) { SetLayeredWindowAttributes(g_bw, 0, 0, LWA_ALPHA); g_bwInT = GetTickCount(); SetTimer(g_bw, 6, 8, nullptr); }
    ShowWindow(g_bw, SW_SHOW); SetForegroundWindow(g_bw); InvalidateRect(g_hwnd, nullptr, FALSE);
}
static void PvRender();
static void PvApply(int id, int k, bool save = true) {   // the same choices Settings makes; a slider being dragged passes save=false and saves when you let go
    if (id == 40) g_ckStack = k; else if (id == 52) g_ckWt = std::max(0, std::min(5, k)); else if (id == 53) { auto& fl = CkFonts(); if (k >= 0 && k < (int)fl.size()) g_ckFont = fl[k]; } else if (id == 41) g_ckSize = k; else if (id == 42) g_ckBright = k; else if (id == 43) { g_ckColour = k; if (k == 8) OpenColourPicker(); } else if (id == 44) g_ckHour = k + 1;
    else if (id == 46) { if (k >= 9) g_ckDrift = 1; else { g_ckDrift = 0; g_ckPos = k; } }
    else if (id == 47) g_npPos = k; else if (id == 56) g_partyNp = std::max(0, std::min(8, k)); else if (id == 49) g_pipPos = std::max(0, std::min(3, k)); else if (id == 50) g_pipRound = std::max(0, std::min(50, k / 2)); else if (id == 54 || id == 55) g_picZ[id - 54] = std::max(25.f, std::min(400.f, 25.f * powf(16.f, k / 100.f))); else if (id == 51) g_pvPipCrop = k; else if (id == 19) g_partyLook = k; else if (id == 27) g_partyCover = k == 0; else if (id == 57) g_picDim = std::max(0, std::min(100, k)); else if (id == 58) g_npSize = k; else if (id == 62) { g_partyNpSize = k; g_pInfoKey.clear(); }
    if (save) SaveSettings();
}
static const float PV_W = 320.f;
static int StepSnap(int v) { for (int p : {0, 50, 100}) if (std::abs(v - p) <= 3) return p; return v; }   // a slider is free, but the three old presets pull a little so they're easy to hit
static RectF PvStepRect(const RectF& r) { return RectF(r.X + S(96), r.Y + (r.Height - S(28)) / 2, r.Width - S(96) - S(50), S(28)); }
static float PvBuild() {   // lays the rows out (content coordinates, then shifted by the scroll) and returns the panel height
    g_pvRows.clear();
    float W = S(PV_W), pad = S(14), y = S(12), rh = S(30), iw = W - 2 * pad;
    auto add = [&](int kind, int id, const std::wstring& label, const std::wstring& val, RectF r, bool on = false, int idx = 0) { g_pvRows.push_back({kind, id, idx, label, val, r, on}); };
    float tw = S(76);
    add(10, 0, L"Clock", L"", RectF(pad + S(3), y + S(3), tw, S(26)), g_pvView == 0); add(11, 0, L"Party", L"", RectF(pad + S(3) + tw + S(2), y + S(3), tw, S(26)), g_pvView == 1);
    add(13, 0, L"Close", L"", RectF(W - pad - S(66), y, S(66), S(32)));
    add(12, 0, L"", L"", RectF(W - pad - S(66) - S(8) - S(34), y, S(34), S(32)), g_pvHidden);
    y += S(32) + S(8);
    float headH = y;
    if (g_pvHidden) { g_pvHeadH = g_pvViewH = g_pvContentH = y + S(4); g_pvScroll = g_pvScrollT = 0; return y + S(4); }
    auto section = [&](int id, const wchar_t* t) { add(24, id, t, L"", RectF(pad, y, iw, S(30)), g_pvSecOpen[id]); y += S(30); };
    auto dd = [&](int id, const wchar_t* label) {
        std::vector<std::wstring> o = PvOpts(id); int cur = PvCur(id);
        if (id == 43) {   // colour: the colours themselves
            add(14, id, label, L"", RectF(pad, y, iw, rh));
            float total = CK_N * S(22) + (CK_N - 1) * S(8), x0 = pad + iw - S(6) - total;
            for (int n = 0; n < CK_N; n++) add(16, id, L"", L"", RectF(x0 + n * S(30), y + (rh - S(22)) / 2, S(22), S(22)), CK_ORDER[n] == cur, CK_ORDER[n]);
            y += rh; return;
        }
        if (id == 41 || id == 42 || id == 50 || id == 54 || id == 55 || id == 57) { add(30, id, label, L"", RectF(pad, y, iw, S(34)), false, cur); y += S(34); return; }   // a slider, its value at the end
        if ((o.size() <= 3 || id == 49) && id != 19) {   // two or three choices sit side by side: beside the label when they fit, under it when not
            float need = S(2) * (o.size() - 1), lw = MeasureW(label, g_fName) + S(14);
            std::vector<float> ws; for (auto& t : o) { float w = std::max(S(48), MeasureW(t.c_str(), g_f11) + S(22)); ws.push_back(w); need += w; }
            bool one = lw + need + S(14) <= iw;
            float sy = y, sh = rh;
            if (one) { add(14, id, label, L"", RectF(pad, y, iw, rh)); }
            else { add(14, id, label, L"", RectF(pad, y, iw, S(22))); sy = y + S(22); sh = S(32); }
            float base = need - S(2) * (o.size() - 1);
            float scale = one ? 1.f : (iw - S(10) - S(2) * (o.size() - 1)) / base;
            float sx = one ? pad + iw - S(3) - need : pad + S(3);
            for (int i = 0; i < (int)o.size(); i++) { float w = ws[i] * scale; add(9, id, o[i], L"", RectF(sx, sy + (sh - S(24)) / 2, w, S(24)), i == cur, i); sx += w + S(2); }
            y = sy + sh; return;
        }
        add(1, id, label, o[cur], RectF(pad, y, iw, rh)); y += rh;
    };
    auto sw = [&](int id, const wchar_t* label, bool on) { add(2, id, label, L"", RectF(pad, y, iw, rh), on); y += rh; };
    // Every part of the screen is one card holding all of its settings, in the order they sit on the screen (clock, what's playing,
    // the background behind, the PiP); the same control always looks and works the same. A picture card shows the picture itself.
    auto cardBeg = [&]() { size_t ci = g_pvRows.size(); add(26, 0, L"", L"", RectF(pad - S(6), y, iw + S(12), 0)); y += S(3); return ci; };
    auto cardEnd = [&](size_t ci) { y += S(5); g_pvRows[ci].r.Height = y - g_pvRows[ci].r.Y; y += S(8); };
    auto gap = [&]() { y += S(6); };   // a little space between kinds of settings inside a card: no lines
    auto feat = [&](int sec, const wchar_t* title, const std::wstring& file, int pickId, int swId, bool on) {   // a picture card's header: it folds; its switch, or Choose before there's a picture
        add(24, sec, title, L"", RectF(pad, y, S(150), rh), g_pvSecOpen[sec]);
        if (file.empty()) { const wchar_t* cl = L"Choose…"; float bw = MeasureW(cl, g_f11) + S(22); add(22, pickId, cl, L"", RectF(pad + iw - S(4) - bw, y + (rh - S(26)) / 2, bw, S(26))); }
        else add(20, swId, L"", L"", RectF(pad + iw - S(4) - S(40), y + (rh - S(20)) / 2, S(40), S(20)), on);
        y += rh;
    };
    auto picRow = [&](int e, int pickId, int clearId, int editId, const std::wstring& file) {   // the picture, small, with Adjust on the screen, Change and Remove
        if (file.empty()) return;
        float h2 = S(40), bs = S(30), by = y + (h2 - bs) / 2, bx = pad + iw - S(2) - bs;
        add(32, editId, PathFindFileNameW(file.c_str()), L"", RectF(pad, y, iw, h2), g_pvEdit == e, e - 1);
        add(22, clearId, L"", L"exit", RectF(bx, by, bs, bs)); bx -= bs + S(4);
        add(22, pickId, L"", L"image", RectF(bx, by, bs, bs)); bx -= bs + S(4);
        add(22, editId, L"", L"pencil", RectF(bx, by, bs, bs), g_pvEdit == e);
        y += h2;
        if (g_pvEdit == e) {   // what to do now, while it's being adjusted
            const wchar_t* t = e == 2 && g_pipPos == 3 && !g_pvPipCrop ? L"Drag to move it \u00B7 scroll or pinch to zoom" : L"Drag on the screen \u00B7 scroll or pinch to zoom";
            add(4, 0, t, L"", RectF(pad + S(6), y, iw - S(12), S(20))); y += S(22);
        }
    };
    auto style = [&]() {   // weight and italic, together: how the letters look
        add(14, 0, L"Style", L"", RectF(pad, y, iw, rh));
        RectF it(pad + iw - S(2) - S(30), y + S(4), S(30), rh - S(8)); add(31, 44, L"", L"", it, g_ckItal);
        std::wstring v = PvOpts(52)[PvCur(52)]; float vw = MeasureW(v.c_str(), g_f11) + S(40);
        add(7, 52, L"", v, RectF(it.X - S(6) - vw, y + S(4), vw, rh - S(8)));
        y += rh;
    };
    size_t gi0 = 0; float gy0 = 0;   // a folding card's rows: they are laid out whole, and while it opens or closes only the part that has opened shows
    auto gbeg = [&]() { gi0 = g_pvRows.size(); gy0 = y; };
    auto gend = [&](int sec) { float a = g_pvSecA[sec], hf = y - gy0; if (hf > 0 && a < 0.999f) { float e = a * a * (3 - 2 * a); y = gy0 + hf * e; for (size_t i = gi0; i < g_pvRows.size(); i++) g_pvRows[i].clipB = y; } };
    auto shown = [&](int sec) { return g_pvSecOpen[sec] || g_pvSecA[sec] > 0.002f; };
    if (g_pvView == 0) {
        { size_t c = cardBeg(); section(0, L"Clock");
          if (shown(0)) { gbeg();
              dd(40, L"Layout"); dd(44, L"Hours");
              gap(); dd(53, L"Font"); style();
              gap(); dd(41, L"Size"); dd(42, L"Brightness"); dd(43, L"Colour");
              gap(); dd(46, L"Position"); sw(40, L"Date", g_ckDate);
              gend(0); }
          cardEnd(c); }
        { size_t c = cardBeg(); sw(41, L"What's playing", g_ckNow); if (g_ckNow) { dd(47, L"Position"); dd(58, L"Size"); } cardEnd(c); }
        { size_t c = cardBeg(); feat(1, L"Background", g_picFile, 59, 42, g_picFull);
          if (shown(1)) { gbeg(); picRow(1, 59, 61, 66, g_picFile); if (!g_picFile.empty()) { dd(57, L"Brightness"); dd(54, L"Zoom"); } gend(1); }
          cardEnd(c); }
        { size_t c = cardBeg(); feat(2, L"PiP", g_picFile2, 63, 43, g_picSmall);
          if (shown(2)) { gbeg(); picRow(2, 63, 65, 67, g_picFile2); dd(49, L"Position"); if (g_pipPos == 3 && !g_picFile2.empty()) dd(51, L"Dragging"); if (!g_picFile2.empty()) dd(55, L"Zoom"); dd(50, L"Corners"); gend(2); }
          cardEnd(c); }
    } else {
        { size_t c = cardBeg(); dd(19, L"Look"); dd(27, L"Colours"); cardEnd(c); }
        { size_t c = cardBeg(); sw(28, L"What's playing", g_partyInfo); if (g_partyInfo) { dd(56, L"Position"); dd(62, L"Size"); } cardEnd(c); }
    }
    const std::wstring& tgt = g_pvView == 0 ? g_clockScr : g_partyScr;
    if (!(g_pvView == 0 && tgt == L"*")) {   // the screen it's set to may not be the one being previewed
        HMONITOR want = PickMonitor(tgt), here = MonitorFromRect(&g_pvMonRc, MONITOR_DEFAULTTONEAREST);
        if (want != here) { add(4, 0, L"Set to show on another screen; shown here while you edit it", L"", RectF(pad, y + S(6), iw, S(30))); y += S(38); }
    }
    float contentH = y, maxH = (float)(g_pvMonRc.bottom - g_pvMonRc.top) - S(56) - S(28), vh = std::min(contentH, maxH), maxS = std::max(0.f, contentH - vh);
    g_pvHeadH = headH; g_pvContentH = contentH; g_pvViewH = vh;
    g_pvScrollT = std::max(0.f, std::min(g_pvScrollT, maxS)); g_pvScroll = std::max(0.f, std::min(g_pvScroll, maxS));
    if (g_pvScroll > 0) for (auto& r : g_pvRows) if (r.kind < 10 || r.kind > 13) { r.r.Y -= g_pvScroll; if (r.clipB > 0) r.clipB -= g_pvScroll; }
    return vh;
}
static bool PvSbThumb(RectF* thumb, RectF* track) {   // the scrollbar, when there is more than fits
    if (g_pvContentH <= g_pvViewH + 0.5f) return false;
    RectF tr(S(PV_W) - S(11), g_pvHeadH + S(2), S(8), g_pvViewH - g_pvHeadH - S(10));
    float th = std::max(S(26), tr.Height * (g_pvViewH - g_pvHeadH) / (g_pvContentH - g_pvHeadH)), maxS = g_pvContentH - g_pvViewH;
    if (track) *track = tr; if (thumb) *thumb = RectF(tr.X, tr.Y + (tr.Height - th) * (maxS > 0 ? g_pvScroll / maxS : 0.f), tr.Width, th);
    return true;
}
static void PvPlace(int w, int h) {   // the side the picture isn't using; drag it to put it anywhere
    int rcw = g_pvMonRc.right - g_pvMonRc.left, rch = g_pvMonRc.bottom - g_pvMonRc.top;
    if (!g_pvManual) {
        auto at = [](int p, int a, int b, int c) { return p == a || p == b || p == c; };
        bool rc = false, lc = false;
        if (g_pvView == 0) {
            if (!g_ckDrift) { rc = at(g_ckPos, 4, 6, 8); lc = at(g_ckPos, 3, 5, 7); }
            if (g_ckNow) { rc = rc || at(g_npPos, 4, 6, 8); lc = lc || at(g_npPos, 3, 5, 7); }
        }
        bool left = rc && !lc;
        g_pvPos.x = left ? g_pvMonRc.left + S(24) : g_pvMonRc.right - w - S(24); g_pvPos.y = g_pvMonRc.top + S(56);
    }
    g_pvPos.x = std::max<long>(g_pvMonRc.left, std::min<long>(g_pvPos.x, g_pvMonRc.right - w));
    g_pvPos.y = std::max<long>(g_pvMonRc.top, std::min<long>(g_pvPos.y, g_pvMonRc.bottom - h - S(8)));
    (void)rcw; (void)rch;
}
static void PvDropSync();
static void PvRender() {
    if (!g_pvPanel) return;
    float hf = PvBuild(); int W = (int)lroundf(S(PV_W)), H = (int)lroundf(hf);
    PvPlace(W, H); g_pvW = W; g_pvH = H;
    Bitmap bmp(W, H, PixelFormat32bppPARGB); Graphics g(&bmp);
    g.SetSmoothingMode(SmoothingModeAntiAlias); g.SetTextRenderingHint(TextRenderingHintAntiAlias);
    g.Clear(Color(0, 0, 0, 0));
    FillRound(g, T.dark ? Color(150, 28, 28, 30) : Color(165, 247, 247, 247), RectF(0, 0, (float)W, (float)H), S(10));   // see-through, so the clock shows behind it
    Font fH(g_famSemi, S(13.f), FontStyleRegular, UnitPixel), fB(g_famSemi, S(12.f), FontStyleRegular, UnitPixel);
    Color sel = T.dark ? T.subtle3 : Color(255, 255, 255, 255);
    auto track = [&](RectF r) { FillRound(g, T.subtle, r, S(8)); };
    auto btn = [&](RectF r, bool hot, const std::wstring& t, bool strong = false) { FillRound(g, hot ? T.subtle3 : T.subtle2, r, S(6)); Text(g, t.c_str(), strong ? &fB : g_f11, T.t1, r, StringAlignmentCenter); };
    for (int i = 0; i < (int)g_pvRows.size(); i++) {
        const PvRow& r = g_pvRows[i]; bool hot = i == g_pvHot;
        if (r.kind >= 10 && r.kind <= 13) g.ResetClip(); else g.SetClip(RectF(0, g_pvHeadH, (float)W, r.clipB > 0 ? std::max(0.f, std::min((float)H, r.clipB) - g_pvHeadH) : (float)H - g_pvHeadH));   // the rows slide under the tabs
        if (r.kind == 26) FillRound(g, T.dark ? Color(16, 255, 255, 255) : Color(120, 255, 255, 255), r.r, S(9));   // a card: one part of the screen
        else if (r.kind == 7) {   // a dropdown button on its own (the row's label is drawn by its own row)
            RectF b = r.r; FillRound(g, g_pvOpen == r.id || hot ? T.subtle3 : T.subtle2, b, S(6));
            Text(g, r.val.c_str(), g_f11, T.t1, RectF(b.X + S(11), b.Y, b.Width - S(30), b.Height));
            Icon(g, "chevron", S(14), T.t1, b.X + b.Width - S(14), b.Y + b.Height / 2, g_pvOpen == r.id ? 180.f : 0.f);
        } else if (r.kind == 31) {   // italic: a toggle button with a leaning I
            FillRound(g, r.on ? WithAlpha(T.accent, hot ? 90 : 70) : (hot ? T.subtle3 : T.subtle2), r.r, S(6));
            FontFamily serif(L"Georgia"); Font fi(serif.IsAvailable() ? &serif : g_famSemi, S(15), FontStyleItalic, UnitPixel);
            Text(g, L"I", &fi, r.on ? T.t1 : T.t2, r.r, StringAlignmentCenter);
        } else if (r.kind == 32) {   // a picture: a small copy of it and its file name (its buttons are rows of their own)
            if (r.on) FillRound(g, WithAlpha(T.accent, 34), r.r, S(7));
            RectF th(r.r.X + S(4), r.r.Y + (r.r.Height - S(30)) / 2, S(46), S(30));
            if (Gdiplus::Bitmap* pic = ClockPicLow(r.idx)) {
                float pw = (float)pic->GetWidth(), ph = (float)pic->GetHeight(), k = std::max(th.Width / pw, th.Height / ph), sw2 = th.Width / k, sh2 = th.Height / k;
                GraphicsPath tp; AddRound(tp, th, r.idx == 1 ? std::min(S(15), th.Height * g_pipRound / 50.f) : S(5));
                GraphicsState gs = g.Save(); g.SetClip(&tp, CombineModeIntersect); g.SetInterpolationMode(InterpolationModeHighQualityBilinear);
                g.DrawImage(pic, th, (pw - sw2) / 2, (ph - sh2) / 2, sw2, sh2, UnitPixel); g.Restore(gs);
            }
            float tx = th.X + th.Width + S(10), tw2 = r.r.X + r.r.Width - S(3 * 34 + 4) - tx;   // up to the three buttons
            StringFormat sf; sf.SetTrimming(StringTrimmingEllipsisCharacter); sf.SetFormatFlags(StringFormatFlagsNoWrap); sf.SetLineAlignment(StringAlignmentCenter);
            SolidBrush nb(T.t2); g.DrawString(r.label.c_str(), -1, g_f11, RectF(tx, r.r.Y, std::max(0.f, tw2), r.r.Height), &sf, &nb);
        }
        else if (r.kind == 24) {   // a section that folds
            if (hot) FillRound(g, T.subtle, r.r, S(7));
            Icon(g, "chevron", S(13), T.t2, r.r.X + S(14), r.r.Y + r.r.Height / 2, r.on ? 0.f : 270.f);
            Text(g, r.label.c_str(), &fH, T.t1, RectF(r.r.X + S(28), r.r.Y, r.r.Width - S(28), r.r.Height));
        } else if (r.kind == 10 || r.kind == 11) {
            if (r.kind == 10) track(RectF(r.r.X - S(3), r.r.Y - S(3), r.r.Width * 2 + S(2) + S(6), r.r.Height + S(6)));
            if (r.on) FillRound(g, sel, r.r, S(6)); else if (hot) FillRound(g, T.subtle, r.r, S(6));
            Text(g, r.label.c_str(), r.on ? &fB : g_f11, r.on ? T.t1 : T.t2, r.r, StringAlignmentCenter);
        } else if (r.kind == 13) {
            btn(r.r, hot, r.label, true);
        } else if (r.kind == 12) {   // the hide arrow: points up to hide, down to bring the options back
            FillRound(g, hot ? T.subtle3 : T.subtle2, r.r, S(6));
            Icon(g, "chevron", S(14), T.t1, r.r.X + r.r.Width / 2, r.r.Y + r.r.Height / 2, r.on ? 0.f : 180.f);
        } else if (r.kind == 14) {   // a row's label (its choices are drawn beside or under it)
            Text(g, r.label.c_str(), g_fName, T.t1, RectF(r.r.X + S(6), r.r.Y, r.r.Width - S(12), r.r.Height));
        } else if (r.kind == 9) {   // one tab of a 2-3 way choice, on a shared track
            bool first = i == 0 || g_pvRows[i - 1].kind != 9 || g_pvRows[i - 1].id != r.id;
            if (first) { float x1 = r.r.X; int j = i; while (j + 1 < (int)g_pvRows.size() && g_pvRows[j + 1].kind == 9 && g_pvRows[j + 1].id == r.id) j++; float x2 = g_pvRows[j].r.X + g_pvRows[j].r.Width; track(RectF(x1 - S(3), r.r.Y - S(3), x2 - x1 + S(6), r.r.Height + S(6))); }
            if (r.on) FillRound(g, sel, r.r, S(6)); else if (hot) FillRound(g, T.subtle, r.r, S(6));
            Text(g, r.label.c_str(), r.on ? &fB : g_f11, r.on ? T.t1 : T.t2, r.r, StringAlignmentCenter);
        } else if (r.kind == 30) {   // size or brightness: a slider that snaps to its stops, a dot and a name under each
            if (hot || g_pvStep == r.id) FillRound(g, T.subtle, r.r, S(7));
            Text(g, r.label.c_str(), g_fName, T.t1, RectF(r.r.X + S(6), r.r.Y, S(90), r.r.Height));
            RectF sl = PvStepRect(r.r);
            DrawSlider(g, sl, r.idx / 100.f, false, g_pvStep == r.id ? 2 : (hot ? 1 : 0), true);
            wchar_t vb[24];   // its value, the same way for every slider
            if (r.id == 54 || r.id == 55) swprintf(vb, 24, L"%.1f\u00D7", g_picZ[r.id - 54] / 100.f);
            else if (r.id == 50) { if (g_pipRound >= 50) wcscpy(vb, L"Circle"); else swprintf(vb, 24, L"%d", g_pipRound * 2); }
            else swprintf(vb, 24, L"%d", r.idx);
            Text(g, vb, g_f11, T.t2, RectF(r.r.X + r.r.Width - S(46), r.r.Y, S(42), r.r.Height), StringAlignmentFar);
        } else if (r.kind == 16) {   // one colour
            if (i == 0 || g_pvRows[i - 1].kind != 16) {   // its name, so it's clear which one is the Windows accent
                int shown = g_ckColour; for (int j = i; j < (int)g_pvRows.size() && g_pvRows[j].kind == 16; j++) if (j == g_pvHot) shown = g_pvRows[j].idx;
                Text(g, CkName(shown), g_f11, T.t2, RectF(r.r.X - S(124), r.r.Y, S(112), r.r.Height), StringAlignmentFar);
            }
            SolidBrush sb(CkSwatch(r.idx, g_ckColour == 8)); g.FillEllipse(&sb, r.r.X, r.r.Y, r.r.Width, r.r.Height);
            if (r.idx == 8 && g_ckColour != 8) { Pen pp(T.t2, S(1.5f)); float cx = r.r.X + r.r.Width / 2, cy = r.r.Y + r.r.Height / 2; g.DrawLine(&pp, cx - S(5), cy, cx + S(5), cy); g.DrawLine(&pp, cx, cy - S(5), cx, cy + S(5)); }
            if (r.on) { Pen rp(T.t1, S(2.f)); g.DrawEllipse(&rp, r.r.X - S(3), r.r.Y - S(3), r.r.Width + S(6), r.r.Height + S(6)); }
            else if (hot) { Pen rp(T.t3, S(1.5f)); g.DrawEllipse(&rp, r.r.X - S(3), r.r.Y - S(3), r.r.Width + S(6), r.r.Height + S(6)); }
        } else if (r.kind == 1) {   // a dropdown: its label, then a button like the ones in Settings
            if (hot || g_pvOpen == r.id) FillRound(g, T.subtle, r.r, S(7));
            Text(g, r.label.c_str(), g_fName, T.t1, RectF(r.r.X + S(6), r.r.Y, r.r.Width - S(12), r.r.Height));
            float vw = MeasureW(r.val.c_str(), g_f11) + S(40), vx = r.r.X + r.r.Width - vw - S(2);
            RectF b(vx, r.r.Y + S(4), vw, r.r.Height - S(8)); FillRound(g, g_pvOpen == r.id || hot ? T.subtle3 : T.subtle2, b, S(6));
            Text(g, r.val.c_str(), g_f11, T.t1, RectF(b.X + S(11), b.Y, b.Width - S(30), b.Height));
            Icon(g, "chevron", S(14), T.t1, b.X + b.Width - S(14), b.Y + b.Height / 2, g_pvOpen == r.id ? 180.f : 0.f);
        } else if (r.kind == 5) {   // an option of the open list
            if (r.on) FillRound(g, T.selRow[hot ? 1 : 0], r.r, S(6)); else if (hot) FillRound(g, T.subtle2, r.r, S(6));
            Text(g, r.label.c_str(), g_f11, T.t1, RectF(r.r.X + S(12), r.r.Y, r.r.Width - S(12), r.r.Height));
        } else if (r.kind == 2 || r.kind == 20) {   // a switch, with its On/Off like Settings
            if (r.kind == 2) {
                if (hot) FillRound(g, T.subtle, r.r, S(7));
                Text(g, r.label.c_str(), g_fName, T.t1, RectF(r.r.X + S(6), r.r.Y, r.r.Width - S(100), r.r.Height));
                Text(g, r.on ? L"On" : L"Off", g_f11, T.t2, RectF(r.r.X + r.r.Width - S(46) - S(10) - S(50), r.r.Y, S(50), r.r.Height), StringAlignmentFar);
                DrawSwitch(g, r.r.X + r.r.Width - S(4) - S(40), r.r.Y + r.r.Height / 2, r.on);
            } else DrawSwitch(g, r.r.X, r.r.Y + r.r.Height / 2, r.on);
        } else if (r.kind == 22) {
            if (r.val.empty()) { if (r.on) { FillRound(g, sel, r.r, S(6)); Text(g, r.label.c_str(), &fB, T.t1, r.r, StringAlignmentCenter); } else btn(r.r, hot, r.label); }
            else { FillRound(g, r.on ? WithAlpha(T.accent, hot ? 200 : 170) : (hot ? T.subtle3 : T.subtle2), r.r, S(6)); std::string nm(r.val.begin(), r.val.end()); Icon(g, nm.c_str(), S(15), r.on ? Color(255, 255, 255, 255) : T.t1, r.r.X + r.r.Width / 2, r.r.Y + r.r.Height / 2); }   // an icon button; on (accent) while its picture is being adjusted
        } else if (r.kind == 4) {
            Text(g, r.label.c_str(), g_f11, T.t2, r.r);
        }
    }
    g.ResetClip();
    { RectF th; if (PvSbThumb(&th, nullptr)) { bool act = g_pvSb || g_pvHot == -2; RectF q = th; if (!act) { q.X += S(2.5f); q.Width = S(3); } else { q.X += S(1); q.Width = S(6); } FillRound(g, T.dark ? Color(act ? 150 : 90, 255, 255, 255) : Color(act ? 130 : 80, 0, 0, 0), q, q.Width / 2); } }
    HBITMAP hb = nullptr; bmp.GetHBITMAP(Color(0, 0, 0, 0), &hb);
    HDC sdc = GetDC(nullptr), mdc = CreateCompatibleDC(sdc); HGDIOBJ old = SelectObject(mdc, hb);
    POINT dst = g_pvPos, src = {0, 0}; SIZE sz = {W, H}; BLENDFUNCTION bf = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(g_pvPanel, sdc, &dst, &sz, mdc, &src, 0, &bf, ULW_ALPHA);
    SelectObject(mdc, old); DeleteDC(mdc); DeleteObject(hb); ReleaseDC(nullptr, sdc);
    PvDropSync();
}
static void PvChanged() { if (g_set && IsWindow(g_set)) InvalidateRect(g_set, nullptr, FALSE); PvRender(); }
static void PvEditSet(int e) {   // start or stop adjusting a picture on the preview: its card opens, its pencil lights, the picture gets its outline
    if (e == g_pvEdit) return;
    g_pvEdit = e;
    if (e && !g_pvSecOpen[e]) { g_pvSecOpen[e] = true; if (g_pvPanel) SetTimer(g_pvPanel, 9, 15, nullptr); }
    if (g_clockPrev) InvalidateRect(g_clockPrev, nullptr, FALSE);
    PvChanged();
}
static HWND g_pvDrop = nullptr; static int g_pvDropHot = -1, g_pvDropId = -1;
static LRESULT CALLBACK PvDropProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {   // the list of a dropdown: a small window of its own, so it can reach past the panel
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h, &ps); EndPaint(h, &ps); return 0; }
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_SETCURSOR: SetCursor(LoadCursor(nullptr, IDC_ARROW)); return TRUE;
    case WM_MOUSEMOVE: {
        int i = ((short)HIWORD(lp) - (int)S(4)) / (int)S(28); if ((short)HIWORD(lp) < S(4)) i = -1;
        if (i != g_pvDropHot) { g_pvDropHot = i; PvDropSync(); }
        TRACKMOUSEEVENT te = {sizeof(te), TME_LEAVE, h, 0}; TrackMouseEvent(&te); return 0;
    }
    case WM_MOUSELEAVE: if (g_pvDropHot != -1) { g_pvDropHot = -1; PvDropSync(); } return 0;
    case WM_LBUTTONDOWN: {
        int y = (short)HIWORD(lp), i = y < S(4) ? -1 : (y - (int)S(4)) / (int)S(28);
        if (i >= 0 && i < (int)PvOpts(g_pvDropId).size()) { int id = g_pvDropId; PvApply(id, i); g_pvOpen = -1; PvChanged(); if (g_clockPrev) InvalidateRect(g_clockPrev, nullptr, FALSE); }
        return 0;
    }
    }
    return DefWindowProcW(h, msg, wp, lp);
}
static void PvDropSync() {   // shows, moves or hides the open dropdown's list to match the panel
    const PvRow* row = nullptr;
    if (g_pvOpen >= 0 && g_pvPanel) for (auto& r : g_pvRows) if ((r.kind == 1 || r.kind == 7) && r.id == g_pvOpen && r.r.Y >= g_pvHeadH - S(4) && r.r.Y + r.r.Height <= g_pvViewH + S(4)) { row = &r; break; }
    if (!row) { if (g_pvDrop) ShowWindow(g_pvDrop, SW_HIDE); g_pvDropHot = -1; return; }
    if (!g_pvDrop) {
        static bool reg = false;
        if (!reg) { WNDCLASSW wc = {}; wc.lpfnWndProc = PvDropProc; wc.hInstance = g_inst; wc.lpszClassName = L"KnobPvDrop"; wc.hCursor = LoadCursor(nullptr, IDC_ARROW); RegisterClassW(&wc); reg = true; }
        g_pvDrop = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED, L"KnobPvDrop", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, g_inst, nullptr);
        if (!g_pvDrop) return;
    }
    g_pvDropId = row->id;
    std::vector<std::wstring> o = PvOpts(row->id); int cur = PvCur(row->id);
    float w = S(150); for (auto& t : o) w = std::max(w, MeasureW(t.c_str(), g_f11) + S(44));
    w = std::max(w, row->r.Width * 0.45f);
    float ih = S(28), hgt = o.size() * ih + S(8);
    int W = (int)lroundf(w), H = (int)lroundf(hgt);
    int x = g_pvPos.x + (int)lroundf(row->r.X + row->r.Width) - W, y = g_pvPos.y + (int)lroundf(row->r.Y + row->r.Height + S(2));
    if (y + H > g_pvMonRc.bottom - S(8)) { int up = g_pvPos.y + (int)lroundf(row->r.Y - S(2)) - H; y = up >= g_pvMonRc.top + S(8) ? up : (int)(g_pvMonRc.bottom - S(8)) - H; }
    x = std::max<int>(g_pvMonRc.left + (int)S(8), std::min<int>(x, g_pvMonRc.right - W - (int)S(8))); y = std::max<int>(g_pvMonRc.top + (int)S(8), y);
    Bitmap bmp(W, H, PixelFormat32bppPARGB); Graphics g(&bmp);
    g.SetSmoothingMode(SmoothingModeAntiAlias); g.SetTextRenderingHint(TextRenderingHintAntiAlias); g.Clear(Color(0, 0, 0, 0));
    RectF all(0.5f, 0.5f, (float)W - 1.f, (float)H - 1.f);
    FillRound(g, T.dark ? Color(246, 38, 38, 42) : Color(250, 250, 250, 252), all, S(9));
    { GraphicsPath gp; AddRound(gp, all, S(9)); Pen bp(T.dark ? Color(60, 255, 255, 255) : Color(50, 0, 0, 0), 1.f); g.DrawPath(&bp, &gp); }
    for (int i = 0; i < (int)o.size(); i++) {
        RectF ir(S(4), S(4) + i * ih, (float)W - S(8), ih);
        if (i == cur) FillRound(g, T.selRow[i == g_pvDropHot ? 1 : 0], ir, S(6)); else if (i == g_pvDropHot) FillRound(g, T.subtle3, ir, S(6));
        Text(g, o[i].c_str(), g_f11, T.t1, RectF(ir.X + S(12), ir.Y, ir.Width - S(24), ir.Height));
    }
    HBITMAP hb = nullptr; bmp.GetHBITMAP(Color(0, 0, 0, 0), &hb);
    HDC sdc = GetDC(nullptr), mdc = CreateCompatibleDC(sdc); HGDIOBJ old = SelectObject(mdc, hb);
    POINT dst = {x, y}, src = {0, 0}; SIZE sz = {W, H}; BLENDFUNCTION bf = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(g_pvDrop, sdc, &dst, &sz, mdc, &src, 0, &bf, ULW_ALPHA);
    SelectObject(mdc, old); DeleteDC(mdc); DeleteObject(hb); ReleaseDC(nullptr, sdc);
    SetWindowPos(g_pvDrop, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}
static int PvHit(int x, int y) {
    for (int i = (int)g_pvRows.size() - 1; i >= 0; i--) { const PvRow& r = g_pvRows[i]; if (r.kind == 4 || r.kind == 14 || r.kind == 26 || r.kind == 32) continue; if (r.clipB > 0 && y >= r.clipB) continue; if ((r.kind < 10 || r.kind > 13) && (y < g_pvHeadH || y >= g_pvViewH)) continue; RectF q = r.r; if (r.kind == 16) { q.X -= S(4); q.Width += S(8); q.Y -= S(8); q.Height += S(16); } if (x >= q.X && x < q.X + q.Width && y >= q.Y && y < q.Y + q.Height) return i; }
    return -1;
}
static void PvStepTo(int x) {
    for (const PvRow& r : g_pvRows) if (r.kind == 30 && r.id == g_pvStep) {
        RectF sl = PvStepRect(r.r);
        int k = StepSnap((int)lroundf(std::max(0.f, std::min(1.f, (x - sl.X) / sl.Width)) * 100));
        if (k != PvCur(r.id)) { PvApply(r.id, k, false); PvChanged(); if (g_clockPrev) { if (r.id == 50 || r.id == 54 || r.id == 55 || r.id == 57) PvGestureTick(g_clockPrev); else InvalidateRect(g_clockPrev, nullptr, FALSE); } }   // a picture's slider only moves pictures: the clock layer stays as it is
        return;
    }
}
static void PvStartScene() {   // the preview itself, on the screen Settings is on
    if (g_pvView == 0) {
        static bool reg = false;
        if (!reg) { WNDCLASSW wc = {}; wc.lpfnWndProc = ClockPrevProc; wc.hInstance = g_inst; wc.lpszClassName = L"KnobClockPrev"; wc.hCursor = LoadCursor(nullptr, IDC_ARROW); RegisterClassW(&wc); reg = true; }
        if (g_ckNow) MediaStart();
        RECT r = g_pvMonRc;
        g_clockPrev = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED, L"KnobClockPrev", L"", WS_POPUP, r.left, r.top, r.right - r.left, r.bottom - r.top, nullptr, nullptr, g_inst, nullptr);
        if (!g_clockPrev) return;
        SetWindowLongPtrW(g_clockPrev, GWLP_USERDATA, ((LONG_PTR)(GetTickCount() % 9409) << 1) | 1);
        SetTimer(g_clockPrev, 1, 1000, nullptr);
        SetLayeredWindowAttributes(g_clockPrev, 0, 0, LWA_ALPHA); g_ckFadeT0 = GetTickCount(); SetTimer(g_clockPrev, 2, 15, nullptr);   // fades in over whatever was showing
        ShowWindow(g_clockPrev, SW_SHOWNOACTIVATE);
    } else PartyStart();
    if (g_pvPanel) { SetWindowPos(g_pvPanel, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); PopRaise(); }   // the panel stays above whichever one just opened
}
static void PvPick(HWND owner, int id) {   // choose or remove one of the two black-screen pictures
    if (id == 66 || id == 67) { int want = id == 67 ? 2 : 1; PvEditSet(g_pvEdit == want ? 0 : want); return; }   // the pencil: adjust it on the preview itself (again to stop)
    if (id == 68) { g_pvEdit = 0; return; }
    if (id == 69) { int sl = g_pvEdit == 1 ? 0 : 1; g_picZ[sl] = 100; g_picX[sl] = g_picY[sl] = 0; if (sl == 1) { g_pipRound = 20; if (g_pipPos == 3) { g_pipPos = 0; } } return; }
    if (id == 61) { g_picFile.clear(); g_picFull = false; if (g_pvEdit == 1) PvEditSet(0); return; }
    if (id == 65) { g_picFile2.clear(); g_picSmall = false; if (g_pvEdit == 2) PvEditSet(0); return; }
    std::wstring& dst = id == 59 ? g_picFile : g_picFile2; bool& on = id == 59 ? g_picFull : g_picSmall;
    wchar_t f[MAX_PATH] = {}; OPENFILENAMEW of = {sizeof(of)};
    of.hwndOwner = owner; of.lpstrFilter = L"Pictures\0*.jpg;*.jpeg;*.png;*.bmp;*.gif;*.tif;*.tiff\0All files\0*.*\0"; of.lpstrFile = f; of.nMaxFile = MAX_PATH;
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR; of.lpstrTitle = id == 59 ? L"Background picture for the black screen" : L"PiP picture for the black screen";
    if (GetOpenFileNameW(&of)) { dst = f; on = true; g_pvSecOpen[id == 59 ? 1 : 2] = true; if (g_pvPanel) SetTimer(g_pvPanel, 9, 15, nullptr); }
}
static LRESULT CALLBACK PvProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h, &ps); EndPaint(h, &ps); return 0; }
    case WM_SETCURSOR: SetCursor(LoadCursor(nullptr, IDC_ARROW)); return TRUE;
    case WM_MOUSEMOVE: {
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
        if (g_pvSb) {
            RectF th, tr; if (PvSbThumb(&th, &tr)) { float f = (y - g_pvSbOff - tr.Y) / std::max(1.f, tr.Height - th.Height); g_pvScroll = g_pvScrollT = std::max(0.f, std::min(1.f, f)) * (g_pvContentH - g_pvViewH); PvRender(); }
            return 0;
        }
        if (g_pvStep) { PvStepTo(x); return 0; }
        if (g_pvDrag) { POINT p; GetCursorPos(&p); g_pvPos.x = p.x - g_pvDragOff.x; g_pvPos.y = p.y - g_pvDragOff.y; g_pvManual = true; PvRender(); return 0; }
        int hot = PvHit(x, y); { RectF th; if (hot < 0 && PvSbThumb(&th, nullptr) && x >= th.X - S(4) && y >= th.Y && y < th.Y + th.Height) hot = -2; } if (hot != g_pvHot) { g_pvHot = hot; PvRender(); }
        TRACKMOUSEEVENT te = {sizeof(te), TME_LEAVE, h, 0}; TrackMouseEvent(&te); return 0;
    }
    case WM_TIMER:
        if (wp == 5) { KillTimer(h, 5); PvFlushOld(); }
        else if (wp == 9) {   // a folding section opens or closes smoothly
            bool moving = false;
            for (int q = 0; q < 3; q++) { float t = g_pvSecOpen[q] ? 1.f : 0.f, d = t - g_pvSecA[q]; if (std::fabs(d) < 0.01f) g_pvSecA[q] = t; else { g_pvSecA[q] += d * 0.22f; moving = true; } }
            if (!moving) KillTimer(h, 9);
            PvRender();
        }
        else if (wp == 8) {   // the scroll eases to where the wheel sent it
            float d = g_pvScrollT - g_pvScroll;
            if (std::fabs(d) < 0.5f) { g_pvScroll = g_pvScrollT; KillTimer(h, 8); } else g_pvScroll += d * 0.3f;
            PvRender();
        }
        else if (wp == 7) {   // Esc works wherever the focus is (a click on the picture or another window took it away), and the panel never ends up under the preview
            static DWORD up = 0; DWORD now = GetTickCount();
            if (now - up > 400) { up = now; SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); if (g_pvDrop && IsWindowVisible(g_pvDrop)) SetWindowPos(g_pvDrop, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); PopRaise(); }
            static bool was = false; bool down = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
            if (down && !was && now - g_pvOpenT > 400 && GetForegroundWindow() != g_set && GetForegroundWindow() != g_hwnd) { was = true; if (g_pvOpen >= 0) { g_pvOpen = -1; PvRender(); } else if (g_pvEdit) PvEditSet(0); else PvClose(); return 0; }   // (Settings, or the main panel, in front: Esc is theirs, not the preview's)
            was = down;
        }
        return 0;
    case WM_MOUSEHWHEEL: case WM_MOUSEWHEEL: {
        { POINT pt = {(short)LOWORD(lp), (short)HIWORD(lp)}; RECT wr; GetWindowRect(h, &wr);
          if (!PtInRect(&wr, pt)) { if (g_clockPrev) SendMessageW(g_clockPrev, msg, wp, lp); return 0; } }   // not over the panel: it's for the picture
        if (msg == WM_MOUSEHWHEEL) return 0;
        if (g_pvOpen >= 0) { g_pvOpen = -1; PvDropSync(); }
        if (g_pvContentH <= g_pvViewH + 0.5f) return 0;
        g_pvScrollT = std::max(0.f, std::min(g_pvContentH - g_pvViewH, g_pvScrollT - GET_WHEEL_DELTA_WPARAM(wp) / 120.f * S(70)));
        SetTimer(h, 8, 15, nullptr); return 0;
    }
    case WM_MOUSELEAVE: if (g_pvHot != -1 && !g_pvSb && !g_pvDrag && !g_pvStep) { g_pvHot = -1; PvRender(); } return 0;
    case WM_LBUTTONDOWN: {
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp), i = PvHit(x, y);
        { RectF th, tr; if (x >= S(PV_W) - S(18) && y >= g_pvHeadH && PvSbThumb(&th, &tr)) {   // the scrollbar: drag the slider, or click the rail to jump there
            if (!(y >= th.Y && y < th.Y + th.Height)) { float f = (y - th.Height / 2 - tr.Y) / std::max(1.f, tr.Height - th.Height); g_pvScroll = g_pvScrollT = std::max(0.f, std::min(1.f, f)) * (g_pvContentH - g_pvViewH); PvRender(); PvSbThumb(&th, &tr); }
            g_pvSb = 1; g_pvSbOff = y - th.Y; SetCapture(h); PvRender(); return 0; } }
        if (i < 0) { if (y < S(48)) { POINT p; GetCursorPos(&p); g_pvDragOff = {p.x - g_pvPos.x, p.y - g_pvPos.y}; g_pvDrag = true; SetCapture(h); } return 0; }   // the strip at the top moves it
        PvRow r = g_pvRows[i];
        if (r.kind == 13) { PvClose(); return 0; }
        if (r.kind == 24) { g_pvSecOpen[r.id] = !g_pvSecOpen[r.id]; if (!g_pvSecOpen[r.id] && g_pvEdit == r.id && r.id > 0) PvEditSet(0); SetTimer(h, 9, 15, nullptr); PvRender(); return 0; }   // folding a picture's card stops adjusting it
        if (r.kind == 31) { g_ckItal = !g_ckItal; SaveSettings(); if (g_clockPrev) InvalidateRect(g_clockPrev, nullptr, FALSE); PvChanged(); return 0; }
        if (r.kind == 12) { g_pvHidden = !g_pvHidden; g_pvOpen = -1; PvRender(); return 0; }
        if (r.kind == 10 || r.kind == 11) {
            int v = r.kind == 11;
            if (v != g_pvView) {
                PvFlushOld();
                g_pvOld = v == 1 ? g_clockPrev : g_party;
                g_pvView = v; g_pvOpen = -1; g_pvScroll = g_pvScrollT = 0; g_pvManual = false; g_pvEdit = 0; PvStartScene(); PvChanged();
                SetTimer(h, 5, 500, nullptr);   // then the old one goes
            }
            return 0;
        }
        if (r.kind == 9 || r.kind == 16) { PvApply(r.id, r.idx); PvChanged(); return 0; }
        if (r.kind == 1 || r.kind == 7) { g_pvOpen = g_pvOpen == r.id ? -1 : r.id; PvRender(); return 0; }
        if (g_pvOpen >= 0) g_pvOpen = -1;   // any other click folds the list (the click still counts)
        if (r.kind == 22) { PvPick(h, r.id); SaveSettings(); if (g_clockPrev) InvalidateRect(g_clockPrev, nullptr, FALSE); PvChanged(); return 0; }
        if (r.kind == 5) { PvApply(r.id, r.idx); g_pvOpen = -1; PvChanged(); return 0; }
        if (r.kind == 2 || r.kind == 20) {
            if (r.id == 40) g_ckDate = !g_ckDate; else if (r.id == 44) g_ckItal = !g_ckItal; else if (r.id == 41) { g_ckNow = !g_ckNow; if (g_ckNow) MediaStart(); } else if (r.id == 28) g_partyInfo = !g_partyInfo; else if (r.id == 33) g_partyCover = !g_partyCover;
            else if (r.id == 42) g_picFull = !g_picFull; else if (r.id == 43) g_picSmall = !g_picSmall;
            SaveSettings(); if (g_clockPrev) InvalidateRect(g_clockPrev, nullptr, FALSE); PvChanged(); return 0;
        }
        if (r.kind == 30) { if (x >= PvStepRect(r.r).X - S(14)) { g_pvStep = r.id; SetCapture(h); PvStepTo(x); } return 0; }
        return 0;
    }
    case WM_LBUTTONUP: if (g_pvDrag || g_pvStep || g_pvSb) { g_pvSb = 0; if (g_pvStep) { SaveSettings(); if (g_clockPrev) InvalidateRect(g_clockPrev, nullptr, FALSE); } g_pvDrag = false; g_pvStep = 0; ReleaseCapture(); PvRender(); } return 0;
    case WM_KEYDOWN: if (wp == VK_ESCAPE) { if (g_pvOpen >= 0) { g_pvOpen = -1; PvRender(); } else if (g_pvEdit) PvEditSet(0); else PvClose(); return 0; } break;
    case WM_DESTROY: if (g_pvPanel == h) g_pvPanel = nullptr; if (g_pvDrop) { DestroyWindow(g_pvDrop); g_pvDrop = nullptr; } return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}
static void PvOpen(int view) {
    if (g_pvPanel) { PvClose(); return; }
    g_pvView = view; g_pvHidden = false; g_pvOpen = -1; g_pvManual = false; g_pvHot = -1;
    MONITORINFO mi = {sizeof(mi)}; HMONITOR hm = MonitorFromWindow(g_set ? g_set : g_hwnd, MONITOR_DEFAULTTOPRIMARY); GetMonitorInfoW(hm, &mi);
    g_pvMonRc = mi.rcMonitor; g_pvMode = true;
    static bool reg = false;
    if (!reg) { WNDCLASSW wc = {}; wc.lpfnWndProc = PvProc; wc.hInstance = g_inst; wc.lpszClassName = L"KnobPreviewPanel"; wc.hCursor = LoadCursor(nullptr, IDC_ARROW); RegisterClassW(&wc); reg = true; }
    g_pvPanel = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED, L"KnobPreviewPanel", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, g_inst, nullptr);
    if (!g_pvPanel) { g_pvMode = false; return; }
    PvStartScene(); PvRender();
    ShowWindow(g_pvPanel, SW_SHOW); SetForegroundWindow(g_pvPanel);   // so Esc reaches it
    g_pvOpenT = GetTickCount(); SetTimer(g_pvPanel, 7, 40, nullptr);
}
static bool g_pvPanel_alive() { return g_pvPanel != nullptr; }
static void PvRaise() { if (g_pvPanel) { SetWindowPos(g_pvPanel, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); SetFocus(g_pvPanel); PopRaise(); } }
static Gdiplus::Bitmap* ClockPreview(int pw, int ph) {   // the black screen in miniature, for Settings; redrawn only when something about it changed
    static Gdiplus::Bitmap* bmp = nullptr; static std::wstring key;
    SYSTEMTIME st; GetLocalTime(&st); MSess* m = MediaCur();
    wchar_t kb[160]; swprintf(kb, 160, L"%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d", pw, ph, g_ckStyle, g_ckSize, g_ckBright, g_ckColour, g_ckHour, g_ckPos, g_ckDate, g_ckNow, g_picFull, g_picSmall, g_picDim, (int)st.wHour, (int)st.wMinute, g_coverGen, (int)g_scale, g_pipPos);
    std::wstring k = kb; k += L"|c" + std::to_wstring(g_ckWt) + std::to_wstring(g_ckStack) + std::to_wstring(g_ckItal) + g_ckFont; k += L"|" + std::to_wstring(g_picZ[0]) + L"," + std::to_wstring(g_picX[0]) + L"," + std::to_wstring(g_picY[0]) + L"," + std::to_wstring(g_picZ[1]) + L"," + std::to_wstring(g_picX[1]) + L"," + std::to_wstring(g_picY[1]) + L"," + std::to_wstring(g_pipRound) + L"," + std::to_wstring(g_pipPos) + L"," + std::to_wstring(g_pipFX) + L"," + std::to_wstring(g_pipFY) + L"|" + std::to_wstring(g_ckCustom) + L"|" + std::to_wstring(g_npPos) + L"|" + std::to_wstring(g_ckDrift) + L"|" + g_picFile + L"|" + g_picFile2 + L"|" + (g_ckNow && m ? m->title : L"");
    if (!bmp || k != key) {
        delete bmp; bmp = new Gdiplus::Bitmap(pw, ph, PixelFormat32bppPARGB); key = k;
        int sw = std::max(800, GetSystemMetrics(SM_CXSCREEN)), sh = std::max(450, GetSystemMetrics(SM_CYSCREEN));
        Graphics pg(bmp); pg.ScaleTransform(pw / (float)sw, ph / (float)sh);
        DrawClockScene(pg, sw, sh, 0, true);
    }
    return bmp;
}

// ---------------------------------------------------------------- refresh rate on battery
// Energy saver (battery saver before Windows 11 24H2). Windows has no switch for apps, only its "turn on at" battery level, a normal
// power setting: Knob's shortcut sets it to 100% (on at once), and to put it back off returns the level that was there. On power,
// where that level doesn't apply, the shortcut opens Windows' page for it instead. A borrowed level is returned on plug-in too, and at
// the next start if Knob was closed with it borrowed, so the setting never stays at 100%.
static const GUID kEsSub = {0xde830923, 0xa562, 0x41af, {0xa0, 0x86, 0xe3, 0xa2, 0xc6, 0xba, 0xd2, 0xda}};
static const GUID kEsThreshold = {0xe69653ca, 0xcf7f, 0x4f05, {0xaa, 0x73, 0xcb, 0x83, 0x3f, 0xa9, 0x0a, 0xd4}};
static bool EsLevel(int* read, int write) {   // read or write the "turn on at" level of the active power plan (on battery), and apply it
    typedef DWORD (WINAPI* PGet)(HKEY, GUID**); typedef DWORD (WINAPI* PRead)(HKEY, const GUID*, const GUID*, const GUID*, LPDWORD);
    typedef DWORD (WINAPI* PWrite)(HKEY, const GUID*, const GUID*, const GUID*, DWORD); typedef DWORD (WINAPI* PSet)(HKEY, const GUID*);
    static HMODULE m = LoadLibraryW(L"powrprof.dll"); if (!m) return false;
    auto get = (PGet)(void*)GetProcAddress(m, "PowerGetActiveScheme"); auto rd = (PRead)(void*)GetProcAddress(m, "PowerReadDCValueIndex");
    auto wr = (PWrite)(void*)GetProcAddress(m, "PowerWriteDCValueIndex"); auto set = (PSet)(void*)GetProcAddress(m, "PowerSetActiveScheme");
    if (!get || !rd || !wr || !set) return false;
    GUID* sch = nullptr; if (get(nullptr, &sch) != ERROR_SUCCESS || !sch) return false;
    bool ok = true;
    if (read) { DWORD v = 0; ok = rd(nullptr, sch, &kEsSub, &kEsThreshold, &v) == ERROR_SUCCESS; *read = (int)v; }
    if (write >= 0) ok = wr(nullptr, sch, &kEsSub, &kEsThreshold, (DWORD)write) == ERROR_SUCCESS && set(nullptr, sch) == ERROR_SUCCESS;
    LocalFree(sch);
    return ok;
}
static void EsGiveBack() {   // the borrowed level back where it was
    if (g_esPrev < 0) return;
    if (EsLevel(nullptr, g_esPrev)) { KLog(L"APP", L"energy saver: its turn-on level is back to %d%%", g_esPrev); g_esPrev = -1; SaveSettings(); }
}
static void EnergySaverToggle() {
    SYSTEM_POWER_STATUS ps{}; GetSystemPowerStatus(&ps);
    bool on = (ps.SystemStatusFlag & 1) != 0;
    if (ps.ACLineStatus == 1) {   // on power: the level does nothing here; Windows' own page has the switch
        ShellExecuteW(nullptr, L"open", L"ms-settings:batterysaver", nullptr, nullptr, SW_SHOWNORMAL); return;
    }
    if (!on) {
        int cur = 0; if (!EsLevel(&cur, -1)) { KLog(L"APP", L"energy saver: its setting can't be read"); return; }
        if (g_esPrev < 0) { g_esPrev = cur; SaveSettings(); }   // remembered before it's changed, so it can always go back
        if (!EsLevel(nullptr, 100)) { KLog(L"APP", L"energy saver: couldn't turn it on"); EsGiveBack(); return; }
        KLog(L"APP", L"energy saver on (its turn-on level %d%% borrowed)", g_esPrev);
    } else {
        int usual = g_esPrev; if (usual < 0 && !EsLevel(&usual, -1)) return;   // turned on by Windows itself: its own level is the usual one
        int back = usual;
        if (ps.BatteryLifePercent != 255 && back >= (int)ps.BatteryLifePercent) back = 0;   // the battery is already under the usual level: it would come straight back on
        if (back == usual && g_esPrev < 0) { KLog(L"APP", L"energy saver: on by Windows itself, not by its level; its own switch turns it off"); ShellExecuteW(nullptr, L"open", L"ms-settings:batterysaver", nullptr, nullptr, SW_SHOWNORMAL); return; }
        if (!EsLevel(nullptr, back)) return;
        KLog(L"APP", L"energy saver off");
        g_esPrev = back == usual ? -1 : usual;   // at 0 for now: the usual level goes back on plug-in
        SaveSettings();
    }
}
static void RateBatApply() {   // the laptop screen: 60 Hz on battery, its highest on power (only when the power source changes)
    if (!g_rateBat || !g_monsLoaded) return;
    SYSTEM_POWER_STATUS ps; if (!GetSystemPowerStatus(&ps) || ps.ACLineStatus > 1) return;
    bool bat = ps.ACLineStatus == 0;
    for (int i = 0; i < (int)g_mons.size(); i++) {
        MonUI& m = g_mons[i];
        if (!m.internal || m.rates.size() < 2) continue;
        int lo = *std::min_element(m.rates.begin(), m.rates.end()), hi = *std::max_element(m.rates.begin(), m.rates.end());
        int want = bat ? (std::find(m.rates.begin(), m.rates.end(), 60) != m.rates.end() ? 60 : lo) : hi;
        if (want != m.rate) SetRefreshRate(i, want);
    }
}

// ---------------------------------------------------------------- arrangement at real size (Settings › Display)
// Windows lines screens up by their pixels, so a small sharp laptop screen looks bigger than a large monitor and the
// edges between them don't meet. Here they're drawn at their real size; drag one where it is on your desk and Apply
// tells Windows. Nothing runs afterwards: the mouse simply crosses where the edges really meet.
struct ArrScreen { int mon = -1; float wmm = 0, hmm = 0; };
static ArrScreen g_arrMain, g_arrOther;
static int g_arrSide = 0;            // where the other screen sits: 0 above, 1 right, 2 below, 3 left of the main one
static float g_arrOff = 0;           // its centre's offset along that edge, in mm
static bool g_arrPix = false, g_arrDrag = false, g_arrDirty = false;
static PointF g_arrGrab, g_arrGrabC; static std::wstring g_arrMsg;
static bool g_lockPop[5] = {};   // Try: the state each lock key showed last
static RectF g_arrRMain, g_arrROther; static float g_arrScale = 1;   // last drawn: px per mm
static bool EdidSize(const std::wstring& gdi, float& wmm, float& hmm) {   // the screen's real size, from its EDID
    DISPLAY_DEVICEW dd = {sizeof(dd)};
    if (!EnumDisplayDevicesW(gdi.c_str(), 0, &dd, EDD_GET_DEVICE_INTERFACE_NAME)) return false;
    std::wstring id = dd.DeviceID;   // \\?\DISPLAY#DELA1C4#5&2d4e8a3&0&UID4353#{...}
    std::vector<std::wstring> part; std::wstring cur;
    for (wchar_t c : id) { if (c == L'#') { part.push_back(cur); cur.clear(); } else cur += c; }
    if (part.size() < 3) return false;
    std::wstring key = L"SYSTEM\\CurrentControlSet\\Enum\\DISPLAY\\" + part[1] + L"\\" + part[2] + L"\\Device Parameters";
    BYTE e[256]; DWORD sz = sizeof(e);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"EDID", RRF_RT_REG_BINARY, nullptr, e, &sz) != ERROR_SUCCESS || sz < 128) return false;
    int w = e[66] | ((e[68] & 0xF0) << 4), h = e[67] | ((e[68] & 0x0F) << 8);   // first detailed timing: mm
    if (w < 100 || h < 60) { w = e[21] * 10; h = e[22] * 10; }                   // else the basic block: cm
    if (w < 100 || h < 60) return false;
    wmm = (float)w; hmm = (float)h;
    return true;
}
static bool ArrReady() {   // two screens side by side (not duplicated), both with a known size
    std::vector<int> act; for (int i = 0; i < (int)g_mons.size(); i++) if (g_mons[i].cloneOf < 0 && g_mons[i].rc.right > g_mons[i].rc.left) act.push_back(i);
    if (act.size() != 2) return false;
    int mi = g_mons[act[0]].rc.left == 0 && g_mons[act[0]].rc.top == 0 ? act[0] : act[1], oi = mi == act[0] ? act[1] : act[0];
    if (g_arrMain.mon != mi || g_arrOther.mon != oi) {   // (re)read the sizes and start from what Windows has now
        g_arrMain = ArrScreen(); g_arrOther = ArrScreen();
        if (g_demo) { g_arrMain = {mi, 302, 189}; g_arrOther = {oi, 598, 336}; }
        else if (!EdidSize(g_mons[mi].gdi, g_arrMain.wmm, g_arrMain.hmm) || !EdidSize(g_mons[oi].gdi, g_arrOther.wmm, g_arrOther.hmm)) return false;
        g_arrMain.mon = mi; g_arrOther.mon = oi;
        const RECT& a = g_mons[mi].rc; const RECT& b = g_mons[oi].rc;
        float mmpx = g_arrMain.wmm / std::max(1L, a.right - a.left);
        if (b.bottom <= a.top) g_arrSide = 0; else if (b.left >= a.right) g_arrSide = 1; else if (b.top >= a.bottom) g_arrSide = 2; else g_arrSide = 3;
        g_arrOff = g_arrSide % 2 == 0 ? ((b.left + b.right) / 2.f - (a.left + a.right) / 2.f) * mmpx : ((b.top + b.bottom) / 2.f - (a.top + a.bottom) / 2.f) * mmpx;
        g_arrDirty = false;
    }
    return g_arrMain.wmm > 0 && g_arrOther.wmm > 0;
}
static void ArrClamp() {   // they always share at least a bit of edge
    float half = g_arrSide % 2 == 0 ? (g_arrMain.wmm + g_arrOther.wmm) / 2 : (g_arrMain.hmm + g_arrOther.hmm) / 2;
    g_arrOff = std::max(-half + 40, std::min(half - 40, g_arrOff));
}
static bool ArrApply() {   // the middle of the shared edge lines up exactly; the rest as near as pixels allow
    if (!ArrReady()) return false;
    const MonUI& M = g_mons[g_arrMain.mon]; const MonUI& O = g_mons[g_arrOther.mon];
    int mw = M.rc.right - M.rc.left, mh = M.rc.bottom - M.rc.top, ow = O.rc.right - O.rc.left, oh = O.rc.bottom - O.rc.top;
    int x = 0, y = 0;
    if (g_arrSide % 2 == 0) {
        float c = g_arrMain.wmm / 2 + g_arrOff, a0 = std::max(0.f, c - g_arrOther.wmm / 2), a1 = std::min(g_arrMain.wmm, c + g_arrOther.wmm / 2), mid = (a0 + a1) / 2;
        float pm = mid * mw / g_arrMain.wmm, po = (mid - (c - g_arrOther.wmm / 2)) * ow / g_arrOther.wmm;
        x = M.rc.left + (int)lroundf(pm - po); y = g_arrSide == 0 ? M.rc.top - oh : M.rc.bottom;
    } else {
        float c = g_arrMain.hmm / 2 + g_arrOff, a0 = std::max(0.f, c - g_arrOther.hmm / 2), a1 = std::min(g_arrMain.hmm, c + g_arrOther.hmm / 2), mid = (a0 + a1) / 2;
        float pm = mid * mh / g_arrMain.hmm, po = (mid - (c - g_arrOther.hmm / 2)) * oh / g_arrOther.hmm;
        y = M.rc.top + (int)lroundf(pm - po); x = g_arrSide == 1 ? M.rc.right : M.rc.left - ow;
    }
    if (g_demo) { g_arrDirty = false; return true; }
    DEVMODEW dm = {}; dm.dmSize = sizeof(dm);
    if (!EnumDisplaySettingsW(O.gdi.c_str(), ENUM_CURRENT_SETTINGS, &dm)) return false;
    dm.dmFields = DM_POSITION; dm.dmPosition.x = x; dm.dmPosition.y = y;
    if (ChangeDisplaySettingsExW(O.gdi.c_str(), &dm, nullptr, CDS_UPDATEREGISTRY | CDS_NORESET, nullptr) != DISP_CHANGE_SUCCESSFUL) return false;
    ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr);
    g_arrDirty = false;
    return true;
}

// ---------------------------------------------------------------- keys for the flyouts: media keys and lock keys, heard without taking them
// Raw input with INPUTSINK only listens (the key still does its normal job), and only while a flyout that needs it is on.
static int g_lockPending = -1; static bool g_lockKnown[4] = {}; static bool g_lockLast[4] = {};
static void BriWatchSync(); static void OsdParkSync();
static void FlyoutKeysSync() {
    BriWatchSync();
    if (g_popMedia || g_popNext) MediaStart();
    OsdParkSync();
    bool want = g_popMedia || g_popLock || g_osdReplace;
    if (want == g_inKeys) return;
    g_inKeys = want; InputSync();
}
static bool g_volKeyArmed = false;
static DWORD g_otherKeyT = 0, g_briEvtT = 0;   // a volume or media key (Windows shows its bar for those too); the last brightness change
static void FlyoutKey(USHORT vk) {
    g_otherKeyT = GetTickCount();
    if (vk >= VK_VOLUME_MUTE && vk <= VK_VOLUME_UP) {   // a volume key: the level is still moving, so show the flyout a moment later (also covers drivers that don't announce the change)
        KLog(L"FLY", L"volume key %u heard (media flyout %s, player %s, panel %s)", (unsigned)vk, g_popMedia ? L"on" : L"off", MediaCur() ? L"known" : L"none", g_visible ? L"open" : L"closed");
        if (g_popMedia) MediaStart();
        if (g_popMedia || g_osdReplace) {
            int d = DefaultOut();
            bool atEnd = d >= 0 && ((vk == VK_VOLUME_UP && g_out[d].level >= 0.995f) || (vk == VK_VOLUME_DOWN && g_out[d].level <= 0.005f && !g_out[d].mute));
            if (atEnd) PopVolumeChanged();   // at 0 or 100 nothing changes, so nothing else will show it: the card now, on the key itself
            else if (!g_volKeyArmed) { g_volKeyArmed = true; SetTimer(g_hwnd, TIMER_VOLKEY, 90, nullptr); }   // armed once: repeats of a held key don't push it back
        }
        return;
    }
    if (vk >= VK_MEDIA_NEXT_TRACK && vk <= VK_MEDIA_PLAY_PAUSE && g_popMedia) {
        g_mediaCmdTick = GetTickCount(); MediaStart(); MediaRefresh();
        if (MSess* c = MediaCur()) {   // show it right now: play/pause is flipped here ahead of the player, whose real state follows a moment later
            if (vk == VK_MEDIA_PLAY_PAUSE && (c->status == 4 || c->status == 5)) {
                c->pos = MediaPos(*c); c->status = c->status == 4 ? 5 : 4;
                FILETIME ft; GetSystemTimeAsFileTime(&ft); c->updated = ((INT64)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
            }
            g_popVolT0 = 0; PopShow(POP_MEDIA);
        } else SetTimer(g_hwnd, TIMER_POPKEY, 220, nullptr);   // nothing known yet (first press): wait for the player to be read
        return;
    }
    int k = vk == VK_CAPITAL ? 0 : vk == VK_NUMLOCK ? 1 : vk == VK_SCROLL ? 2 : vk == VK_INSERT ? 3 : -1;
    if (k < 0 || !g_popLock || !(g_lkKeys & (1 << k))) return;
    g_lockPending = k; SetTimer(g_hwnd, TIMER_LOCKKEY, 40, nullptr);
}
static void FlyoutLockNow() {
    int k = g_lockPending; g_lockPending = -1;
    if (k < 0) return;
    bool on;
    if (k == 3) on = g_insertOn = !g_insertOn;   // Insert has no light: Knob keeps count
    else {
        static const int vks[3] = {VK_CAPITAL, VK_NUMLOCK, VK_SCROLL};
        on = (GetKeyState(vks[k]) & 1) != 0;
        if (g_lockKnown[k] && on == g_lockLast[k]) on = !on;   // the state hadn't reached this app yet: every press flips it
    }
    g_lockKnown[k] = true; g_lockLast[k] = on;
    PopLockKey(k, on);
}

// ---------------------------------------------------------------- settings window
enum { SP_GENERAL, SP_SOUND, SP_DISPLAY, SP_FLYOUTS, SP_APPEAR, SP_ABOUT, SP_COUNT };
static const wchar_t* SP_NAMES[SP_COUNT] = {L"General", L"Sound", L"Display", L"Flyouts", L"Appearance", L"About"};
enum SKind { SK_NAV, SK_SWITCH, SK_LINK, SK_BUTTON, SK_STYLE, SK_SWATCH, SK_HK, SK_STEP, SK_PAPPLY, SK_PUPDATE, SK_PRENAME, SK_PDELETE, SK_PNEW, SK_DELAY, SK_RESETHK, SK_ACCMODE, SK_COLOR, SK_THEME, SK_DDBTN, SK_DDOPT, SK_HKDEL, SK_HKADD, SK_RTSRC, SK_RTDST, SK_RTDELAY, SK_PICSL, SK_STEPSL, SK_ARR, SK_ARRVIEW, SK_CHIP, SK_MS, SK_FLYCHIP };
static int g_sddOpen = -1;
static float g_sddScroll = 0, g_sddMax = 0;   // an open list taller than the window scrolls on its own
static RectF g_sddRect;
static float g_segPos[5] = {-1, -1, -1, -1, -1};   // animated pill position: theme, style, accent, arrangement view, flyout style
static float SegPos(int which, int target) {   // eases towards the selected option; keeps repainting until it gets there
    float& p = g_segPos[which];
    if (p < 0) p = (float)target;
    if (fabsf(p - target) > 0.01f) { p += (target - p) * 0.35f; if (g_set) SetTimer(g_set, 77, 15, nullptr); }
    else p = (float)target;
    return p;
}   // open Settings dropdown: 1 call device, 2 during calls
struct SItem { int kind; int id; RectF r; };

static HWND g_edit;
static WNDPROC g_editProc;
static HFONT g_editFont;
static HBRUSH g_editBrush;
static int g_setPage = SP_GENERAL, g_editProfile = -1, g_sDragDelay = -1, g_sDragColor = 0;   // 1 hue, 2 intensity
static int g_sDragStep = 0;   // the size or brightness slider being dragged (its card id)
static bool g_sDragPic = false;   // the picture brightness slider being dragged
static int g_setW = 0, g_setH = 0;
static float g_setScroll = 0, g_setContentH = 0;
static std::vector<SItem> g_sItems;
static int g_sHover = -1;
static Theme g_setTheme;
static RectF g_editRect;
static const float NAVW = 220;
// routing board (Settings › Sound): sounds on the left, speakers on the right, a line = "plays there"
struct RtLine { int src, dst; PointF p[4]; };
static std::vector<RtLine> g_rtLines;
static std::map<int, RectF> g_rtSrc, g_rtDst;   // src: RT_EVERY, an app index, or RT_MIC0 - mic index; dst: output index
static const int RT_NONE = -1000, RT_EVERY = -1, RT_MIC0 = -100;
static int g_rtDrag = RT_NONE, g_rtSel = RT_NONE, g_rtHoverLine = -1;
static int g_rtDragDst = -1, g_rtSelDst = -1;   // dragging from / selected speaker
static std::vector<std::wstring> RtRoutes(int src) {   // the speakers a sound was sent to (lines on the board)
    std::vector<std::wstring> r;
    if (src == RT_EVERY) { for (int i = 0; i < (int)g_out.size(); i++) if (OutSelected(i)) r.push_back(g_out[i].id); }
    else if (src <= RT_MIC0) { int k = RT_MIC0 - src; if (k < (int)g_in.size()) { auto it = g_micRoutes.find(g_in[k].id); if (it != g_micRoutes.end()) r = it->second; } }
    else if (src >= 0 && src < (int)g_apps.size()) { const AppGroup& a = g_apps[src]; if (!a.outId.empty() || g_appExtra.count(a.key)) r = AppRoutes(a); }   // an app with no line of its own plays with Everything else
    return r;
}
static bool RtLineRemovable(const RtLine& l) {   // Everything else always keeps one speaker
    if (l.src != RT_EVERY) return true;
    int n = 0; for (int i = 0; i < (int)g_out.size(); i++) if (OutSelected(i)) n++;
    return n > 1;
}
static void RtConnect(int src, int dst) {   // a line from a sound to a speaker: it plays there too
    if (dst < 0 || dst >= (int)g_out.size()) return;
    const std::wstring& id = g_out[dst].id;
    if (src == RT_EVERY) { if (!OutSelected(dst)) ToggleOutput(dst); }
    else if (src <= RT_MIC0) {
        int k = RT_MIC0 - src; if (k >= (int)g_in.size()) return;
        auto& v = g_micRoutes[g_in[k].id];
        if (std::find(v.begin(), v.end(), id) == v.end()) { v.push_back(id); RestartMicRouters(); }
    } else if (src >= 0 && src < (int)g_apps.size()) {
        AppGroup& a = g_apps[src];
        if (a.outId.empty() && !g_appExtra.count(a.key) && g_out[dst].isDefault) { if (AppOutputSet(a, id)) a.outId = id; }   // pin it to the speaker it's already on
        else AppRouteAdd(a, id);
    }
}
static void RtDisconnect(const RtLine& l) {   // clicked a line: that sound stops playing there
    if (!RtLineRemovable(l) || l.dst < 0 || l.dst >= (int)g_out.size()) return;
    const std::wstring id = g_out[l.dst].id;
    if (l.src == RT_EVERY) ToggleOutput(l.dst);
    else if (l.src <= RT_MIC0) {
        int k = RT_MIC0 - l.src; if (k >= (int)g_in.size()) return;
        auto it = g_micRoutes.find(g_in[k].id);
        if (it != g_micRoutes.end()) { it->second.erase(std::remove(it->second.begin(), it->second.end(), id), it->second.end()); if (it->second.empty()) g_micRoutes.erase(it); RestartMicRouters(); }
    } else if (l.src >= 0 && l.src < (int)g_apps.size()) AppRouteRemove(g_apps[l.src], id);
}
static PointF g_rtMouse;
static int g_editDelay = -1;    // speaker whose delay is being typed
static int g_editMs = -1;       // Settings › Flyouts: which time is being typed (0 stay, 1 animation, 2 lock keys stay)
static std::vector<int> g_hkAddMap;   // "Add a shortcut" list row -> action
static PointF Bez(const RtLine& l, float t) { float u = 1 - t; return PointF(u*u*u*l.p[0].X + 3*u*u*t*l.p[1].X + 3*u*t*t*l.p[2].X + t*t*t*l.p[3].X,
                                                                        u*u*u*l.p[0].Y + 3*u*u*t*l.p[1].Y + 3*u*t*t*l.p[2].Y + t*t*t*l.p[3].Y); }
static int RtLineAt(float x, float y) {   // the line under the mouse, if any
    for (int i = (int)g_rtLines.size() - 1; i >= 0; i--)
        for (int k = 0; k <= 24; k++) { PointF q = Bez(g_rtLines[i], k / 24.f); if ((q.X - x) * (q.X - x) + (q.Y - y) * (q.Y - y) < S(6) * S(6)) return i; }
    return -1;
}

// The title bar is painted by Windows, so it is faded by hand: its colour follows the same curve as the window body.
static COLORREF g_capCur = 0xFFFFFFFF, g_capFrom = 0, g_capTo = 0;   // 0xFFFFFFFF: not set yet
static bool g_capAnim = false, g_capDarkDone = true; static BOOL g_capDark = FALSE;
static COLORREF LerpRGB(COLORREF a, COLORREF b, float t) {
    auto ch = [&](int sh) { int x = (a >> sh) & 255, y = (b >> sh) & 255; return (int)(x + (y - x) * t + .5f); };
    return RGB(ch(0), ch(8), ch(16));
}
static void SetCaption(COLORREF c) {
    DwmSetWindowAttribute(g_set, 35 /*DWMWA_CAPTION_COLOR*/, &c, sizeof(c));
    DwmSetWindowAttribute(g_set, 34 /*DWMWA_BORDER_COLOR*/, &c, sizeof(c));
    g_capCur = c;
}
static void CaptionStep(float t) {   // after each Settings frame: t is the fade's eased progress, 1 when finished
    if (!g_capAnim || !g_set) return;
    if (t >= .5f && !g_capDarkDone) { DwmSetWindowAttribute(g_set, 20, &g_capDark, sizeof(g_capDark)); g_capDarkDone = true; }   // caption buttons and text flip halfway
    if (t >= 1) { SetCaption(g_capTo); g_capAnim = false; } else SetCaption(LerpRGB(g_capFrom, g_capTo, t));
}
static void ApplySettingsStyle() {
    if (!g_set) return;
    BOOL dark = g_setTheme.dark;
    int backdrop = 1;   // Settings always uses the solid look (no acrylic); Glass is for the panel only
    DwmSetWindowAttribute(g_set, 38, &backdrop, sizeof(backdrop));
    MARGINS m = {0, 0, 0, 0};
    DwmExtendFrameIntoClientArea(g_set, &m);
    // solid: paint the title bar the same colour as the window body
    COLORREF cap = g_setTheme.dark ? RGB(32, 32, 32) : RGB(243, 243, 243);
    if (g_fadeSet.on && g_capCur != 0xFFFFFFFF && cap != g_capCur) {   // theme change with the body fading: fade the title bar with it
        g_capFrom = g_capCur; g_capTo = cap; g_capDark = dark; g_capDarkDone = false; g_capAnim = true;
    } else { g_capAnim = false; DwmSetWindowAttribute(g_set, 20, &dark, sizeof(dark)); SetCaption(cap); }
    InvalidateRect(g_set, nullptr, FALSE);
}
static void BuildSettingsTheme() {
    Theme keep = T;
    T.glass = false;
    LoadTheme();
    g_setTheme = T;
    T = keep;
}

static bool HandleCaptureKey(UINT vk) {   // shared by the flyout and the settings window
    if (g_capture < 0 || g_capture >= (int)g_sc.size()) { g_capture = -1; return false; }
    if (vk == VK_CONTROL || vk == VK_MENU || vk == VK_SHIFT || vk == VK_LWIN || vk == VK_RWIN) return true;
    UINT mods = (GetKeyState(VK_CONTROL) < 0 ? MOD_CONTROL : 0) | (GetKeyState(VK_MENU) < 0 ? MOD_ALT : 0) |
                (GetKeyState(VK_SHIFT) < 0 ? MOD_SHIFT : 0) | ((GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) ? MOD_WIN : 0);
    if (vk == VK_ESCAPE && !mods) g_capture = -1;
    else if ((vk == VK_BACK || vk == VK_DELETE) && !mods) { g_sc[g_capture].k.mods = 0; g_sc[g_capture].k.vk = 0; g_capture = -1; }
    else if (mods || (vk >= VK_F13 && vk <= VK_F24)) { g_sc[g_capture].k.mods = mods; g_sc[g_capture].k.vk = vk; g_capture = -1; }
    else return true;   // a lone key would steal normal typing: wait for a combination
    RegisterHotkeys(); SaveSettings();
    return true;
}

static void CommitRename(bool keep) {
    if (!g_edit) return;
    if (g_editMs >= 0) {   // a time in milliseconds
        if (keep) {
            wchar_t b[16]; GetWindowTextW(g_edit, b, 16);
            int v = _wtoi(b);
            if (g_editMs == 0) g_fStayMs = std::max(0, std::min(60000, v)); else if (g_editMs == 2) g_lkStayMs = std::max(100, std::min(60000, v)); else if (g_editMs == 3) g_fXfMs = std::max(0, std::min(2000, v)); else g_fAnimMs = std::max(0, std::min(2000, v));
            SaveSettings();
        }
        HWND e = g_edit; g_edit = nullptr; g_editMs = -1; DestroyWindow(e);
        if (g_set) InvalidateRect(g_set, nullptr, FALSE);
        return;
    }
    if (g_editDelay >= 0) {   // typed sync delay
        if (keep && g_editDelay < (int)g_out.size()) {
            wchar_t b[16]; GetWindowTextW(g_edit, b, 16);
            int v = std::max(0, std::min(2000, (int)lround(_wtoi(b) / 5.0) * 5));
            g_delay[g_out[g_editDelay].id] = v + MinDelay(); SaveSettings(); RestartRouter();
        }
        HWND e = g_edit; g_edit = nullptr; g_editDelay = -1; DestroyWindow(e);
        if (g_set) InvalidateRect(g_set, nullptr, FALSE);
        if (g_visible) InvalidateRect(g_hwnd, nullptr, FALSE);
        return;
    }
    if (keep && g_editProfile >= 0 && g_editProfile < (int)g_prof.size()) {
        wchar_t b[128]; GetWindowTextW(g_edit, b, 128);
        std::wstring t = b;
        while (!t.empty() && iswspace(t.back())) t.pop_back();
        while (!t.empty() && iswspace(t.front())) t.erase(t.begin());
        for (auto& c : t) if (c == L'|' || c == L';' || c == L'=') c = L' ';
        if (!t.empty()) g_prof[g_editProfile].name = t;
        SaveSettings();
    }
    HWND e = g_edit; g_edit = nullptr; g_editProfile = -1;
    DestroyWindow(e);
    if (g_set) InvalidateRect(g_set, nullptr, FALSE);
    if (g_visible) InvalidateRect(g_hwnd, nullptr, FALSE);
}
static LRESULT CALLBACK EditSubclass(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_KEYDOWN && wp == VK_RETURN) { CommitRename(true); return 0; }
    if (msg == WM_KEYDOWN && wp == VK_ESCAPE) { CommitRename(false); return 0; }
    if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE)) return 0;
    if (msg == WM_KILLFOCUS) { LRESULT r = CallWindowProcW(g_editProc, h, msg, wp, lp); PostMessageW(g_set, WM_COMMAND, MAKEWPARAM(1, EN_KILLFOCUS), (LPARAM)h); return r; }
    return CallWindowProcW(g_editProc, h, msg, wp, lp);
}
static void StartRename(int p) {
    CommitRename(true);
    if (!g_set || p < 0 || p >= (int)g_prof.size()) return;
    g_editProfile = p;
    if (g_editFont) DeleteObject(g_editFont);
    g_editFont = CreateFontW(-(int)S(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    g_edit = CreateWindowExW(0, L"EDIT", g_prof[p].name.c_str(), WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 10, 10, g_set, (HMENU)1, g_inst, nullptr);
    SendMessageW(g_edit, WM_SETFONT, (WPARAM)g_editFont, TRUE);
    SendMessageW(g_edit, EM_LIMITTEXT, 40, 0);
    g_editProc = (WNDPROC)SetWindowLongPtrW(g_edit, GWLP_WNDPROC, (LONG_PTR)EditSubclass);
    SendMessageW(g_edit, EM_SETSEL, 0, -1);
    g_editRect = RectF();
    InvalidateRect(g_set, nullptr, FALSE);
    SetFocus(g_edit);
}

static void StartDelayEdit(int i) {
    CommitRename(true);
    if (!g_set || i < 0 || i >= (int)g_out.size()) return;
    g_editDelay = i;
    if (g_editFont) DeleteObject(g_editFont);
    g_editFont = CreateFontW(-(int)S(13), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    g_edit = CreateWindowExW(0, L"EDIT", std::to_wstring(ShownDelay(g_out[i].id)).c_str(), WS_CHILD | WS_VISIBLE | ES_CENTER | ES_NUMBER, 0, 0, 10, 10, g_set, (HMENU)1, g_inst, nullptr);
    SendMessageW(g_edit, WM_SETFONT, (WPARAM)g_editFont, TRUE);
    SendMessageW(g_edit, EM_LIMITTEXT, 3, 0);
    g_editProc = (WNDPROC)SetWindowLongPtrW(g_edit, GWLP_WNDPROC, (LONG_PTR)EditSubclass);
    SendMessageW(g_edit, EM_SETSEL, 0, -1);
    g_editRect = RectF();
    InvalidateRect(g_set, nullptr, FALSE);
    SetFocus(g_edit);
}
static void StartMsEdit(int id) {
    CommitRename(true);
    if (!g_set) return;
    g_editMs = id;
    if (g_editFont) DeleteObject(g_editFont);
    g_editFont = CreateFontW(-(int)S(13), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    g_edit = CreateWindowExW(0, L"EDIT", std::to_wstring(id == 0 ? g_fStayMs : id == 2 ? g_lkStayMs : id == 3 ? g_fXfMs : g_fAnimMs).c_str(), WS_CHILD | WS_VISIBLE | ES_NUMBER | ES_AUTOHSCROLL, 0, 0, 10, 10, g_set, (HMENU)1, g_inst, nullptr);
    SendMessageW(g_edit, WM_SETFONT, (WPARAM)g_editFont, TRUE);
    SendMessageW(g_edit, EM_LIMITTEXT, 5, 0);
    g_editProc = (WNDPROC)SetWindowLongPtrW(g_edit, GWLP_WNDPROC, (LONG_PTR)EditSubclass);
    SendMessageW(g_edit, EM_SETSEL, 0, -1);
    g_editRect = RectF();
    InvalidateRect(g_set, nullptr, FALSE);
    SetFocus(g_edit);
}
static void SetPageScroll(float v) {
    float view = g_setH - S(80);
    g_setScroll = std::max(0.f, std::min(v, std::max(0.f, g_setContentH - view)));
}

// lines of wrapped text (the design wraps descriptions and notes; GDI+ can't set line height, so lines are drawn one by one)
static std::vector<std::wstring> WrapLines(Graphics& g, const std::wstring& s, Font* f, float w) {
    std::vector<std::wstring> out; std::wstring line, word;
    auto width = [&](const std::wstring& t) { RectF r; g.MeasureString(t.c_str(), -1, f, PointF(0, 0), &r); return r.Width - S(2); };
    size_t i = 0;
    while (i <= s.size()) {
        if (i == s.size() || s[i] == L' ' || s[i] == L'\n') {
            std::wstring cand = line.empty() ? word : line + L" " + word;
            if (!line.empty() && width(cand) > w) { out.push_back(line); line = word; } else line = cand;
            if (i < s.size() && s[i] == L'\n') { out.push_back(line); line.clear(); }
            word.clear();
        } else word += s[i];
        i++;
    }
    if (!line.empty()) out.push_back(line);
    return out;
}
static void DrawLinesAt(Graphics& g, const std::vector<std::wstring>& ls, Font* f, Color c, float x, float y, float lh) {
    for (size_t i = 0; i < ls.size(); i++) Text(g, ls[i].c_str(), f, c, RectF(x - S(1), y + i * lh, S(2000), lh));
}

static void PaintSettings(HDC hdc) {
    if (g_setW <= 0 || g_setH <= 0) return;
    void* bits = nullptr;
    HBITMAP dib = CanvasFor(g_cvSet, hdc, g_setW, g_setH, &bits);
    if (!dib) return;
    std::swap(T, g_setTheme);
    HDC mdc = CreateCompatibleDC(hdc);
    HGDIOBJ old = SelectObject(mdc, dib);
    RectF editRect;
    g_sItems.clear();
    {
        Bitmap canvas(g_setW, g_setH, g_setW * 4, PixelFormat32bppPARGB, (BYTE*)bits);
        Graphics g(&canvas);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        Color winBg = T.dark ? Color(255, 32, 32, 32) : Color(255, 243, 243, 243);
        g.Clear(winBg);
        // the design's type: page title 24 semibold, card title 14, description 12, section 13 semibold
        Font fTitle(g_famSemi, S(24), FontStyleRegular, UnitPixel), fBody(g_famText, S(14), FontStyleRegular, UnitPixel), fBody13(g_famText, S(13), FontStyleRegular, UnitPixel);
        Font fBody600(g_famSemi, S(14), FontStyleRegular, UnitPixel), fDesc(g_famText, S(12), FontStyleRegular, UnitPixel), fDesc600(g_famSemi, S(12), FontStyleRegular, UnitPixel);
        Font fH4(g_famSemi, S(13), FontStyleRegular, UnitPixel), fNav600(g_famSemi, S(13), FontStyleRegular, UnitPixel), fSmall115(g_famText, S(11.5f), FontStyleRegular, UnitPixel);
        Font fRt(g_famText, S(12.5f), FontStyleRegular, UnitPixel), fRhd(g_famSemi, S(11), FontStyleRegular, UnitPixel), fNew(g_famSemi, S(9), FontStyleBold, UnitPixel);
        Font fBold14(g_famSemi, S(14), FontStyleBold, UnitPixel), fNum11(g_famSemi, S(11), FontStyleRegular, UnitPixel), fPill(g_famSemi, S(11.5f), FontStyleRegular, UnitPixel);
        Color card = T.dark ? Color(255, 43, 43, 43) : Color(255, 251, 251, 251);
        Color cardHover = T.dark ? Color(255, 47, 47, 47) : Color(255, 255, 255, 255);
        auto add = [&](int k, int id, RectF r) { g_sItems.push_back({k, id, r}); return (int)g_sItems.size() - 1; };
        auto isHover = [&](int k, int id) { return g_sHover >= 0 && g_sHover < (int)g_sItems.size() && g_sItems[g_sHover].kind == k && g_sItems[g_sHover].id == id; };
        auto tw = [&](const wchar_t* s, Font* f) { RectF r; g.MeasureString(s, -1, f, PointF(0, 0), &r); return r.Width - S(2); };

        // ---- navigation (200 wide): Knob, then the five pages
        Icon(g, "mixer", S(16), T.t1, S(28), S(27));
        Text(g, L"Knob", &fBody600, T.t1, RectF(S(47), S(17), S(140), S(20)));
        for (int i = 0; i < SP_COUNT; i++) {
            RectF r(S(8), S(51) + i * S(38), S(NAVW) - S(16), S(36));
            add(SK_NAV, i, r);
            bool sel = g_setPage == i;
            if (sel) { FillRound(g, T.subtle2, r, S(6)); FillRound(g, T.accent, RectF(r.X, r.Y + S(10), S(3), S(16)), S(1.5f)); }
            else if (isHover(SK_NAV, i)) FillRound(g, T.subtle, r, S(6));
            static const char* navIcons[SP_COUNT] = {"gear", "speaker", "monitor", "mFlyout", "palette", "info"};
            Icon(g, navIcons[i], S(16), T.t1, r.X + S(20), r.Y + r.Height / 2);
            Text(g, SP_NAMES[i], sel ? &fNav600 : &fBody13, T.t1, RectF(r.X + S(39), r.Y, r.Width - S(44), r.Height));
        }

        // ---- page: 12 px in, 436 px cards, margins that collapse like the design's
        float x0 = S(NAVW) + S(12), cw = g_setW - x0 - S(32);
        g.SetClip(RectF(S(NAVW), 0, g_setW - S(NAVW), (float)g_setH));
        float y = S(12) - g_setScroll, mb = 0;
        auto top = [&](float mt) { y = y - mb + std::max(mb, mt); };
        auto after = [&](float h, float m) { y += h + m; mb = m; };
        top(S(6)); Text(g, SP_NAMES[g_setPage], &fTitle, T.t1, RectF(x0 + S(3), y - S(2), cw, S(33))); after(S(29), S(18));
        auto h4 = [&](const wchar_t* t) { top(S(18)); Text(g, t, &fH4, T.t1, RectF(x0 + S(3), y - S(1), cw, S(18))); after(S(16), S(8)); };
        auto snote = [&](const wchar_t* t, float mBottom = 14) {   // help text: 12 px, line height 18
            top(0); auto ls = WrapLines(g, t, &fDesc, cw - S(8)); DrawLinesAt(g, ls, &fDesc, T.t3, x0 + S(4), y + S(1.5f), S(18)); after(ls.size() * S(18), S(mBottom));
        };
        // title + description block; returns its height; draws when d is true
        auto newTag = [&](int bit) { return bit >= 0 && !(g_newSeen & (1 << bit)); };
        auto stBlock = [&](float x, float yy, float w, const wchar_t* t, const wchar_t* d, int newBit, bool draw, Color dc = Color(0, 0, 0, 0)) {
            std::wstring tt = t; bool nw = newTag(newBit);
            auto tl = WrapLines(g, nw ? tt + L" NEWWW" : tt, &fBody, w);   // leave room for the tag
            if (nw && !tl.empty()) { std::wstring& last = tl.back(); size_t p = last.rfind(L" NEWWW"); if (p != std::wstring::npos) last = last.substr(0, p); else if (last == L"NEWWW") tl.pop_back(); }
            std::vector<std::wstring> dl; if (d && *d) dl = WrapLines(g, d, &fDesc, w);
            float h = tl.size() * S(17) + (dl.empty() ? 0 : S(2) + dl.size() * S(15));
            if (draw) {
                DrawLinesAt(g, tl, &fBody, T.t1, x, yy, S(17));
                if (nw && !tl.empty()) {   // small "NEW" after the title, in the accent
                    float lx = x + tw(tl.back().c_str(), &fBody) + S(6), ly = yy + (tl.size() - 1) * S(17) + S(8.5f) + S(0.5f);
                    SpacedText(g, L"NEW", &fNew, T.accent, lx, ly, S(0.55f));
                }
                if (!dl.empty()) DrawLinesAt(g, dl, &fDesc, dc.GetA() ? dc : T.t3, x, yy + tl.size() * S(17) + S(2), S(15));
            }
            return h;
        };
        // a card: 18 px in, at least 52 tall, the text block beside whatever sits on the right (rightW)
        auto cardStart = [&](const wchar_t* t, const wchar_t* d, float rightW, int newBit, RectF& r, float minH = 52, Color dc = Color(0, 0, 0, 0)) {
            top(0);
            float stw = cw - S(36) - (rightW > 0 ? rightW + S(10) : 0);
            float h = stBlock(0, 0, stw, t, d, newBit, false);
            r = RectF(x0, y, cw, std::max(S(minH), h + S(20)));
            return [&, t, d, stw, h, newBit, dc](RectF rr, Color bg) { FillRound(g, bg, rr, S(6)); stBlock(rr.X + S(18), rr.Y + (rr.Height - h) / 2, stw, t, d, newBit, true, dc); };
        };
        auto cardEnd = [&](const RectF& r) { after(r.Height, S(4)); };
        auto sbtnW = [&](const wchar_t* t, bool acc = false) { return std::max(S(72), S(32) + tw(t, acc ? &fDesc600 : &fDesc)); };
        auto sbtn = [&](int kind, int id, RectF r, const wchar_t* t, bool accent = false, bool enabled = true) {
            if (enabled) add(kind, id, r);
            bool hv = enabled && isHover(kind, id);
            Color bg = accent && enabled ? (hv ? WithAlpha(T.accent, 225) : T.accent) : (hv ? T.subtle3 : T.subtle2);
            FillRound(g, bg, r, S(5));
            Text(g, t, accent && enabled ? &fDesc600 : &fDesc, accent && enabled ? T.onAccent : (enabled ? T.t1 : T.t3), r, StringAlignmentCenter);
        };
        auto sib = [&](int kind, int id, RectF r, const char* icon) {
            add(kind, id, r);
            if (isHover(kind, id)) FillRound(g, T.subtle2, r, S(5));
            Icon(g, icon, S(15), T.t1, r.X + r.Width / 2, r.Y + r.Height / 2);
        };
        // dropdowns styled like the rest of Knob; the open list is drawn last so it sits on top
        RectF ddPopBtn; std::vector<std::wstring> ddPopOpts; int ddPopCur = -1, ddPopId = -1;
        auto ddButton = [&](int id, RectF b, const std::wstring& label, const std::vector<std::wstring>& opts, int cur) {
            add(SK_DDBTN, id, b);
            bool open = g_sddOpen == id;
            FillRound(g, open || isHover(SK_DDBTN, id) ? T.subtle3 : T.subtle2, b, S(6));
            PillText(g, label.c_str(), &fDesc, T.t1, RectF(b.X + S(12), b.Y, b.Width - S(40), b.Height));
            Icon(g, "chevron", S(14), T.t1, b.X + b.Width - S(12) - S(7), b.Y + b.Height / 2, open ? 180.f : 0.f);
            if (open) { ddPopBtn = b; ddPopOpts = opts; ddPopCur = cur; ddPopId = id; }
        };
        auto ddCard = [&](int id, const wchar_t* t, const wchar_t* d, const std::vector<std::wstring>& opts, int cur, int newBit) {
            if (id == 43) {   // the clock colour: the colours themselves
                float tot = CK_N * S(26) + (CK_N - 1) * S(10);
                RectF r; auto draw = cardStart(t, d, tot, newBit, r); draw(r, card);
                for (int n = 0; n < CK_N; n++) {
                    int v = CK_ORDER[n];
                    RectF c(r.X + r.Width - S(18) - tot + n * S(36), r.Y + r.Height / 2 - S(13), S(26), S(26));
                    add(SK_DDOPT, id * 100 + v, RectF(c.X - S(5), r.Y, S(36), r.Height));   // no dead gap between swatches, so the name doesn't flicker back
                    SolidBrush sb(CkSwatch(v, cur == 8)); g.FillEllipse(&sb, c.X, c.Y, c.Width, c.Height);
                    if (v == 8 && cur != 8) { Pen pp(T.t2, S(1.6f)); g.DrawLine(&pp, c.X + S(8), c.Y + S(13), c.X + S(18), c.Y + S(13)); g.DrawLine(&pp, c.X + S(13), c.Y + S(8), c.X + S(13), c.Y + S(18)); }
                    if (cur == v) { Pen rp(T.t1, S(2.f)); g.DrawEllipse(&rp, c.X - S(3), c.Y - S(3), c.Width + S(6), c.Height + S(6)); }
                    else if (isHover(SK_DDOPT, id * 100 + v)) { Pen rp(T.t3, S(1.5f)); g.DrawEllipse(&rp, c.X - S(3), c.Y - S(3), c.Width + S(6), c.Height + S(6)); }
                }
                int shown = cur; for (int n = 0; n < CK_N; n++) if (isHover(SK_DDOPT, id * 100 + CK_ORDER[n])) shown = CK_ORDER[n];   // its name, so it's clear which one is the Windows accent
                Text(g, CkName(shown), &fDesc, T.t2, RectF(r.X + r.Width - S(18) - tot - S(170), r.Y, S(160), r.Height), StringAlignmentFar);
                cardEnd(r); return;
            }
            if (id == 41 || id == 42) {   // size, brightness: a free slider, a dot at each of the three presets
                float swd = std::min(S(200), cw * 0.42f);
                RectF r; auto draw = cardStart(t, d, swd + S(20), newBit, r, 54); draw(r, card);
                RectF sl(r.X + r.Width - S(34) - swd, r.Y + S(8), swd, S(24));
                add(SK_STEPSL, id, RectF(sl.X - S(14), sl.Y - S(4), sl.Width + S(28), S(40)));
                DrawSlider(g, sl, cur / 100.f, false, g_sDragStep == id ? 2 : (isHover(SK_STEPSL, id) ? 1 : 0), true);
                for (int q = 0; q <= 100; q += 50) { SolidBrush db(T.t3); g.FillEllipse(&db, sl.X + sl.Width * q / 100.f - S(2), sl.Y + sl.Height + S(4), S(4), S(4)); }
                cardEnd(r); return;
            }
            bool seg = id != 1 && id != 6 && id != 17 && id != 18 && id != 19 && opts.size() >= 2 && opts.size() <= 3;   // two or three choices sit side by side
            float segW2 = 0;
            if (seg) { segW2 = S(6) + S(2) * (opts.size() - 1); for (auto& o : opts) segW2 += std::max(S(64), S(20) + tw(o.c_str(), &fDesc600)); if (segW2 > S(400)) seg = false; }
            float bw = S(210); { float mw = 0; for (auto& o : opts) mw = std::max(mw, tw(o.c_str(), &fDesc)); bw = std::min(S(210), std::max(S(110), mw + S(50))); bw = std::min(bw, std::max(S(110), cw * 0.5f)); }   // as wide as its longest choice, so the label keeps its room
            RectF r; auto draw = cardStart(t, d, seg ? segW2 : bw, newBit, r); draw(r, card);
            if (seg) {
                RectF box(r.X + r.Width - S(18) - segW2, r.Y + r.Height / 2 - S(16), segW2, S(32));
                FillRound(g, T.subtle, box, S(8));
                float bx = box.X + S(3);
                for (size_t i = 0; i < opts.size(); i++) {
                    float w = std::max(S(64), S(20) + tw(opts[i].c_str(), &fDesc600));
                    RectF b(bx, box.Y + S(3), w, S(26)); bx += w + S(2);
                    add(SK_DDOPT, id * 100 + (int)i, b);
                    bool on = cur == (int)i;
                    if (on) FillRound(g, T.dark ? T.subtle3 : Color(255, 255, 255, 255), b, S(6));
                    else if (isHover(SK_DDOPT, id * 100 + (int)i)) FillRound(g, T.subtle, b, S(6));
                    Text(g, opts[i].c_str(), on ? &fDesc600 : &fDesc, on ? T.t1 : T.t2, b, StringAlignmentCenter);
                }
                cardEnd(r); return;
            }
            RectF b(r.X + r.Width - S(18) - bw, r.Y + r.Height / 2 - S(16), bw, S(32));
            ddButton(id, b, cur >= 0 && cur < (int)opts.size() ? opts[cur] : L"", opts, cur);
            cardEnd(r);
        };
        auto switchRight = [&](RectF r, bool on) {
            DrawSwitch(g, r.X + r.Width - S(18) - S(40), r.Y + r.Height / 2, on);
            Text(g, on ? L"On" : L"Off", &fBody13, T.t1, RectF(r.X + r.Width - S(18) - S(40) - S(16) - S(60), r.Y, S(60), r.Height), StringAlignmentFar);
        };
        auto switchCard = [&](int id, const wchar_t* t, const wchar_t* d, bool on, int newBit = -1) {
            RectF r; auto draw = cardStart(t, d, S(19) + S(16) + S(40), newBit, r);
            add(SK_SWITCH, id, r);
            draw(r, isHover(SK_SWITCH, id) ? cardHover : card);
            switchRight(r, on);
            cardEnd(r);
        };
        auto msCard = [&](int id, const wchar_t* t, const wchar_t* d, int v) {   // a time, typed in milliseconds
            RectF r; auto draw = cardStart(t, d, S(130), -1, r); draw(r, card);
            RectF b(r.X + r.Width - S(18) - S(130), r.Y + r.Height / 2 - S(16), S(130), S(32));
            bool ed = g_editMs == id;
            add(SK_MS, id, b);
            FillRound(g, ed || isHover(SK_MS, id) ? T.subtle3 : T.subtle2, b, S(6));
            if (ed) { Pen ep(T.accent, S(1.5f)); GraphicsPath gp; AddRound(gp, b, S(6)); g.DrawPath(&ep, &gp); editRect = RectF(b.X + S(12), b.Y + S(8), b.Width - S(50), S(17)); }
            else { wchar_t n[16]; swprintf(n, 16, L"%d", v); Text(g, n, &fBody13, T.t1, RectF(b.X + S(12), b.Y, b.Width - S(48), b.Height)); }
            Text(g, L"ms", &fBody13, T.t3, RectF(b.X + b.Width - S(36), b.Y, S(26), b.Height), StringAlignmentFar);
            cardEnd(r);
        };
        auto linkCard = [&](int id, const wchar_t* t, const wchar_t* d) {
            RectF r; auto draw = cardStart(t, d, S(14), -1, r);
            add(SK_LINK, id, r);
            draw(r, isHover(SK_LINK, id) ? cardHover : card);
            Icon(g, "open", S(14), T.t1, r.X + r.Width - S(18) - S(7), r.Y + r.Height / 2);
            cardEnd(r);
        };
        auto btnCard = [&](const wchar_t* t, const wchar_t* d, int kind, int id, const wchar_t* label, bool accent = false, bool enabled = true) {
            float bw = sbtnW(label, accent);
            RectF r; auto draw = cardStart(t, d, bw, -1, r); draw(r, card);
            sbtn(kind, id, RectF(r.X + r.Width - S(18) - bw, r.Y + r.Height / 2 - S(16), bw, S(32)), label, accent, enabled);
            cardEnd(r);
        };
        auto segc = [&](RectF r, int which, int kind, const std::vector<const wchar_t*>& labels, int cur) {   // segmented control, right of a card
            std::vector<float> ws; float total = S(6) + S(2) * (labels.size() - 1);
            for (auto* l : labels) { float w = std::max(S(64), S(20) + tw(l, &fDesc600)); ws.push_back(w); total += w; }
            RectF box(r.X + r.Width - S(18) - total, r.Y + r.Height / 2 - S(16), total, S(32));
            FillRound(g, T.subtle, box, S(8));
            std::vector<float> xs; float bx = box.X + S(3); for (float w : ws) { xs.push_back(bx); bx += w + S(2); }
            float p = SegPos(which, cur); int a = std::max(0, std::min((int)ws.size() - 1, (int)floorf(p))), b2 = std::min((int)ws.size() - 1, a + 1); float f = p - a;
            FillRound(g, T.dark ? T.subtle3 : Color(255, 255, 255, 255), RectF(xs[a] + (xs[b2] - xs[a]) * f, box.Y + S(3), ws[a] + (ws[b2] - ws[a]) * f, S(26)), S(6));
            for (size_t i = 0; i < labels.size(); i++) {
                RectF b(xs[i], box.Y + S(3), ws[i], S(26));
                add(kind, (int)i, b);
                bool on = cur == (int)i;
                if (!on && isHover(kind, (int)i)) FillRound(g, T.subtle, b, S(6));
                Text(g, labels[i], on ? &fDesc600 : &fDesc, on ? T.t1 : T.t2, b, StringAlignmentCenter);
            }
            return box.Width;
        };
        auto segW = [&](const std::vector<const wchar_t*>& labels) { float t2 = S(6) + S(2) * (labels.size() - 1); for (auto* l : labels) t2 += std::max(S(64), S(20) + tw(l, &fDesc600)); return t2; };

        switch (g_setPage) {
        case SP_GENERAL: {
            switchCard(1, L"Keep awake", L"Stop the screen from turning off and the PC from sleeping", g_keepAwake);
            switchCard(2, L"Start with Windows", L"Open Knob in the tray when you sign in", StartupEnabled());
            ddCard(3, L"Open the panel on", L"Opens by the tray, or on whichever screen your mouse is on", {L"Main display", L"Screen with the mouse"}, g_openOn, 0);
            h4(L"Shortcuts");
            for (int i = 0; i < (int)g_sc.size(); i++) {   // a row per shortcut: action, which one (speaker / profile), keys, delete
                Shortcut& sc = g_sc[i];
                bool cap = g_capture == i, dupe = HkSameKeys(i), taken = sc.k.vk && !sc.k.ok && !cap && !dupe;
                const wchar_t* warn = dupe ? L"Same keys as another shortcut" : taken ? L"Another app already uses these keys" : L"";
                int pk = HkParamKind(sc.act);
                std::vector<std::wstring> popts; int pcur = -1;
                if (pk == 1) for (auto& o : g_out) { popts.push_back(OutLabel(o)); if (OutLabel(o) == sc.param || o.name == sc.param) pcur = (int)popts.size() - 1; }
                if (pk == 2) for (auto& p : g_prof) { popts.push_back(p.name); if (p.name == sc.param) pcur = (int)popts.size() - 1; }
                if (pk == 3) for (auto& o : HkInputOpts()) { popts.push_back(o.first); if (o.second == sc.param) pcur = (int)popts.size() - 1; }
                float pw = 0; std::wstring plabel = pcur >= 0 ? popts[pcur] : (sc.param.empty() ? L"Pick one" : pk == 3 ? HkInputLabel(sc.param) : sc.param);
                if (pk) pw = std::min(S(pk == 3 ? 180 : 120), S(10) + tw(plabel.c_str(), &fDesc) + S(30));
                float rightW = (pk ? pw + S(10) : 0) + S(150) + S(10) + S(32);
                RectF r; auto draw = cardStart(HK_NAMES[sc.act], warn, rightW, -1, r, 52, T.accent); draw(r, card);
                float bx = r.X + r.Width - S(18) - S(32);
                sib(SK_HKDEL, i, RectF(bx, r.Y + r.Height / 2 - S(16), S(32), S(32)), "trash");
                bx -= S(10) + S(150);
                RectF c(bx, r.Y + r.Height / 2 - S(16), S(150), S(32));
                add(SK_HK, i, c);
                FillRound(g, cap ? WithAlpha(T.accent, 64) : (isHover(SK_HK, i) ? T.subtle3 : T.subtle2), c, S(6));
                std::wstring kt = cap ? L"Press keys…" : sc.k.vk ? ComboName(sc.k) : L"Not set";
                Text(g, kt.c_str(), &fDesc, cap || sc.k.vk ? T.t1 : T.t3, c, StringAlignmentCenter);
                if (pk) { bx -= S(10) + pw; ddButton(1000 + i, RectF(bx, c.Y, pw, S(32)), plabel, popts, pcur); }
                cardEnd(r);
            }
            {   // + Add a shortcut: the actions without a row yet ("Switch to", "Switch input" and "Apply profile" can be added again)
                g_hkAddMap.clear();
                std::vector<std::wstring> opts;
                for (int a = 0; a < HK_COUNT; a++) {
                    bool have = false; for (auto& s2 : g_sc) if (s2.act == a) have = true;
                    if (have && !HkParamKind(a)) continue;
                    opts.push_back(HK_NAMES[a]); g_hkAddMap.push_back(a);
                }
                top(0);
                RectF b(x0, y, cw, S(36));
                add(SK_HKADD, 0, b);
                bool hv = isHover(SK_HKADD, 0) || g_sddOpen == 4;
                Pen dp(WithAlpha(T.t1, 56), S(1)); dp.SetDashStyle(DashStyleDash);
                GraphicsPath gp; AddRound(gp, RectF(b.X + S(0.5f), b.Y + S(0.5f), b.Width - S(1), b.Height - S(1)), S(6)); g.DrawPath(&dp, &gp);
                float lw = S(12) + S(6) + tw(L"Add a shortcut", &fSmall115), lx = b.X + (b.Width - lw) / 2;
                Icon(g, "plus", S(12), hv ? T.t1 : T.t3, lx + S(6), b.Y + b.Height / 2);
                Text(g, L"Add a shortcut", &fSmall115, hv ? T.t1 : T.t3, RectF(lx + S(18), b.Y, lw, b.Height));
                if (g_sddOpen == 4) { ddPopBtn = RectF(b.X + b.Width / 2 - S(130), b.Y, S(260), b.Height); ddPopOpts = opts; ddPopCur = -1; ddPopId = 4; }
                after(S(36), 0);
            }
            snote(L"Click the keys, then press new ones (Ctrl, Alt, Shift or Win plus a key). Esc cancels, Backspace clears.");
            h4(L"Windows settings");
            linkCard(1, L"Sound settings", L"");
            linkCard(2, L"Display settings", L"");
            h4(L"Knob");
            btnCard(L"Exit Knob", L"", SK_BUTTON, 1, L"Exit");
            break;
        }
        case SP_SOUND: {
            h4(L"Where sound plays");
            snote(L"Drag a sound to a speaker, or a speaker to a sound. Click a line to remove it; apps without one play with Everything else.");
            {   // Timing: one place for sync
                int n = SpeakersInUse();
                bool can = n > 1 && !g_calibrating, ns = NeedsSync();
                std::wstring d = g_calibrating ? (g_calStatus.empty() ? std::wstring(L"Measuring… other apps are muted until it's done") : g_calStatus)
                    : n < 2 ? L"When sound plays on two or more speakers, Auto sync lines them up"
                    : ns ? L"Not synced — a speaker hasn't been measured, so it may play early"
                    : L"In sync · the faster speakers wait for the slowest one";
                float b1 = sbtnW(L"Back to one speaker"), b2 = sbtnW(L"Auto sync", true);
                RectF r; auto draw = cardStart(L"Timing", d.c_str(), b1 + S(10) + b2, -1, r, 52, ns && !g_calibrating && n > 1 ? T.accent : Color(0, 0, 0, 0)); draw(r, card);
                sbtn(SK_BUTTON, 5, RectF(r.X + r.Width - S(18) - b2, r.Y + r.Height / 2 - S(16), b2, S(32)), g_calibrating ? L"Measuring…" : L"Auto sync", true, can);
                sbtn(SK_BUTTON, 7, RectF(r.X + r.Width - S(18) - b2 - S(10) - b1, r.Y + r.Height / 2 - S(16), b1, S(32)), L"Back to one speaker", false, can);
                after(r.Height, S(14));
            }
            {   // the board: sounds on the left (Everything else, apps, mics), speakers on the right; a line = "you sent it there"
                top(0);
                g_rtSrc.clear(); g_rtDst.clear(); g_rtLines.clear();
                const float gap = S(6), colGap = S(56);
                float lw = (cw - colGap) / 2, rw = lw, lx = x0, rx = x0 + lw + colGap;
                float by = y + S(4);
                SpacedText(g, L"SOUND", &fRhd, T.t3, lx + S(4), by + S(7), S(0.66f));
                SpacedText(g, L"SPEAKERS", &fRhd, T.t3, rx + S(4), by + S(7), S(0.66f));
                float ly = by + S(22), ry = ly;
                std::vector<int> srcs;   // RT_EVERY, apps (index), mics (RT_MIC0 - k)
                std::vector<std::pair<float, const wchar_t*>> heads;   // section titles in the left column
                std::vector<float> emptyAt;
                srcs.push_back(RT_EVERY); g_rtSrc[RT_EVERY] = RectF(lx, ly, lw, S(44)); ly += S(44) + gap;
                heads.push_back({ly + S(6), L"APPS"}); ly += S(24);
                int nApps = 0;
                for (int i = 0; i < (int)g_apps.size(); i++) if (!g_apps[i].system) { srcs.push_back(i); g_rtSrc[i] = RectF(lx, ly, lw, S(44)); ly += S(44) + gap; nApps++; }
                if (!nApps) { emptyAt.push_back(ly); ly += S(30); }
                if (!g_in.empty()) { heads.push_back({ly + S(6), L"INPUTS"}); ly += S(24); }
                for (int k = 0; k < (int)g_in.size(); k++) { int id = RT_MIC0 - k; srcs.push_back(id); g_rtSrc[id] = RectF(lx, ly, lw, S(44)); ly += S(44) + gap; }
                for (int i = 0; i < (int)g_out.size(); i++) { g_rtDst[i] = RectF(rx, ry, rw, S(48)); ry += S(48) + gap; }
                for (auto& hd : heads) SpacedText(g, hd.second, &fRhd, T.t3, lx + S(4), hd.first + S(7), S(0.66f));
                for (float ey : emptyAt) Text(g, L"Play something and it shows up here", &fDesc, T.t3, RectF(lx + S(4), ey + S(2), lw, S(18)));
                auto dotR = [&](int sidx) { RectF r = g_rtSrc[sidx]; return PointF(r.X + r.Width, r.Y + r.Height / 2); };
                auto dotL = [&](int i) { RectF r = g_rtDst[i]; return PointF(r.X + S(1), r.Y + r.Height / 2); };
                auto addLine = [&](PointF a, PointF b, int src, int dst) { float m = (b.X - a.X) * 0.5f;
                    RtLine l; l.src = src; l.dst = dst; l.p[0] = a; l.p[1] = PointF(a.X + m, a.Y); l.p[2] = PointF(b.X - m, b.Y); l.p[3] = b; g_rtLines.push_back(l); };
                for (int sidx : srcs)   // only lines you made: Everything else goes to the speakers picked in the Sound tab
                    for (auto& id : RtRoutes(sidx)) for (int i = 0; i < (int)g_out.size(); i++) if (g_out[i].id == id) addLine(dotR(sidx), dotL(i), sidx, i);
                int lit = g_rtDrag != RT_NONE ? g_rtDrag : g_rtSel;
                int litD = g_rtDragDst >= 0 ? g_rtDragDst : g_rtSelDst;
                for (int k = 0; k < (int)g_rtLines.size(); k++) {   // one kind of line; the chosen sound's (or speaker's) lines in the accent colour
                    auto& l = g_rtLines[k];
                    bool on = (lit != RT_NONE && l.src == lit) || (litD >= 0 && l.dst == litD), hov = k == g_rtHoverLine && RtLineRemovable(l);
                    Pen pen(hov ? Color(255, 232, 72, 72) : on ? T.accent : WithAlpha(T.t1, 128), hov || on ? S(2.4f) : S(1.6f));
                    pen.SetStartCap(LineCapRound); pen.SetEndCap(LineCapRound);
                    g.DrawBezier(&pen, l.p[0], l.p[1], l.p[2], l.p[3]);
                }
                if (g_rtDrag != RT_NONE && g_rtSrc.count(g_rtDrag)) {   // the line being dragged from a sound
                    PointF a = dotR(g_rtDrag), b = g_rtMouse; float m = (b.X - a.X) * 0.5f;
                    Pen tp(WithAlpha(T.accent, 230), S(1.6f)); float dash[2] = {3.f, 3.f}; tp.SetDashPattern(dash, 2);
                    g.DrawBezier(&tp, a, PointF(a.X + m, a.Y), PointF(b.X - m, b.Y), b);
                }
                if (g_rtDragDst >= 0 && g_rtDst.count(g_rtDragDst)) {   // ... or from a speaker
                    PointF a = dotL(g_rtDragDst), b = g_rtMouse; float m = (b.X - a.X) * 0.5f;
                    Pen tp(WithAlpha(T.accent, 230), S(1.6f)); float dash[2] = {3.f, 3.f}; tp.SetDashPattern(dash, 2);
                    g.DrawBezier(&tp, a, PointF(a.X + m, a.Y), PointF(b.X - m, b.Y), b);
                }
                for (int sidx : srcs) {
                    RectF r = g_rtSrc[sidx];
                    add(SK_RTSRC, sidx, RectF(r.X, r.Y, r.Width + S(14), r.Height));   // the dot on the edge is part of it
                    auto rt = RtRoutes(sidx);
                    bool hot = g_rtDragDst >= 0 && InRect(RectF(r.X, r.Y, r.Width + S(30), r.Height), g_rtMouse.X, g_rtMouse.Y);
                    bool sel = lit == sidx || hot || (litD >= 0 && litD < (int)g_out.size() && std::find(rt.begin(), rt.end(), g_out[litD].id) != rt.end());
                    FillRound(g, card, r, S(6));
                    if (sel) { Pen sp(T.accent, S(1.5f)); GraphicsPath gp; AddRound(gp, RectF(r.X + S(0.75f), r.Y + S(0.75f), r.Width - S(1.5f), r.Height - S(1.5f)), S(5.5f)); g.DrawPath(&sp, &gp); }
                    RectF ic(r.X + S(12), r.Y + S(9), S(26), S(26));
                    std::wstring name, sub;
                    if (sidx == RT_EVERY) {
                        FillRound(g, T.accent, ic, S(6)); Icon(g, "wave", S(15), T.onAccent, ic.X + S(13), ic.Y + S(13));
                        name = L"Everything else"; sub = L"Apps without their own line, and Windows sounds";
                    } else if (sidx <= RT_MIC0) {
                        Endpoint& m = g_in[RT_MIC0 - sidx];
                        FillRound(g, T.subtle2, ic, S(6)); Icon(g, "mic", S(15), T.t1, ic.X + S(13), ic.Y + S(13));
                        name = OutLabel(m); sub = rt.empty() ? L"Not playing anywhere" : rt.size() == 1 ? L"On " + OutName(rt[0]) : L"On " + std::to_wstring(rt.size()) + L" speakers";
                    } else {
                        AppGroup& a = g_apps[sidx];
                        Gdiplus::Bitmap* icn = a.path.empty() ? nullptr : GetProcInfo(a.path).icon;
                        if (icn) DrawAppIcon(g, icn, RectF(ic.X + S(1), ic.Y + S(1), S(24), S(24)));
                        else {
                            static const DWORD tint[6] = {0xd9532b, 0x5865f2, 0x1a9f48, 0x2a7de1, 0xe07a10, 0x8e44ad};
                            unsigned hsh = 0; for (wchar_t ch : a.name) hsh = hsh * 31 + ch;
                            FillRound(g, Hex(tint[hsh % 6]), ic, S(6)); std::wstring l1 = a.name.substr(0, 1); Text(g, l1.c_str(), g_f11s, Color(255, 255, 255, 255), ic, StringAlignmentCenter);
                        }
                        name = a.name; sub = rt.empty() ? L"With everything else" : rt.size() == 1 ? L"Only " + OutName(rt[0]) : std::to_wstring(rt.size()) + L" speakers";
                    }
                    Text(g, name.c_str(), &fRt, T.t1, RectF(r.X + S(48), r.Y + S(6), r.Width - S(60), S(17)));
                    Text(g, sub.c_str(), g_f11, T.t3, RectF(r.X + S(48), r.Y + S(22), r.Width - S(60), S(15)));
                    PointF d = dotR(sidx);
                    float dr = isHover(SK_RTSRC, sidx) ? S(7.2f) : S(6);
                    SolidBrush ring(winBg); g.FillEllipse(&ring, d.X - dr - S(2), d.Y - dr - S(2), 2 * dr + S(4), 2 * dr + S(4));
                    SolidBrush db(rt.empty() ? T.t3 : T.accent); g.FillEllipse(&db, d.X - dr, d.Y - dr, 2 * dr, 2 * dr);   // grey: nothing of its own yet
                }
                for (int i = 0; i < (int)g_out.size(); i++) {
                    Endpoint& o = g_out[i];
                    RectF r = g_rtDst[i];
                    add(SK_RTDST, i, RectF(r.X - S(14), r.Y, r.Width + S(14), r.Height));   // the dot on the edge is part of it
                    bool hot = g_rtDrag != RT_NONE && InRect(RectF(r.X - S(30), r.Y, r.Width + S(30), r.Height), g_rtMouse.X, g_rtMouse.Y);
                    bool used = std::any_of(g_rtLines.begin(), g_rtLines.end(), [&](const RtLine& l) { return l.dst == i; });
                    bool litDst = litD == i || (lit != RT_NONE && std::any_of(g_rtLines.begin(), g_rtLines.end(), [&](const RtLine& l) { return l.dst == i && l.src == lit; }));
                    bool hv = isHover(SK_RTDST, i) && g_rtDrag == RT_NONE && g_rtDragDst < 0;
                    FillRound(g, hv ? cardHover : card, r, S(6));
                    if (hot || g_rtSelDst == i) { Pen sp(T.accent, S(1.5f)); GraphicsPath gp; AddRound(gp, RectF(r.X + S(0.75f), r.Y + S(0.75f), r.Width - S(1.5f), r.Height - S(1.5f)), S(5.5f)); g.DrawPath(&sp, &gp); }
                    else if (litDst) { Pen sp(WithAlpha(T.accent, 140), S(1)); GraphicsPath gp; AddRound(gp, RectF(r.X + S(0.5f), r.Y + S(0.5f), r.Width - S(1), r.Height - S(1)), S(5.5f)); g.DrawPath(&sp, &gp); }
                    RectF ic(r.X + S(12), r.Y + S(11), S(26), S(26));
                    FillRound(g, T.subtle2, ic, S(6));
                    DrawDevIcon(g, o.icon, ic.X + S(13), ic.Y + S(13), T.t1, 15);
                    float right = S(12);
                    bool pill = used && SpeakersInUse() > 1 && (ShownDelay(o.id) > 0 || g_editDelay == i);   // how long it waits; the slowest shows none
                    if (pill) {
                        wchar_t t[24]; swprintf(t, 24, L"+%d ms", ShownDelay(o.id));
                        float pw = std::max(S(58), S(16) + tw(t, &fPill));
                        RectF pr(r.X + r.Width - S(12) - pw, r.Y + S(13), pw, S(22));
                        right = S(12) + pw + S(10);
                        add(SK_RTDELAY, i, pr);
                        if (g_editDelay == i) { editRect = RectF(pr.X + S(6), pr.Y + S(3), pr.Width - S(12), pr.Height - S(6)); Pen ep(T.accent, S(1.5f)); GraphicsPath gp; AddRound(gp, pr, S(11)); g.DrawPath(&ep, &gp); }
                        FillRound(g, isHover(SK_RTDELAY, i) || g_editDelay == i ? T.subtle3 : T.subtle2, pr, S(11));
                        if (g_editDelay != i) PillText(g, t, &fPill, T.accent, pr, StringAlignmentCenter);
                    }
                    std::wstring sub = o.bt ? std::wstring(L"Bluetooth") : o.detail;
                    Text(g, OutLabel(o).c_str(), &fRt, T.t1, RectF(r.X + S(48), r.Y + S(8), r.Width - S(48) - right, S(17)));
                    Text(g, sub.c_str(), g_f11, T.t3, RectF(r.X + S(48), r.Y + S(24), r.Width - S(48) - right, S(15)));
                    PointF d = dotL(i);
                    float dr = hv ? S(7.2f) : S(6);
                    SolidBrush ring(winBg); g.FillEllipse(&ring, d.X - dr - S(2), d.Y - dr - S(2), 2 * dr + S(4), 2 * dr + S(4));
                    SolidBrush db(used ? T.accent : T.t3); g.FillEllipse(&db, d.X - dr, d.Y - dr, 2 * dr, 2 * dr);
                }
                float bottom = std::max(ly, ry) - gap + S(6);
                after(bottom - y, 0);
                if (!ProcLoopbackOk()) snote(L"This version of Windows can send each app to one speaker only. Windows 11 lets an app play on several.");
            }
            h4(L"More sound options");
            {
                std::vector<std::wstring> opts = {L"Same as main output"}; int cur = 0;
                for (auto& o : g_out) { opts.push_back(o.name); if (!g_callDev.empty() && o.id == g_callDev) cur = (int)opts.size() - 1; }
                ddCard(1, L"Device for calls", L"For apps that follow Windows' call device, like Teams and Skype; everything else keeps the main output", opts, cur, 1);
            }
            {
                std::vector<std::wstring> opts = {L"None"}; int cur = 0; bool found = false;
                for (auto& o : g_out) { opts.push_back(o.name); if (!g_prefOut.empty() && o.id == g_prefOut) { cur = (int)opts.size() - 1; found = true; } }
                if (!g_prefOut.empty() && !found) { opts.push_back(g_prefOutName.empty() ? L"(not connected)" : g_prefOutName + L" (not connected)"); cur = (int)opts.size() - 1; }
                ddCard(6, L"Preferred speaker", L"Plays there whenever it's connected, unless you pick another one", opts, cur, -1);
            }
            switchCard(11, L"Switch to headphones when they connect", L"And back to the previous output when they disconnect", g_autoSwitch, 2);
            switchCard(12, L"Mono audio", L"Both ears hear everything — handy with one earbud", MonoOn(), 3);
            ddCard(2, L"During calls", L"How much Windows turns other sounds down", {L"Mute everything else", L"Reduce by 80%", L"Reduce by 50%", L"Do nothing"}, Ducking(), 4);
            break;
        }
        case SP_DISPLAY: {
            btnCard(L"Monitor test", L"Asks each monitor what it supports and tries a harmless write; opens a text file you can send me", SK_BUTTON, 87, L"Run test");
            btnCard(L"Log", L"What Knob does with flyouts, media and your monitors, with timings and Windows' answers; use it, then open the log and send it to me", SK_BUTTON, 86, L"Open log");
            if (std::any_of(g_mons.begin(), g_mons.end(), [](const MonUI& m) { return m.internal && m.rates.size() > 1; }))
                switchCard(26, L"Lower refresh rate on battery", L"The laptop screen drops to 60 Hz on battery, and back when plugged in", g_rateBat, 9);
            if (ArrReady()) {   // two screens: drawn at their real size, drag the other one where it is on your desk
                h4(L"Arrangement");
                snote(L"Screens are drawn at their real size: drag the other screen to where it sits on your desk, then Apply.");
                top(0);
                RectF r(x0, y, cw, S(300)); FillRound(g, card, r, S(6));
                std::vector<const wchar_t*> LV = {L"Real size", L"As Windows has it"};
                Text(g, g_arrPix ? L"How Windows lines them up now" : L"Real size, as on your desk", &fBody, T.t1, RectF(r.X + S(18), r.Y + S(12), r.Width - S(36), S(32)));
                segc(RectF(r.X, r.Y + S(12), r.Width, S(32)), 3, SK_ARRVIEW, LV, g_arrPix ? 1 : 0);
                RectF ma(r.X + S(18), r.Y + S(56), r.Width - S(36), r.Height - S(56) - S(60));
                const MonUI& Mm = g_mons[g_arrMain.mon]; const MonUI& Mo = g_mons[g_arrOther.mon];
                float mw, mh, ow, oh, ox, oy;   // the other screen's box relative to the main one (mm, or pixels in Windows' view)
                if (g_arrPix) { mw = (float)(Mm.rc.right - Mm.rc.left); mh = (float)(Mm.rc.bottom - Mm.rc.top); ow = (float)(Mo.rc.right - Mo.rc.left); oh = (float)(Mo.rc.bottom - Mo.rc.top); ox = (float)(Mo.rc.left - Mm.rc.left); oy = (float)(Mo.rc.top - Mm.rc.top); }
                else {
                    mw = g_arrMain.wmm; mh = g_arrMain.hmm; ow = g_arrOther.wmm; oh = g_arrOther.hmm;
                    ox = g_arrSide == 1 ? mw : g_arrSide == 3 ? -ow : mw / 2 + g_arrOff - ow / 2;
                    oy = g_arrSide == 0 ? -oh : g_arrSide == 2 ? mh : mh / 2 + g_arrOff - oh / 2;
                }
                float bx0 = std::min(0.f, ox), by0 = std::min(0.f, oy), bx1 = std::max(mw, ox + ow), by1 = std::max(mh, oy + oh);
                float k = std::min(ma.Width / (bx1 - bx0), ma.Height / (by1 - by0)) * 0.92f;
                float cx = ma.X + (ma.Width - (bx1 - bx0) * k) / 2 - bx0 * k, cy = ma.Y + (ma.Height - (by1 - by0) * k) / 2 - by0 * k;
                g_arrScale = k;
                g_arrRMain = RectF(cx, cy, mw * k, mh * k); g_arrROther = RectF(cx + ox * k, cy + oy * k, ow * k, oh * k);
                auto screen = [&](RectF sr, int num, const MonUI& mon, const ArrScreen& as, bool other) {
                    RectF in(sr.X + S(1), sr.Y + S(1), sr.Width - S(2), sr.Height - S(2));
                    FillRound(g, other && (g_arrDrag || isHover(SK_ARR, 0)) ? T.subtle3 : T.subtle2, in, S(5));
                    Pen pn(other && g_arrDrag ? T.accent : WithAlpha(T.t1, 90), S(other && g_arrDrag ? 1.5f : 1)); GraphicsPath gp; AddRound(gp, in, S(5)); g.DrawPath(&pn, &gp);
                    wchar_t nb[4]; swprintf(nb, 4, L"%d", num); Text(g, nb, &fTitle, T.t1, RectF(in.X, in.Y + in.Height / 2 - S(26), in.Width, S(30)), StringAlignmentCenter);
                    wchar_t sub[96]; swprintf(sub, 96, L"%ls \u00B7 %.0f\u2033", mon.name.c_str(), hypotf(as.wmm, as.hmm) / 25.4f);
                    if (tw(sub, &fDesc) > in.Width - S(12)) swprintf(sub, 96, L"%.0f\u2033", hypotf(as.wmm, as.hmm) / 25.4f);   // small on the map: just its size
                    if (in.Height > S(54)) Text(g, sub, &fDesc, T.t3, RectF(in.X + S(4), in.Y + in.Height / 2 + S(4), in.Width - S(8), S(16)), StringAlignmentCenter);
                    if (other && !g_arrPix) add(SK_ARR, 0, sr);
                };
                screen(g_arrRMain, g_arrMain.mon + 1, Mm, g_arrMain, false);
                screen(g_arrROther, g_arrOther.mon + 1, Mo, g_arrOther, true);
                float by = r.Y + r.Height - S(18) - S(32);
                float aw = sbtnW(L"Apply", true), cw2 = sbtnW(L"Centre it");
                sbtn(SK_BUTTON, 32, RectF(r.X + r.Width - S(18) - aw, by, aw, S(32)), L"Apply", true, g_arrDirty);
                sbtn(SK_BUTTON, 31, RectF(r.X + r.Width - S(18) - aw - S(10) - cw2, by, cw2, S(32)), L"Centre it", false, !g_arrPix);
                Text(g, g_arrMsg.c_str(), &fDesc, T.t3, RectF(r.X + S(18), by, r.Width - S(36) - aw - cw2 - S(20), S(32)));
                after(r.Height, S(4));
            }
            {   // Screen off: the basics
                h4(L"Screen off");
                snote(L"What happens when you turn your screens off.");
                ddCard(16, L"Turn off displays", L"Also turns them off when idle, but never during full-screen video or games", {L"Only with the button", L"After 5 minutes", L"After 10 minutes", L"After 15 minutes", L"After 30 minutes", L"After 1 hour", L"After 2 hours"}, g_offDelay, 6);
                switchCard(29, L"Switch monitors fully off", L"Also powers each monitor down (DDC/CI). A key or mouse move wakes them", g_offFull, 14);
            }
            {   // the clock screen and the Party screen, side by side. Each: its name with what you can do with it beside it (small pill buttons),
                // a line saying what it is, then its everyday choices. The clock shows its picture, with Edit on it.
                // Everything else is changed on the screen itself, in the editor ('too many settings-1')
                auto names = ScreenNames();
                float ox = x0, ocw = cw, gap = S(12), colW = std::floor((ocw - gap) / 2);
                auto pillW = [&](const wchar_t* t) { return S(14) + S(16) + S(7) + tw(t, &fBody13) + S(16); };
                auto pill = [&](int id, RectF r, const char* icon, const wchar_t* t, bool onPicture) {   // a button: an icon and a word
                    add(SK_BUTTON, id, r); bool hv = isHover(SK_BUTTON, id);
                    if (onPicture) FillRound(g, Color(hv ? 200 : 160, 20, 20, 22), r, r.Height / 2);
                    else FillRound(g, hv ? T.subtle3 : T.subtle2, r, r.Height / 2);
                    Color fg = onPicture ? Color(255, 255, 255, 255) : T.t1;
                    Icon(g, icon, S(15), fg, r.X + S(14) + S(8), r.Y + r.Height / 2);
                    Text(g, t, &fBody13, fg, RectF(r.X + S(14) + S(16) + S(7), r.Y, r.Width - S(37), r.Height));
                };
                auto colHead = [&](const wchar_t* t, const wchar_t* d, std::vector<std::tuple<int, const char*, const wchar_t*>> btns) {
                    float bx = x0 + cw;
                    const float hh = S(34);   // both columns the same: the name in the middle of the button's height, so the two sides line up
                    for (int k = (int)btns.size() - 1; k >= 0; k--) { float w = pillW(std::get<2>(btns[k])); bx -= w; pill(std::get<0>(btns[k]), RectF(bx, y - S(2), w, S(34)), std::get<1>(btns[k]), std::get<2>(btns[k]), false); bx -= S(6); }
                    Text(g, t, &fH4, T.t1, RectF(x0 + S(3), y - S(1) + (hh - S(16)) / 2, cw, S(18))); after(hh, S(4));
                    top(0); auto ls = WrapLines(g, d, &fDesc, cw - S(8)); DrawLinesAt(g, ls, &fDesc, T.t3, x0 + S(4), y + S(1.5f), S(18)); after(ls.size() * S(18), S(10));
                };
                top(S(18)); float y0 = y, mb0 = mb;
                x0 = ox; cw = colW;   // left: the clock screen
                colHead(L"Clock screen", L"What your screens show when they're off.", {});
                {   // its picture, as it looks now; Edit on it (the whole picture opens the editor too)
                    top(0);
                    float pwid = std::floor(cw), sw0 = (float)std::max(800, GetSystemMetrics(SM_CXSCREEN)), sh0 = (float)std::max(450, GetSystemMetrics(SM_CYSCREEN)), ph = std::floor(pwid * sh0 / sw0);
                    RectF pr(x0, y, pwid, ph);
                    add(SK_BUTTON, 42, pr);
                    if (Gdiplus::Bitmap* pv = ClockPreview((int)pwid, (int)ph)) {
                        GraphicsPath cp; AddRound(cp, pr, S(6)); GraphicsState gs0 = g.Save(); g.SetClip(&cp); g.DrawImage(pv, pr.X, pr.Y, pwid, ph); g.Restore(gs0);
                        Pen bp(isHover(SK_BUTTON, 42) ? T.subtle3 : T.subtle2, 1.f); g.DrawPath(&bp, &cp);
                    }
                    float w = pillW(L"Edit"); pill(42, RectF(pr.X + pr.Width - S(10) - w, pr.Y + S(10), w, S(34)), "pencil", L"Edit", true);
                    after(ph, S(8));
                }
                switchCard(27, L"Clock on the black screen", L"", g_offClock, 7);
                if (g_offClock) {
                    switchCard(41, L"What's playing", L"", g_ckNow);
                    std::vector<std::wstring> o = {L"Every screen", L"Main screen"}; int cur = g_clockScr == L"*" ? 0 : 1;
                    for (auto& n : names) { o.push_back(n); if (n == g_clockScr) cur = (int)o.size() - 1; }
                    ddCard(17, L"Shows on", L"", o, cur, -1);
                }
                float yL = y, mbL = mb;
                y = y0; mb = mb0; x0 = ox + colW + gap; cw = ocw - colW - gap;   // right: the Party screen
                colHead(L"Party screen", L"Light that moves with the music, over the whole screen.", {{30, "pencil", L"Edit"}});
                ddCard(19, L"Look", L"", {PARTY_LOOKS[0], PARTY_LOOKS[1], PARTY_LOOKS[2], PARTY_LOOKS[3]}, g_partyLook, -1);
                {
                    std::vector<std::wstring> o = {L"Main screen"}; int cur = 0;
                    for (auto& n : names) { o.push_back(n); if (n == g_partyScr) cur = (int)o.size() - 1; }
                    ddCard(18, L"Shows on", L"", o, cur, -1);
                }
                switchCard(31, L"Only Esc ends it", L"", g_partyClose != 0);
                float yR = y, mbR = mb;
                x0 = ox; cw = ocw;
                if (yL >= yR) { y = yL; mb = mbL; } else { y = yR; mb = mbR; }
            }
            h4(L"Profiles");
            snote(L"Save the brightness and contrast of every display, then switch with one click from the Display tab.");
            for (int i = 0; i < (int)g_prof.size(); i++) {
                bool active = ProfileActive(i);
                std::wstring sub = g_prof[i].v.empty() ? L"Empty — Save current to fill it" : std::to_wstring(g_prof[i].v.size()) + (g_prof[i].v.size() == 1 ? L" display saved" : L" displays saved");
                if (active) sub += L" · active";
                float aw = sbtnW(L"Apply"), sw2 = sbtnW(L"Save current"), rightW = aw + S(10) + sw2 + S(10) + S(32) + S(10) + S(32);
                RectF r; auto draw = cardStart(g_editProfile == i ? L" " : g_prof[i].name.c_str(), sub.c_str(), rightW, -1, r, 52, active ? T.accent : Color(0, 0, 0, 0)); draw(r, card);
                if (g_editProfile == i) editRect = RectF(r.X + S(14), r.Y + r.Height / 2 - S(20), cw - S(36) - rightW - S(4), S(22));
                float bx = r.X + r.Width - S(18), cy = r.Y + r.Height / 2 - S(16);
                bx -= S(32); sib(SK_PDELETE, i, RectF(bx, cy, S(32), S(32)), "trash");
                bx -= S(10) + S(32); sib(SK_PRENAME, i, RectF(bx, cy, S(32), S(32)), "pencil");
                bx -= S(10) + sw2; sbtn(SK_PUPDATE, i, RectF(bx, cy, sw2, S(32)), L"Save current");
                bx -= S(10) + aw; sbtn(SK_PAPPLY, i, RectF(bx, cy, aw, S(32)), L"Apply", false, !g_prof[i].v.empty());
                cardEnd(r);
            }
            {
                bool can = (int)g_prof.size() < MAX_PROFILES;
                btnCard(can ? L"New profile from the current settings" : L"You can keep up to 8 profiles", L"", SK_PNEW, 0, L"+ New profile", true, can);
            }
            h4(L"Colour");
            snote(L"Per screen: HDR. Night light is Windows' own, for all screens: the moon button in the Display tab turns it on and off.");
            for (int i = 0; i < (int)g_mons.size(); i++) {
                MonUI& m = g_mons[i];
                if (m.cloneOf >= 0) continue;   // a duplicate shares its source's colour
                top(0);
                RectF r(x0, y, cw, S(44)); FillRound(g, card, r, S(6));
                float ix = r.X + S(18), iw = r.Width - S(36), yy = r.Y + S(11);
                {   // number, name, connection
                    RectF nb(ix, yy, S(22), S(22)); FillRound(g, T.subtle2, nb, S(6));
                    { GraphicsPath gp; AddRound(gp, RectF(nb.X + S(0.75f), nb.Y + S(0.75f), nb.Width - S(1.5f), nb.Height - S(1.5f)), S(5.25f)); Pen pp(T.t1, S(1.5f)); g.DrawPath(&pp, &gp); }
                    wchar_t num[4]; swprintf(num, 4, L"%d", i + 1); Text(g, num, &fNum11, T.t1, nb, StringAlignmentCenter);
                    float nw = std::min(iw - S(140), tw(m.name.c_str(), &fBold14));
                    Text(g, m.name.c_str(), &fBold14, T.t1, RectF(ix + S(32), yy, nw + S(4), S(22)));
                    Text(g, m.detail.c_str(), &fSmall115, T.t3, RectF(ix + S(32) + nw + S(10), yy + S(1), iw - nw - S(42), S(22)));
                }
                {   // HDR sits on the name row, at the right (only screens that can)
                    if (m.hdrOk) {
                        RectF hr(ix + iw - S(150), yy - S(4), S(150), S(30));
                        add(SK_SWITCH, 100 + i, hr);
                        DrawSwitch(g, hr.X + hr.Width - S(40), hr.Y + hr.Height / 2, m.hdr);
                        Text(g, m.hdr ? L"HDR on" : L"HDR off", &fBody13, T.t1, RectF(hr.X, hr.Y, hr.Width - S(40) - S(12), hr.Height), StringAlignmentFar);
                    } else Text(g, L"No HDR", &fSmall115, T.t3, RectF(ix + iw - S(100), yy, S(100), S(22)), StringAlignmentFar);
                }
                after(r.Height, S(4));
            }
            btnCard(L"Night light strength and schedule", L"Set in Windows, which also keeps it on after sleep", SK_BUTTON, 123, L"Open");
            if (!g_sendOnly.empty()) {   // at the bottom, one card: it is rarely needed
                std::wstring names; { EnterCriticalSection(&g_bcs); for (auto& k : g_sendOnly) { if (!names.empty()) names += L" \u00B7 "; names += k.substr(0, k.find(L'|')); } LeaveCriticalSection(&g_bcs); }
                btnCard(L"Controlled by sending only", (names + L" \u2014 brightness is set but can't be read back, so the monitor's own buttons won't show").c_str(), SK_BUTTON, 89, L"Reset");
            }
            break;
        }
        case SP_FLYOUTS: {
            snote(L"Small windows that never take focus. They stay hidden during full-screen games and video, except the volume and brightness cards.");
            // each flyout in its own section: whether it shows, a button to see it, then its own settings
            auto showTry = [&](int chip, bool on, int tryId, const wchar_t* d) {   // "Show" with its switch, and "Try" beside it
                float bw2 = sbtnW(L"Try");
                RectF r; auto draw = cardStart(L"Show", d, S(40) + S(16) + bw2, -1, r); draw(r, card);
                float cy = r.Y + r.Height / 2;
                RectF sr(r.X + r.Width - S(18) - S(40) - S(4), cy - S(15), S(48), S(30)); add(SK_FLYCHIP, chip, sr);
                DrawSwitch(g, r.X + r.Width - S(18) - S(40), cy, on);
                sbtn(SK_BUTTON, tryId, RectF(r.X + r.Width - S(18) - S(40) - S(16) - bw2, cy - S(16), bw2, S(32)), L"Try");
                cardEnd(r);
            };
            h4(L"Position and motion");
            ddCard(10, L"Position", L"", {L"Bottom centre", L"Bottom left", L"Bottom right", L"Top centre", L"Top left", L"Top right"}, g_fPos, -1);
            ddCard(11, L"Screen", L"", {L"Main screen", L"Screen with the mouse", L"Screen with the active window"}, g_fScreen, -1);
            ddCard(21, L"Small flyouts", L"Toggles, speaker, volume and brightness", {L"Card", L"Pill"}, g_fPill, -1);
            msCard(1, L"Animation", L"How long they take to slide in and out, in milliseconds. 0 for no motion", g_fAnimMs);
            switchCard(34, L"Smooth changes", L"A flyout that's up resizes and fades into the next one instead of jumping", g_fXfOn);
            if (g_fXfOn) msCard(3, L"Change time", L"How long that takes, in milliseconds", g_fXfMs);
            h4(L"Media");
            showTry(0, g_popMedia, 20, L"When a song starts, pauses or changes");
            ddCard(14, L"Layout", g_fLayout == 2 ? L"A small pill that opens into the full player when the mouse reaches it" : g_fLayout == 3 ? L"The cover as a record, turning while the song plays" : g_fLayout == 4 ? L"Title and controls in the middle, no cover beside them" : g_fLayout == 5 ? L"One slim row: cover, title and play controls" : L"", {L"Big cover", L"Island", L"Vinyl", L"Centered", L"Slim"}, g_fLayout - 1, -1);
            ddCard(15, L"Background", L"Behind the media flyout, from the song's cover", {L"Plain", L"Rising glow", L"Pulse with the music", L"Cover photo"}, g_fGlow == 0 ? 0 : g_fGlow == 1 ? 1 : g_fGlow == 3 || g_fGlow == 4 ? 2 : 3, -1);
            msCard(0, L"Stay on screen", L"Media and Up next, in milliseconds, longer while the mouse is on them. 0 keeps the media flyout until you close it", g_fStayMs);
            h4(L"Up next");
            showTry(1, g_popNext, 21, L"When the next song starts by itself");
            h4(L"Volume and brightness");
            switchCard(47, L"Show", L"Knob's own sliders when the volume or brightness changes, instead of Windows' bar. Off: Windows' bar, and no cards from Knob", g_osdReplace);
            h4(L"Toggles");
            showTry(2, g_popLock, 22, L"When a lock key or the mic is switched");
            {   // which keys show a flyout: one chip each
                static const wchar_t* kn[5] = {L"Caps Lock", L"Num Lock", L"Scroll Lock", L"Insert", L"Mic"};
                std::vector<float> ws; float total = 0; for (auto* k : kn) { ws.push_back(S(24) + tw(k, &fDesc)); total += ws.back(); }
                total += S(6) * 4;
                RectF r; auto draw = cardStart(L"Keys", L"", total, -1, r); draw(r, card);   // one line
                float bx = r.X + r.Width - S(18) - total, cy = r.Y + r.Height / 2 - S(14);
                for (int i = 0; i < 5; i++) {
                    RectF c(bx, cy, ws[i], S(28)); add(SK_CHIP, i, c);
                    bool on = (g_lkKeys >> i) & 1, hv = isHover(SK_CHIP, i);
                    FillRound(g, on ? WithAlpha(T.accent, hv ? 70 : 48) : (hv ? T.subtle3 : T.subtle2), c, S(14));
                    Text(g, kn[i], on ? &fDesc600 : &fDesc, on ? T.t1 : T.t2, c, StringAlignmentCenter);
                    bx += ws[i] + S(6);
                }
                cardEnd(r);
            }
            msCard(2, L"Stay on screen", L"How long toggles and the speaker card stay, in milliseconds; low battery stays at least 5 s", g_lkStayMs);
            ddCard(12, L"Mic muted", L"Shows that the microphone is off for as long as it is", {L"On the tray icon", L"On screen", L"Both", L"Nowhere"}, g_micInd == 1 ? 0 : g_micInd == 2 ? 1 : g_micInd == 3 ? 2 : 3, -1);
            break;
        }
        case SP_APPEAR: {
            {   // Theme: follow Windows, or force light / dark
                std::vector<const wchar_t*> L3 = {L"System", L"Light", L"Dark"};
                RectF r; auto draw = cardStart(L"Theme", L"Follow Windows, or always light or dark", segW(L3), -1, r); draw(r, card);
                segc(r, 0, SK_THEME, L3, g_themeMode); cardEnd(r);
            }
            {
                std::vector<const wchar_t*> L2 = {L"Solid", L"Glass"};
                RectF r; auto draw = cardStart(L"Style", L"Glass needs Windows 11 22H2 or newer; older versions use Solid", segW(L2), -1, r); draw(r, card);
                segc(r, 1, SK_STYLE, L2, g_style); cardEnd(r);
            }
            {   // accent: Windows, or your own colour
                std::vector<const wchar_t*> L2 = {L"Windows", L"Custom"};
                const wchar_t* ad = g_accentId ? L"Pick any colour below" : L"Follows your Windows accent colour";
                RectF r; auto draw = cardStart(L"Accent color", ad, segW(L2), -1, r); draw(r, card);
                segc(r, 2, SK_ACCMODE, L2, g_accentId); cardEnd(r);
            }
            if (g_accentId) {
                top(0);
                RectF r(x0, y, cw, S(120)); FillRound(g, card, r, S(6));
                Color cur = CustomAccent(T.dark, g_accentHue, g_accentSat);
                wchar_t hx[16]; swprintf(hx, 16, L"#%02X%02X%02X", cur.GetR(), cur.GetG(), cur.GetB());
                float chw = S(24) + tw(hx, &fPill);
                RectF chip(r.X + r.Width - S(18) - chw, r.Y + S(10), chw, S(26));
                FillRound(g, cur, chip, S(13));
                Text(g, hx, &fPill, Color(255, 255, 255, 255), chip, StringAlignmentCenter);
                Text(g, L"Your colour", &fBody, T.t1, RectF(r.X + S(18), r.Y + S(10), S(200), S(26)));
                auto track = [&](int id, const wchar_t* label, float yy, float v) {
                    Text(g, label, &fDesc, T.t2, RectF(r.X + S(18), yy - S(8), S(70), S(16)));
                    RectF t(r.X + S(100), yy - S(5), r.Width - S(100) - S(26), S(10));
                    add(SK_COLOR, id, RectF(t.X - S(10), yy - S(14), t.Width + S(20), S(28)));
                    GraphicsPath gp; AddRound(gp, t, S(5));
                    LinearGradientBrush lb(PointF(t.X, 0), PointF(t.X + t.Width, 0), Color(255, 0, 0, 0), Color(255, 0, 0, 0));
                    if (id == 0) {   // hue rainbow
                        Color cs[7]; REAL pos[7];
                        for (int q = 0; q < 7; q++) { cs[q] = Hsl(q * 60.f, g_accentSat / 100.f, T.dark ? 0.64f : 0.42f); pos[q] = q / 6.f; }
                        lb.SetInterpolationColors(cs, pos, 7);
                    } else {         // intensity: grey -> full colour
                        Color cs[2] = {CustomAccent(T.dark, g_accentHue, 0), CustomAccent(T.dark, g_accentHue, 100)}; REAL pos[2] = {0, 1};
                        lb.SetInterpolationColors(cs, pos, 2);
                    }
                    g.FillPath(&lb, &gp);
                    float fx = t.X + t.Width * v, R = S(9);
                    SolidBrush sh(Color(115, 0, 0, 0)); g.FillEllipse(&sh, fx - R, yy - R + S(1), 2 * R, 2 * R);
                    SolidBrush wb(Color(255, 255, 255, 255)); g.FillEllipse(&wb, fx - R, yy - R, 2 * R, 2 * R);
                    SolidBrush cb(cur); g.FillEllipse(&cb, fx - S(5), yy - S(5), S(10), S(10));
                };
                track(0, L"Hue", r.Y + S(65.5f), g_accentHue / 359.f);
                track(1, L"Intensity", r.Y + S(102.5f), g_accentSat / 100.f);
                after(r.Height, S(4));
            }
            break;
        }
        case SP_ABOUT: {
            {   // name, version, what it is
                top(0);
                RectF r(x0, y, cw, S(71)); FillRound(g, card, r, S(6));
                Text(g, APP_NAME L" " APP_VERSION, &fBody, T.t1, RectF(r.X + S(17), r.Y + S(10), r.Width - S(36), S(17)));
                Text(g, L"A tiny tray app for volume, apps, audio outputs and display brightness.", &fDesc, T.t3, RectF(r.X + S(17), r.Y + S(29), r.Width - S(36), S(15)));
                Text(g, L"No install, no background services — only built-in Windows parts.", &fDesc, T.t3, RectF(r.X + S(17), r.Y + S(46), r.Width - S(36), S(15)));
                after(r.Height, S(4));
            }
            {   // privacy, said plainly
                top(0);
                const wchar_t* pv = L"Knob's only network use is checking GitHub for updates. Nothing about what you play, your screens or your speakers ever leaves your PC, and nothing about what you play is saved.";
                StringFormat sf; SolidBrush pb(T.t3); RectF fit;
                g.MeasureString(pv, -1, &fDesc, RectF(0, 0, cw - S(36), S(200)), &sf, &fit);
                RectF r(x0, y, cw, S(10) + S(17) + S(3) + fit.Height + S(10)); FillRound(g, card, r, S(6));
                Text(g, L"Privacy", &fBody, T.t1, RectF(r.X + S(17), r.Y + S(10), r.Width - S(36), S(17)));
                g.DrawString(pv, -1, &fDesc, RectF(r.X + S(17), r.Y + S(30), r.Width - S(36), fit.Height + S(2)), &sf, &pb);
                after(r.Height, S(4));
            }
            {
                std::wstring st = g_updStatus.empty() ? L"Checks github.com/" UPDATE_REPO L" every 6 hours" : g_updStatus;
                if (g_updState == UPD_FAILED) btnCard(L"Updates", st.c_str(), SK_BUTTON, 6, L"Download in browser", true);
                else if (g_updState == UPD_AVAILABLE) btnCard(L"Updates", st.c_str(), SK_BUTTON, 4, (L"Update to " + g_updVersion).c_str(), true);
                else btnCard(L"Updates", st.c_str(), SK_BUTTON, 3, g_updState == UPD_DOWNLOADING ? L"Updating…" : L"Check now", false, g_updState != UPD_DOWNLOADING);
            }
            linkCard(3, L"Open the settings folder", L"settings.ini lives in %APPDATA%\\Knob");
            switchCard(45, L"Keep a crash log", L"Saved only on this PC: version, where it crashed, Windows build", g_crashLog);
            switchCard(46, L"Diagnostic log", L"Every step in knob-log.txt, for tracking down a problem. Errors are always logged", g_diagLog);
            btnCard(L"Report a problem", L"Opens a GitHub issue with those details and the folder with the crash log; nothing is sent until you submit", SK_BUTTON, 70, L"Report\u2026");
            btnCard(L"Reset all settings", L"Back to defaults: style, accent, shortcuts, profiles and delays", SK_BUTTON, 2, L"Reset settings");
            break;
        }
        }
        if (ddPopId >= 0) {   // open dropdown list, on top of everything
            float ih = S(32), full = ih * ddPopOpts.size() + S(8);
            static int lastPop = -1; if (lastPop != ddPopId) { lastPop = ddPopId; g_sddScroll = 0; }
            float ph = std::min(full, g_setH - S(16));
            g_sddMax = full - ph; g_sddScroll = std::max(0.f, std::min(g_sddScroll, g_sddMax));
            float sc = g_sddScroll;
            float pw = ddPopBtn.Width; for (auto& o : ddPopOpts) pw = std::max(pw, S(28) + tw(o.c_str(), &fDesc));
            pw = std::min(pw, cw);
            RectF pop(std::min(ddPopBtn.X, x0 + cw - pw), ddPopBtn.Y + ddPopBtn.Height + S(4), pw, ph);
            if (pop.Y + pop.Height > g_setH - S(8)) pop.Y = ddPopBtn.Y - S(4) - ph;   // no room below: open upwards
            if (pop.Y < S(8)) pop.Y = std::max(S(8), g_setH - S(8) - ph);              // no room either way: as much of the window as it needs
            g_sddRect = pop;
            for (int i = 0; i < (int)ddPopOpts.size(); i++) {
                RectF it(pop.X + S(4), pop.Y + S(4) + i * ih - sc, pop.Width - S(8), ih);
                if (it.Y + it.Height > pop.Y && it.Y < pop.Y + pop.Height) add(SK_DDOPT, ddPopId * 100 + i, it);   // only rows you can see are clickable
            }
            float pt = PopT(g_paSetDD, ddPopId);
            DrawPopAnimated(g, g_paSetDD, pop, pt, pop.Y < ddPopBtn.Y, [&](Graphics& gg) {
                FillRound(gg, Color(70, 0, 0, 0), RectF(pop.X - S(1), pop.Y + S(3), pop.Width + S(2), pop.Height + S(2)), S(9));
                FillRound(gg, T.dark ? Color(255, 44, 44, 44) : Color(255, 251, 251, 251), pop, S(8));
                Region keep; gg.GetClip(&keep);
                gg.IntersectClip(RectF(pop.X, pop.Y + S(2), pop.Width, pop.Height - S(4)));
                for (int i = 0; i < (int)ddPopOpts.size(); i++) {
                    RectF it(pop.X + S(4), pop.Y + S(4) + i * ih - sc, pop.Width - S(8), ih);
                    if (i == ddPopCur) { FillRound(gg, T.subtle, it, S(5)); FillRound(gg, T.accent, RectF(it.X, it.Y + S(9), S(3), S(14)), S(1.5f)); }
                    else if (isHover(SK_DDOPT, ddPopId * 100 + i)) FillRound(gg, T.subtle2, it, S(5));
                    Text(gg, ddPopOpts[i].c_str(), &fDesc, T.t1, RectF(it.X + S(12), it.Y, it.Width - S(16), it.Height));
                }
                gg.SetClip(&keep);
                if (g_sddMax > 0) {   // thin bar showing where you are in the list
                    float th = std::max(S(24), pop.Height * pop.Height / full), ty = pop.Y + S(4) + (pop.Height - S(8) - th) * (sc / g_sddMax);
                    FillRound(gg, T.t3, RectF(pop.X + pop.Width - S(5), ty, S(3), th), S(1.5f));
                }
            });
        } else ClosePop(g, g_paSetDD);
        g_setContentH = y + g_setScroll + S(22);
        g.ResetClip();
        float view = (float)g_setH;
        if (g_setContentH > view + 1) {
            float th = std::max(S(40), view * view / g_setContentH);
            float ty = S(4) + (view - th - S(8)) * (g_setScroll / (g_setContentH - view));
            FillRound(g, T.t3, RectF(g_setW - S(7), ty, S(3), th), S(1.5f));
        }
    }
    FadeApply(g_fadeSet, bits, g_setW, g_setH);
    BitBlt(hdc, 0, 0, g_setW, g_setH, mdc, 0, 0, SRCCOPY);
    CaptionStep(g_fadeSet.t);
    SelectObject(mdc, old);
    DeleteDC(mdc);
    std::swap(T, g_setTheme);
    if (g_edit) {   // keep the rename box on top of the profile's name
        if (editRect.Width > 0 && (editRect.X != g_editRect.X || editRect.Y != g_editRect.Y || editRect.Width != g_editRect.Width)) {
            g_editRect = editRect;
            SetWindowPos(g_edit, HWND_TOP, (int)editRect.X, (int)editRect.Y, (int)editRect.Width, (int)editRect.Height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        } else if (editRect.Width <= 0) ShowWindow(g_edit, SW_HIDE);
    }
}

static int SettingsHit(float x, float y) {
    for (int i = (int)g_sItems.size() - 1; i >= 0; i--) if (InRect(g_sItems[i].r, x, y)) return i;
    return -1;
}

static void SettingsChanged() {   // anything that the flyout also shows
    if (g_set) InvalidateRect(g_set, nullptr, FALSE);
    if (g_visible) InvalidateRect(g_hwnd, nullptr, FALSE);
}

static void SettingsColorAt(float x) {   // drag on the hue / intensity track
    for (auto& it : g_sItems) if (it.kind == SK_COLOR && it.id == g_sDragColor - 1) {
        RectF t(it.r.X + S(10), it.r.Y, it.r.Width - S(20), it.r.Height);
        float v = std::max(0.f, std::min(1.f, (x - t.X) / t.Width));
        if (it.id == 0) g_accentHue = (int)lroundf(v * 359); else g_accentSat = (int)lroundf(v * 100);
        LoadTheme(); BuildSettingsTheme();
        SettingsChanged();
        return;
    }
}
static void SettingsPicAt(float x) {
    for (auto& it : g_sItems) if (it.kind == SK_PICSL) {
        RectF sl(it.r.X + S(10), it.r.Y, it.r.Width - S(20), it.r.Height);
        g_picDim = (int)lround(std::max(0.f, std::min(1.f, (x - sl.X) / sl.Width)) * 100);
        SettingsChanged(); if (g_clockPrev) InvalidateRect(g_clockPrev, nullptr, FALSE);
        return;
    }
}
static void SettingsStepAt(float x) {   // size and brightness: the slider snaps to its stops
    for (auto& it : g_sItems) if (it.kind == SK_STEPSL && it.id == g_sDragStep) {
        float x0 = it.r.X + S(14), wd = it.r.Width - S(28);
        int k = StepSnap((int)lroundf(std::max(0.f, std::min(1.f, (x - x0) / wd)) * 100));
        if (k != PvCur(it.id)) { PvApply(it.id, k, false); SettingsChanged(); if (g_set) UpdateWindow(g_set); if (g_pvPanel) PvRender(); }
        return;
    }
}
static void SettingsDelayAt(float x) {
    for (auto& it : g_sItems) if (it.kind == SK_DELAY && it.id == g_sDragDelay) {
        RectF sl(it.r.X + S(10), it.r.Y, it.r.Width - S(20), it.r.Height);
        g_delay[g_out[g_sDragDelay].id] = (int)lround(std::max(0.f, std::min(1.f, (x - sl.X) / sl.Width)) * 50) * 10;
        InvalidateRect(g_set, nullptr, FALSE);
        return;
    }
}

static LRESULT CALLBACK SettingsProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_TIMER:
        if (wp == 77) { KillTimer(h, 77); InvalidateRect(h, nullptr, FALSE); return 0; }   // sliding pill frame
        if (wp == 78) {   // Settings › Sound: the apps playing right now, without opening the Apps tab
            if (g_setPage != SP_SOUND || !IsWindowVisible(h) || g_rtDrag != RT_NONE || g_rtDragDst >= 0 || g_dragEl >= 0 || g_ddOpen >= 0) return 0;   // never while something holds an app's place in the list
            static int tick = 0;
            if (++tick % 4 == 0 || g_apps.empty()) {
                std::wstring selKey = g_rtSel >= 0 && g_rtSel < (int)g_apps.size() ? g_apps[g_rtSel].key : L"";
                LoadApps();
                if (g_rtSel >= 0) { g_rtSel = RT_NONE; for (int i = 0; i < (int)g_apps.size(); i++) if (!selKey.empty() && g_apps[i].key == selKey) g_rtSel = i; }
            }
            UpdatePeaks();
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        break;
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) { PairHide(); return 0; }
        g_setW = LOWORD(lp); g_setH = HIWORD(lp); SetPageScroll(g_setScroll); InvalidateRect(h, nullptr, FALSE); return 0;
    case WM_ACTIVATE:   // the panel follows Settings: back when Settings comes forward, away when another app takes over
        if (LOWORD(wp) != WA_INACTIVE) PairShow(false);
        else if ((HWND)lp != g_hwnd) PairBack();
        break;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); PaintSettings(dc); EndPaint(h, &ps); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEMOVE: {
        float x = (float)GET_X_LPARAM(lp), y = (float)GET_Y_LPARAM(lp);
        if (g_sDragDelay >= 0) { SettingsDelayAt(x); return 0; }
        if (g_sDragColor) { SettingsColorAt(x); return 0; }
        if (g_sDragPic) { SettingsPicAt(x); return 0; }
        if (g_sDragStep) { SettingsStepAt(x); return 0; }
        if (g_arrDrag) {   // the other screen follows the mouse, snapping to the main screen's nearest side
            float cx = g_arrGrabC.X + (x - g_arrGrab.X), cy = g_arrGrabC.Y + (y - g_arrGrab.Y);
            float mx = (cx - (g_arrRMain.X + g_arrRMain.Width / 2)) / g_arrScale, my = (cy - (g_arrRMain.Y + g_arrRMain.Height / 2)) / g_arrScale;
            float hx = (g_arrMain.wmm + g_arrOther.wmm) / 2, hy = (g_arrMain.hmm + g_arrOther.hmm) / 2;
            if (fabsf(my) / hy > fabsf(mx) / hx) { g_arrSide = my < 0 ? 0 : 2; g_arrOff = mx; } else { g_arrSide = mx > 0 ? 1 : 3; g_arrOff = my; }
            if (fabsf(g_arrOff) < 15) g_arrOff = 0;   // centred, give or take 1.5 cm
            ArrClamp(); g_arrDirty = true; g_arrMsg.clear();
            InvalidateRect(h, nullptr, FALSE); return 0;
        }
        if (g_rtDrag != RT_NONE || g_rtDragDst >= 0) { g_rtMouse = PointF(x, y); InvalidateRect(h, nullptr, FALSE); return 0; }
        if (g_setPage == SP_SOUND) { int ln = SettingsHit(x, y) < 0 ? RtLineAt(x, y) : -1; if (ln != g_rtHoverLine) { g_rtHoverLine = ln; InvalidateRect(h, nullptr, FALSE); } }
        int hv = SettingsHit(x, y);
        if (hv != g_sHover) { g_sHover = hv; InvalidateRect(h, nullptr, FALSE); }
        TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, h, 0}; TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE: g_sHover = -1; InvalidateRect(h, nullptr, FALSE); return 0;
    case WM_LBUTTONDOWN: {
        float x = (float)GET_X_LPARAM(lp), y = (float)GET_Y_LPARAM(lp);
        int hi = SettingsHit(x, y);
        if (g_capture >= 0 && (hi < 0 || g_sItems[hi].kind != SK_HK)) { g_capture = -1; RegisterHotkeys(); }
        if (g_edit && (hi < 0 || (g_sItems[hi].kind != SK_PRENAME && g_sItems[hi].kind != SK_RTDELAY && g_sItems[hi].kind != SK_MS))) CommitRename(true);
        if (hi < 0 && g_setPage == SP_SOUND && g_sddOpen < 0) {   // click a line: that sound stops playing there
            int ln = RtLineAt(x, y);
            if (ln >= 0) {
                RtLine l = g_rtLines[ln];
                if (!RtLineRemovable(l)) { g_rtHoverLine = -1; return 0; }   // Everything else keeps its last speaker
                RtDisconnect(l);
                g_rtHoverLine = -1; SettingsChanged(); return 0;
            }
            if (g_rtSel != RT_NONE || g_rtSelDst >= 0) { g_rtSel = RT_NONE; g_rtSelDst = -1; InvalidateRect(h, nullptr, FALSE); }
        }
        if (g_sddOpen >= 0 && (hi < 0 || (g_sItems[hi].kind != SK_DDBTN && g_sItems[hi].kind != SK_DDOPT && g_sItems[hi].kind != SK_HKADD))) {   // click outside an open list closes it
            g_sddOpen = -1; InvalidateRect(h, nullptr, FALSE); return 0;
        }
        if (hi < 0) { InvalidateRect(h, nullptr, FALSE); return 0; }
        SItem it = g_sItems[hi];
        switch (it.kind) {
        case SK_NAV: g_setPage = it.id; g_setScroll = 0; g_sddOpen = -1; if (it.id == SP_SOUND) { LoadApps(); UpdatePeaks(); } break;
        case SK_THEME:
            if (g_themeMode == it.id) break;
            StartFade();
            g_themeMode = it.id; SaveSettings();
            ApplyStyle(); BuildSettingsTheme(); ApplySettingsStyle(); UpdateTrayIcon(); SettingsChanged();
            break;
        case SK_DDBTN: {
            static const int newBit[6] = {-1, 1, 4, 0, -1, 5};   // dropdown id -> its "NEW" tag
            if (it.id >= 1 && it.id <= 5 && newBit[it.id] >= 0 && !(g_newSeen & (1 << newBit[it.id]))) { g_newSeen |= 1 << newBit[it.id]; SaveSettings(); }
            g_sddOpen = g_sddOpen == it.id ? -1 : it.id; InvalidateRect(h, nullptr, FALSE); return 0;
        }
        case SK_DDOPT: {
            int dd = it.id / 100, k = it.id % 100;
            if (dd == 1) { std::wstring id; if (k > 0 && k - 1 < (int)g_out.size()) id = g_out[k - 1].id; SetCallDevice(id); SaveSettings(); }
            if (dd == 6 && (k == 0 || k - 1 < (int)g_out.size())) {   // (the "not connected" entry keeps it as it is)
                if (k == 0) { g_prefOut.clear(); g_prefOutName.clear(); }
                else { g_prefOut = g_out[k - 1].id; g_prefOutName = g_out[k - 1].name; if (!g_out[k - 1].isDefault && !g_mirror.count(g_prefOut)) ClickOutput(k - 1); }   // chosen: it plays now
                SaveSettings();
            }
            if (dd == 2) AudioRegSet(L"UserDuckingPreference", (DWORD)k);
            if (dd == 3) { g_openOn = k ? 1 : 0; SaveSettings(); }
            if (dd == 4 && k < (int)g_hkAddMap.size()) {   // new shortcut: a row, then wait for its keys
                int a = g_hkAddMap[k]; Shortcut s2{a, L"", {0, 0, false}};
                if (HkParamKind(a) == 1) { int di = DefaultOut(); if (!g_out.empty()) s2.param = OutLabel(g_out[di >= 0 ? di : 0]); }
                if (HkParamKind(a) == 2 && !g_prof.empty()) s2.param = g_prof[0].name;
                if (HkParamKind(a) == 3) { auto io = HkInputOpts(); if (!io.empty()) s2.param = io[0].second; }
                g_sc.push_back(s2); g_capture = (int)g_sc.size() - 1; UnregisterHotkeys(); SaveSettings();
            }
            if (dd >= 10 && dd <= 15 && dd != 12 && dd != 13) { int* v[6] = {&g_fPos, &g_fScreen, nullptr, nullptr, &g_fLayout, &g_fGlow}; *v[dd - 10] = dd == 14 ? k + 1 : dd == 15 ? (k == 2 ? 3 : k >= 3 ? 5 : k) : k; /* (Background: Plain, Rising glow, Pulse, Cover photo) */ if (g_popShown) PopEnd(); SaveSettings(); }
            if (dd == 12) { g_micInd = k == 0 ? 1 : k == 1 ? 2 : k == 2 ? 3 : 0; MicIndSync(true); SaveSettings(); }
            if (dd == 16) { g_offDelay = std::max(0, std::min(6, k)); g_newSeen |= 1 << 6; SaveSettings(); }
            if (dd == 17 || dd == 18) {
                auto names = ScreenNames(); std::wstring v;
                if (dd == 17) v = k == 0 ? L"*" : k == 1 ? L"" : (k - 2 < (int)names.size() ? names[k - 2] : L"");
                else v = k >= 1 && k - 1 < (int)names.size() ? names[k - 1] : L"";
                (dd == 17 ? g_clockScr : g_partyScr) = v; SaveSettings();
            }
            if (dd >= 40 && dd <= 47) {
                int* v[8] = {&g_ckStyle, &g_ckSize, &g_ckBright, &g_ckColour, &g_ckHour, &g_picDim, nullptr, &g_npPos};
                if (dd == 40) g_ckStack = k;
                else if (dd == 46) { if (k >= 9) g_ckDrift = 1; else { g_ckDrift = 0; g_ckPos = k; } }
                else if (dd == 44) g_ckHour = k + 1;
                else if (dd == 43) { g_ckColour = k; if (k == 8) OpenColourPicker(); }
                else *v[dd - 40] = k;
                SaveSettings();
            }
            if (dd == 52 || dd == 53 || dd == 56) PvApply(dd, k);
            if (dd == 49) { g_pipPos = std::max(0, std::min(3, k)); SaveSettings(); }
            if (dd == 31) { g_partyClose = std::max(0, std::min(1, k)); SaveSettings(); }
            if (dd == 21) { g_fPill = k ? 1 : 0; if (g_popShown) PopEnd(); VolCardHide(); SaveSettings(); }
            if (dd == 19) { g_partyLook = std::max(0, std::min(3, k)); SaveSettings(); }
            if (dd == 27) { g_partyCover = k == 0; SaveSettings(); }
            if (dd >= 1000 && dd - 1000 < (int)g_sc.size()) {   // which speaker / profile a shortcut uses
                Shortcut& s2 = g_sc[dd - 1000];
                if (HkParamKind(s2.act) == 1 && k < (int)g_out.size()) s2.param = OutLabel(g_out[k]);
                if (HkParamKind(s2.act) == 2 && k < (int)g_prof.size()) s2.param = g_prof[k].name;
                if (HkParamKind(s2.act) == 3) { auto io = HkInputOpts(); if (k < (int)io.size()) s2.param = io[k].second; }
                SaveSettings();
            }
            g_sddOpen = -1; InvalidateRect(h, nullptr, FALSE); return 0;
        }
        case SK_SWITCH:
            if (it.id == 11) { g_autoSwitch = !g_autoSwitch; g_newSeen |= 1 << 2; }
            else if (it.id == 12) { AudioRegSet(L"AccessibilityMonoMixState", MonoOn() ? 0 : 1); g_newSeen |= 1 << 3; }
            else if (it.id >= 100 && it.id - 100 < (int)g_mons.size()) { int mi = it.id - 100; g_dispStatus = SetHdr(mi, !g_mons[mi].hdr) ? L"" : L"Windows didn't change HDR for this screen"; BrightRequest(true, false); }
            else if (it.id == 1) { g_keepAwake = !g_keepAwake; ApplyKeepAwake(); UpdateTrayTip(); if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE); }
            else if (it.id == 2) SetStartup(!StartupEnabled());
            else if (it.id == 20) { g_popMedia = !g_popMedia; g_newSeen |= 1 << 11; FlyoutKeysSync(); }
            else if (it.id == 21) { g_popNext = !g_popNext; g_newSeen |= 1 << 12; FlyoutKeysSync(); }
            else if (it.id == 22) { g_popLock = !g_popLock; g_newSeen |= 1 << 13; FlyoutKeysSync(); }
            else if (it.id == 24) g_fCentre = !g_fCentre;
            else if (it.id == 34) g_fXfOn = !g_fXfOn;
            else if (it.id == 25) g_fPlayer = !g_fPlayer;
            else if (it.id == 26) { g_rateBat = !g_rateBat; g_newSeen |= 1 << 9; RateBatApply(); }
            else if (it.id == 27) { g_offClock = !g_offClock; g_newSeen |= 1 << 7; }
            else if (it.id == 28) g_partyInfo = !g_partyInfo;
            else if (it.id == 33) g_partyCover = !g_partyCover;
            else if (it.id == 29) { g_offFull = !g_offFull; g_newSeen |= 1 << 14; }
            else if (it.id == 40) g_ckDate = !g_ckDate;
            else if (it.id == 44) g_ckItal = !g_ckItal;
            else if (it.id == 41) g_ckNow = !g_ckNow;
            else if (it.id == 42) g_picFull = !g_picFull;
            else if (it.id == 43) g_picSmall = !g_picSmall;
            else if (it.id == 44) g_ckDrift = g_ckDrift ? 0 : 1;
            else if (it.id == 31) g_partyClose = g_partyClose ? 0 : 1; else if (it.id == 45) g_crashLog = !g_crashLog; else if (it.id == 46) g_diagLog = !g_diagLog;
            else if (it.id == 47) { g_osdReplace = !g_osdReplace; FlyoutKeysSync(); }
            SaveSettings();
            break;
        case SK_LINK:
            if (it.id == 1) ShellExecuteW(nullptr, L"open", L"ms-settings:sound", nullptr, nullptr, SW_SHOWNORMAL);
            else if (it.id == 2) ShellExecuteW(nullptr, L"open", L"ms-settings:display", nullptr, nullptr, SW_SHOWNORMAL);
            else { std::wstring dir = g_iniPath.substr(0, g_iniPath.rfind(L'\\')); ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }
            break;
        case SK_BUTTON:
            if (it.id == 1) { DestroyWindow(g_hwnd); return 0; }
            if (it.id == 3) { g_updStatus = L"Checking\u2026"; CheckForUpdates(); }
            if (it.id == 5) { g_calAsk = false; g_calShow = true; StartAutoSync(); }
            if (it.id == 7) { OneSpeaker(); g_calStatus.clear(); }
            if (it.id == 6) ShellExecuteW(nullptr, L"open", L"https://github.com/" UPDATE_REPO L"/raw/main/dist/Knob.exe", nullptr, nullptr, SW_SHOWNORMAL);
            if (it.id == 4) StartUpdate();
            if (it.id == 20 || it.id == 21) { MediaStart(); g_popTry = true; if (g_popShown) PopEnd(); g_popTry = true; PopShow(it.id == 20 ? POP_MEDIA : POP_NEXT); }
            if (it.id == 22) {   // the next lock key that's switched on, alternating on and off
                static int tk = -1; for (int n = 0; n < 5; n++) { tk = (tk + 1) % 5; if (g_lkKeys & (1 << tk)) break; }
                if (g_lkKeys & (1 << tk)) { bool was = g_lockPop[tk]; g_lockPop[tk] = !was; bool keep = g_popLock; g_popLock = true; PopLockKey(tk, !was); g_popLock = keep; }
            }
            if (it.id >= 50 && it.id <= 65) {   // the clock screen's buttons
                auto pick = [&](std::wstring& dst, bool& on, const wchar_t* title) {
                    wchar_t f[MAX_PATH] = {}; OPENFILENAMEW of = {sizeof(of)};
                    of.hwndOwner = h; of.lpstrFilter = L"Pictures\0*.jpg;*.jpeg;*.png;*.bmp;*.gif;*.tif;*.tiff\0All files\0*.*\0"; of.lpstrFile = f; of.nMaxFile = MAX_PATH;
                    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR; of.lpstrTitle = title;
                    if (GetOpenFileNameW(&of)) { dst = f; on = true; }
                };
                switch (it.id) {
                case 59: pick(g_picFile, g_picFull, L"Background picture for the black screen"); break;
                case 61: g_picFile.clear(); g_picFull = false; break;
                case 63: pick(g_picFile2, g_picSmall, L"PiP picture for the black screen"); break;
                case 65: g_picFile2.clear(); g_picSmall = false; break;
                }
                SaveSettings();
            }
            if (it.id == 42) PvOpen(0);
            if (it.id == 123) ShellExecuteW(nullptr, L"open", L"ms-settings:nightlight", nullptr, nullptr, SW_SHOWNORMAL);   // Windows' Night light settings
            if (it.id == 122) PartyStart();   // Settings: start the Party screen now
            if (it.id == 70) ReportProblem();
            if (it.id == 66 || it.id == 67) { if (!g_pvPanel) PvOpen(0); PvEditSet(it.id == 67 ? 2 : 1); }
            if (it.id == 87) { InterlockedExchange(&g_bProbeReq, 1); SetEvent(g_bEvent); g_dispStatus = L"Testing the monitors, this takes a few seconds…"; }
            if (it.id == 86) { std::wstring f = DdcFile(L"knob-log.txt"); ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + f + L"\"").c_str(), nullptr, SW_SHOWNORMAL); }
            if (it.id == 89 || (it.id >= 90 && it.id < 120)) {
                EnterCriticalSection(&g_bcs);
                if (it.id == 89) g_sendOnly.clear();
                else { auto q = g_sendOnly.begin(); std::advance(q, std::min<size_t>(it.id - 90, g_sendOnly.size() - 1)); if (!g_sendOnly.empty()) g_sendOnly.erase(q); }
                LeaveCriticalSection(&g_bcs);
                SaveSettings(); BrightRequest(true, false);
            }
            if (it.id == 30) PvOpen(1);
            if (it.id == 31) { g_arrOff = 0; g_arrDirty = true; g_arrMsg.clear(); }
            if (it.id == 32) { g_arrMsg = ArrApply() ? L"Done \u00B7 Windows has the new arrangement" : L"Windows didn't take the new arrangement"; BrightRequest(true, false); }
            if (it.id == 2 && MessageBoxW(h, L"Reset all Knob settings to their defaults? Knob will restart.", APP_NAME, MB_YESNO | MB_ICONQUESTION) == IDYES) {
                g_noSave = true; DeleteFileW(g_iniPath.c_str()); g_restartAfterExit = true;
                DestroyWindow(g_hwnd); return 0;
            }
            break;
        case SK_STYLE: if (g_style == it.id) break; g_style = it.id; SaveSettings(); ApplyStyle(); BuildSettingsTheme(); ApplySettingsStyle();
            g_fadeFly.on = false; g_fadeFly.last.clear(); if (g_visible) { InvalidateRect(g_hwnd, nullptr, FALSE); UpdateWindow(g_hwnd); } break;
        case SK_SWATCH: break;
        case SK_ACCMODE: if (g_accentId == it.id) break; StartFade(); g_accentId = it.id; SaveSettings(); LoadTheme(); BuildSettingsTheme(); UpdateTrayIcon(); SettingsChanged(); break;
        case SK_COLOR: g_sDragColor = it.id + 1; SetCapture(h); SettingsColorAt(x); return 0;
        case SK_HK: g_capture = it.id; UnregisterHotkeys(); break;
        case SK_STEP: g_step = it.id; SaveSettings(); break;
        case SK_RESETHK: g_sc.clear(); RegisterHotkeys(); SaveSettings(); break;
        case SK_PAPPLY: ApplyProfile(it.id); break;
        case SK_PUPDATE: SaveProfile(it.id); break;
        case SK_PRENAME: StartRename(it.id); return 0;
        case SK_PDELETE: if (it.id < (int)g_prof.size()) { g_prof.erase(g_prof.begin() + it.id); SaveSettings(); } break;
        case SK_PNEW:
            if ((int)g_prof.size() < MAX_PROFILES) {
                g_prof.push_back({L"Profile " + std::to_wstring(g_prof.size() + 1), {}});
                SaveProfile((int)g_prof.size() - 1);
                StartRename((int)g_prof.size() - 1);
                return 0;
            }
            break;
        case SK_DELAY: g_sDragDelay = it.id; SetCapture(h); SettingsDelayAt(x); return 0;
        case SK_HKDEL: if (it.id < (int)g_sc.size()) { UnregisterHotkeys(); g_sc.erase(g_sc.begin() + it.id); g_capture = -1; RegisterHotkeys(); SaveSettings(); } break;
        case SK_HKADD: g_sddOpen = g_sddOpen == 4 ? -1 : 4; InvalidateRect(h, nullptr, FALSE); return 0;
        case SK_PICSL: g_sDragPic = true; SetCapture(h); SettingsPicAt(x); return 0;
        case SK_STEPSL: g_sDragStep = it.id; SetCapture(h); SettingsStepAt(x); return 0;
        case SK_ARR: {   // pick up the other screen
            g_arrDrag = true; g_arrGrab = PointF(x, y);
            g_arrGrabC = PointF(g_arrROther.X + g_arrROther.Width / 2, g_arrROther.Y + g_arrROther.Height / 2);
            SetCapture(h); InvalidateRect(h, nullptr, FALSE); return 0;
        }
        case SK_ARRVIEW: g_arrPix = it.id == 1; break;
        case SK_CHIP: g_lkKeys ^= 1 << it.id; SaveSettings(); break;
        case SK_FLYCHIP: {   // the same as the switches these chips replaced
            if (it.id == 0) { g_popMedia = !g_popMedia; g_newSeen |= 1 << 11; }
            else if (it.id == 1) { g_popNext = !g_popNext; g_newSeen |= 1 << 12; }
            else { g_popLock = !g_popLock; g_newSeen |= 1 << 13; }
            FlyoutKeysSync(); SaveSettings(); break;
        }
        case SK_MS: StartMsEdit(it.id); return 0;
        case SK_RTSRC: g_rtSel = it.id; g_rtSelDst = -1; g_rtDrag = it.id; g_rtMouse = PointF(x, y); SetCapture(h); InvalidateRect(h, nullptr, FALSE); return 0;
        case SK_RTDST:   // a speaker: select it (its sounds light up), or drag from it to a sound
            g_rtSelDst = it.id; g_rtSel = RT_NONE; g_rtDragDst = it.id; g_rtMouse = PointF(x, y); SetCapture(h); InvalidateRect(h, nullptr, FALSE); return 0;
        case SK_RTDELAY: StartDelayEdit(it.id); return 0;
        }
        SettingsChanged();
        return 0;
    }
    case WM_LBUTTONUP:
        if (g_rtDrag != RT_NONE) {   // dropped on a speaker: that sound plays there too
            int src = g_rtDrag; g_rtDrag = RT_NONE; ReleaseCapture();
            float x = (float)GET_X_LPARAM(lp), y = (float)GET_Y_LPARAM(lp);
            for (auto& kv : g_rtDst) { RectF r = kv.second; if (InRect(RectF(r.X - S(30), r.Y, r.Width + S(30), r.Height), x, y)) { RtConnect(src, kv.first); break; } }
            SettingsChanged(); return 0;
        }
        if (g_rtDragDst >= 0) {   // dragged from a speaker onto a sound: the same line, drawn the other way
            int dst = g_rtDragDst; g_rtDragDst = -1; ReleaseCapture();
            float x = (float)GET_X_LPARAM(lp), y = (float)GET_Y_LPARAM(lp);
            for (auto& kv : g_rtSrc) { RectF r = kv.second; if (InRect(RectF(r.X, r.Y, r.Width + S(30), r.Height), x, y)) { RtConnect(kv.first, dst); break; } }
            SettingsChanged(); return 0;
        }
        if (g_sDragDelay >= 0) { g_sDragDelay = -1; ReleaseCapture(); SaveSettings(); RestartRouter(); SettingsChanged(); }
        if (g_sDragColor) { g_sDragColor = 0; ReleaseCapture(); SaveSettings(); UpdateTrayIcon(); SettingsChanged(); }
        if (g_sDragPic) { g_sDragPic = false; ReleaseCapture(); SaveSettings(); SettingsChanged(); }
        if (g_sDragStep) { g_sDragStep = 0; ReleaseCapture(); SaveSettings(); SettingsChanged(); }
        if (g_arrDrag) { g_arrDrag = false; ReleaseCapture(); InvalidateRect(h, nullptr, FALSE); }
        return 0;
    case WM_MOUSEWHEEL:
        if (g_sddOpen >= 0) {   // a list is open: the wheel moves the list (if it scrolls), never the page behind it
            POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}; ScreenToClient(h, &pt);
            if (g_sddMax > 0 && g_sddRect.Contains((float)pt.x, (float)pt.y)) {
                g_sddScroll = std::max(0.f, std::min(g_sddMax, g_sddScroll - GET_WHEEL_DELTA_WPARAM(wp) / 120.f * S(64)));
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        }
        SetPageScroll(g_setScroll - GET_WHEEL_DELTA_WPARAM(wp) / 120.f * S(60));
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_SYSKEYDOWN:
    case WM_KEYDOWN:
        if (HandleCaptureKey((UINT)wp)) { InvalidateRect(h, nullptr, FALSE); return 0; }
        if (msg == WM_KEYDOWN && wp == VK_ESCAPE) { if (g_pvPanel) PvClose(); else DestroyWindow(h); return 0; }   // Esc ends the preview first, then Settings
        break;
    case WM_COMMAND:
        if (HIWORD(wp) == EN_KILLFOCUS && g_edit && (HWND)lp == g_edit) CommitRename(true);
        return 0;
    case WM_APP_STARTEDIT: StartRename((int)wp); return 0;
    case WM_CTLCOLOREDIT: {
        HDC dc = (HDC)wp;
        COLORREF bg = g_editMs >= 0 ? (g_setTheme.dark ? RGB(69, 69, 69) : RGB(228, 228, 228)) : g_setTheme.dark ? RGB(43, 43, 43) : RGB(251, 251, 251);   // the ms box is a shade lighter than its card
        SetTextColor(dc, g_setTheme.dark ? RGB(255, 255, 255) : RGB(26, 26, 26));
        SetBkColor(dc, bg);
        if (g_editBrush) DeleteObject(g_editBrush);
        g_editBrush = CreateSolidBrush(bg);
        return (LRESULT)g_editBrush;
    }
    case WM_DPICHANGED: {
        ApplyDpi(HIWORD(wp));
        RECT* r = (RECT*)lp;
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY:
        g_rtDrag = RT_NONE; g_rtSel = RT_NONE; g_rtDragDst = -1; g_rtSelDst = -1;
        if (g_capture >= 0) { g_capture = -1; RegisterHotkeys(); }
        if (g_edit) CommitRename(true);
        g_set = nullptr;
        g_capAnim = false; g_capCur = 0xFFFFFFFF;
        CanvasFree(g_cvSet); FadeFree(g_fadeSet);   // Settings closed: its frame buffers aren't needed
        if (!g_visible && !g_pairHidden) FreeApps();   // the routing board's app list
        if (g_pairHidden) { g_pairHidden = false; HideFlyout(); }   // it was tucked away: close it properly
        else if (g_visible) PostMessageW(g_hwnd, WM_APP_FOCUSPANEL, 0, 0);   // quick flyout again: on top and focused (after Settings is gone) so it closes when you click away
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static void OpenSettings(int page, bool newProfile) {
    int editIdx = -1;
    if (newProfile && (int)g_prof.size() < MAX_PROFILES) {
        g_prof.push_back({L"Profile " + std::to_wstring(g_prof.size() + 1), {}});
        SaveProfile((int)g_prof.size() - 1);
        editIdx = (int)g_prof.size() - 1;
        page = SP_DISPLAY;
    }
    BuildSettingsTheme();
    if (!g_set) {
        HMONITOR hm = g_visible ? MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTONEAREST) : PanelMonitor();   // next to the panel
        UINT dx = 96, dy = 96; GetDpiForMonitor(hm, MDT_EFFECTIVE_DPI, &dx, &dy);
        ApplyDpi((int)dx);
        MONITORINFO mi = {sizeof(mi)}; GetMonitorInfoW(hm, &mi);
        DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;   // fixed size, close button only
        // roomy by default (960 x 720), shrinking only as far as needed to fit beside the panel on smaller screens
        RECT pad = {0, 0, 0, 0}; AdjustWindowRectExForDpi(&pad, style, FALSE, 0, dx);
        int availW = (mi.rcWork.right - mi.rcWork.left) - (int)S(LW + 36) - (pad.right - pad.left);
        int availH = (mi.rcWork.bottom - mi.rcWork.top) - (int)S(24) - (pad.bottom - pad.top);
        RECT r = {0, 0, (LONG)std::max((int)S(820), std::min((int)S(960), availW)), (LONG)std::max((int)S(600), std::min((int)S(720), availH))};
        AdjustWindowRectExForDpi(&r, style, FALSE, 0, dx);
        int w = r.right - r.left, hgt = r.bottom - r.top;
        int x = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - w) / 2, y = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - hgt) / 2;
        if (g_visible) {   // sit to the left of the open panel instead of under it
            RECT fr; GetWindowRect(g_hwnd, &fr);
            if (x + w > fr.left - (int)S(12)) x = std::max((int)mi.rcWork.left, (int)fr.left - (int)S(12) - w);
            y = std::max((int)mi.rcWork.top, (int)fr.bottom - hgt);
        }
        g_set = CreateWindowExW(0, L"KnobSettings", L"Knob Settings", style, x, y, w, hgt, nullptr, nullptr, g_inst, nullptr);
        if (!g_set) return;
        ApplySettingsStyle();
        // title bar shows the plain mixer mark in the text colour, like the panel's footer
        static HICON titleIcon = nullptr;
        if (titleIcon) DestroyIcon(titleIcon);
        titleIcon = MakeGlyphIcon(g_setTheme.dark ? Color(255, 255, 255, 255) : Color(255, 28, 28, 28), GetSystemMetricsForDpi(SM_CXSMICON, dx));
        SendMessageW(g_set, WM_SETICON, ICON_SMALL, (LPARAM)titleIcon);
    }
    g_setPage = page; g_setScroll = 0;
    SetTimer(g_set, 78, 500, nullptr);
    if (page == SP_SOUND) { LoadApps(); UpdatePeaks(); }
    ShowWindow(g_set, IsIconic(g_set) ? SW_RESTORE : SW_SHOW);
    if (g_visible) PairShow(false);   // the panel stops being always-on-top while Settings is open
    SetForegroundWindow(g_set);
    InvalidateRect(g_set, nullptr, FALSE);
    if (editIdx >= 0) PostMessageW(g_set, WM_APP_STARTEDIT, editIdx, 0);
}

// ---------------------------------------------------------------- window proc
static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TASKBARCREATED && WM_TASKBARCREATED) { TrayAdd(); UpdateTrayTip(); g_osdParked = false; g_osdIsland = nullptr; g_osdParkTries = 0; SetTimer(h, TIMER_OSDPARK, 1500, nullptr); return 0; }   // Explorer restarted: a new bar to park, once it's there
    switch (msg) {
    case WM_APP_TRAY: {
        UINT ev = LOWORD(lp);
        if (ev == NIN_SELECT || ev == NIN_KEYSELECT) {
            if (g_set && (g_visible || g_pairHidden)) PairShow(true);   // Settings is open: bring the pair forward
            else if (g_visible) HideFlyout();
            else if (GetTickCount() - g_hideTick > 300) ShowFlyout();
        } else if (ev == WM_CONTEXTMENU) { HideFlyout(); ShowTrayMenu(); }
        else if (ev == WM_MBUTTONUP) TrayMuteToggle();
        return 0;
    }
    case WM_APP_SHOW: ShowFlyout(); return 0;
    case WM_APP_VERSION: return ParseVer(APP_VERSION);
    case WM_APP_UPDINFO: {
        g_updChecking = false;
        if (wp == 1) {
            g_updState = UPD_FAILED;
            std::wstring* e = (std::wstring*)lp;
            g_updStatus = L"Update failed: " + (e ? *e : std::wstring(L"unknown reason"));
            delete e;
            lp = 0;
        }
        else if (wp == 2) { g_updState = UPD_NONE; g_updStatus = L"No build on GitHub yet \u00B7 you're up to date"; }
        else if (UpdInfo* u = (UpdInfo*)lp) {
            if (ParseVer(u->version) > ParseVer(APP_VERSION)) {
                g_updVersion = u->version[0] == L'v' ? u->version.substr(1) : u->version; g_updUrl = u->url;
                if (g_updState != UPD_DOWNLOADING) g_updState = UPD_AVAILABLE;
                g_updStatus = L"Version " + g_updVersion + L" is available";
            } else { g_updState = UPD_NONE; g_updStatus = L"You have the latest version"; }
            delete u;
        } else g_updStatus = L"Couldn't reach GitHub";
        if (g_visible) InvalidateRect(h, nullptr, FALSE);
        if (g_set) InvalidateRect(g_set, nullptr, FALSE);
        return 0;
    }
    case WM_APP_CALCHIRP: g_calK = (int)wp; if (g_visible) InvalidateRect(h, nullptr, FALSE); if (g_set) InvalidateRect(g_set, nullptr, FALSE); return 0;
    case WM_APP_CALHEARD: if ((int)wp < (int)g_calIds.size()) g_calHeard[g_calIds[wp]] = (int)lp; if (g_visible) InvalidateRect(h, nullptr, FALSE); return 0;
    case WM_APP_BUDS: {   // news from the earbuds' thread (only the latest talk counts)
        BudsMsg* m = (BudsMsg*)lp;
        if (m && (LONG)wp == g_budsGen) {
            if (m->what & 4) { g_budsLive = true; BudsPut(0xC001); BudsPut(0xF001); BudsPut(0xC007); BudsPut(0xC01E, {3}); BudsWinRefresh(); }   // hello, then battery and noise control; the rest when the window opens
            if (m->what & 8) { g_budsLive = false; g_budsRunning = false; g_buds = BudsState(); g_budsQ.clear(); BudsWinRefresh(true); }
            if (m->what & 1) BudsTake(m->cmd, m->pay);
            if (g_visible) InvalidateRect(h, nullptr, FALSE);
        }
        delete m;
        return 0;
    }
    case WM_APP_RM: {   // the same from the realme speaker
        BudsMsg* m = (BudsMsg*)lp;
        if (m && (LONG)wp == g_rmGen) {
            if (m->what & 4) { RmPut(0x0100); RmPut(0x0103); }   // hello: what can you do; the rest follows its answer
            if (m->what & 8) { if (!g_rmLive) g_rmNo = g_rmAddr; g_rmLive = g_rmRunning = false; g_rm = RmState(); g_rmQ.clear(); BudsWinRefresh(true); }
            if (m->what & 1) RmTake(m->cmd, m->pay);
            if (g_visible) InvalidateRect(h, nullptr, FALSE);
        }
        delete m; return 0;
    }
    case WM_APP_BTDONE: {   // a Connect or Disconnect request went out: it worked when the device shows up or goes away (BtBusyCheck)
        BtJob* j = (BtJob*)lp;
        if (j) {
            auto it = g_btBusy.find(j->cont);
            if (it != g_btBusy.end() && !wp) { it->second.state = -1; it->second.tEnd = GetTickCount(); }   // the driver took none of it
            delete j;
        }
        if (!g_btBusy.empty()) SetTimer(h, TIMER_BTCONN, 1000, nullptr);
        if (g_visible) InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_APP_OSDSHOWN:   // Windows tried to show its parked bar: a brightness change waiting for it was a key
        g_osdBarT = GetTickCount();
        if (!g_osdHookSeen) { g_osdHookSeen = true; LogLine(L"APP", L"Windows' parked bar seen on a key press: brightness cards only for keys from now on"); }
        if (g_hasInternal && g_osdReplace && (g_intPct == 0 || g_intPct >= 100)) SetTimer(h, TIMER_BRIEND, 220, nullptr);   // at 0 or 100 a brightness key changes nothing: no event, only this
        if (g_briPendPct >= 0 && GetTickCount() - g_briPendT <= 450) { int p = g_briPendPct; g_briPendPct = -1; KillTimer(h, TIMER_BRIWAIT); KLog(L"FLY", L"brightness changed (bar came after) -> brightness card"); PopLevel(true, p, false, g_briPendName); }
        return 0;
    case WM_APP_DDCREPORT: {
        g_dispStatus = L"";
        std::wstring f = DdcFile(L"ddc-report.txt");
        ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + f + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
        return 0;
    }
    case WM_APP_DDCTRY:
        if (g_tryPhase == 1) { g_tryPhase = lp ? 2 : 3; if (g_visible) InvalidateRect(h, nullptr, FALSE); }
        return 0;
    case WM_APP_ROUTERSFREE: RoutersFree((int)wp); return 0;   // old copies of the sound are gone: the new ones start
    case WM_APP_CALDONE: {
        CalResult* r = (CalResult*)lp;
        CopyWarnClear();   // measured again: the "run Auto sync again" lines go
        InterlockedExchange(&g_calibrating, 0);
        if (r && r->status == L"Stopped") { g_calShow = false; g_calStatus.clear(); delete r; r = nullptr; g_calPass = 0; g_calRefineRun = false; }
        if (r) {
            for (auto& d : r->delays) { g_delay[d.first] = d.second; g_delayMeasured[d.first] = d.second; }
            if (!(g_calRefineRun && r->delays.empty())) g_calStatus = r->status;   // a check pass that found nothing keeps the first result
            g_calMissed.clear(); for (auto& id : r->missed) g_calMissed.insert(id);
            if (!r->delays.empty()) SaveSettings();
            int di = DefaultOut();
            if (!r->swapTo.empty() && di >= 0) {   // slowest speaker becomes the main output; the old main becomes a copy
                std::wstring oldMain = g_out[di].id;
                g_mirror.erase(r->swapTo);
                g_mirror.insert(oldMain);
                g_delay[oldMain] = 0;
                SetDefaultDevice(r->swapTo);
                LoadEndpoints(eRender, g_out);
                SaveSettings();
                g_calPass = 1;
                SetTimer(h, TIMER_CALRETRY, 2500, nullptr);
            } else {
                g_calPass = 0;
                if (!g_calRefineRun && !r->delays.empty()) { g_calRefineRun = true; g_calPass = 2; SetTimer(h, TIMER_CALRETRY, 2500, nullptr); }   // measure once more with the new delays in place
                else g_calRefineRun = false;
            }
            delete r;
        }
        g_routerPending = false; RestartRouter();   // apply the new delays (and any device change that waited)
        if (g_calPass) InterlockedExchange(&g_calibrating, 1);   // stay busy until the second run starts
        else CalMuteOthers(false);   // all done: everyone's sound comes back
        if (g_visible) InvalidateRect(h, nullptr, FALSE);
        if (g_set) InvalidateRect(g_set, nullptr, FALSE);
        return 0;
    }
    case WM_APP_MEDIA: MediaApply((MediaSnap*)lp); if (g_party) PartyInfoBitmap(); return 0;
    case WM_APP_TRAYWHEEL: TrayWheel((int)(INT_PTR)wp); return 0;   // from the input thread: a wheel turn over the tray icon
    case WM_APP_FLYKEY: FlyoutKey((USHORT)wp); return 0;              // from the input thread: a key the flyouts use
    case WM_APP_FOCUSPANEL:
        if (g_visible && !g_set) { SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); ForceForeground(h); PopRaise(); }
        return 0;
    case WM_ENDSESSION: if (wp) { OsdUnpark(); SaveSettings(); RunFlagEnd(); } return 0;   // Windows is shutting down or signing out: that is a clean end, not a crash
    case WM_APP_QUIT: DestroyWindow(h); return 0;
    case WM_APP_VOLCHANGED:   // first only the main speaker (for the card); everything else 50 ms after the last change, once
        InterlockedExchange(&g_volPending, 0);
        { int di = DefaultOut(); if (di >= 0 && g_out[di].vol) { g_out[di].vol->GetMasterVolumeLevelScalar(&g_out[di].level); g_out[di].vol->GetMute(&g_out[di].mute); } }
        {   // the main speaker's volume or mute really changed (not just a refresh): the media flyout shows it, before anything else is updated
            int di = DefaultOut();
            int sig = di < 0 ? -1 : (int)lround(g_out[di].level * 100) * 2 + (g_out[di].mute ? 1 : 0);
            if (g_volSig >= 0 && sig >= 0 && sig != g_volSig) { g_volEarly = GetTickCount() - g_startTick <= 5000; PopVolumeChanged(); g_volEarly = false; }   // in Knob's first seconds: the card, not the media flyout
            g_volSig = sig;
        }
        SetTimer(h, TIMER_VOLREST, 50, nullptr);
        return 0;
    case WM_HOTKEY: if (wp >= 100 && (int)wp < 100 + (int)g_sc.size()) RunHotkey(g_sc[wp - 100].act, g_sc[wp - 100].param); return 0;
    case WM_APP_AUDIOCHANGED: SetTimer(h, TIMER_AUDIODEBOUNCE, 200, nullptr); return 0;
    case WM_APP_BRIKEY: {   // the built-in screen's brightness changed (its keys, Windows' slider, or Knob)
        g_briEvtT = GetTickCount();
        int b = std::max(0, std::min(100, (int)wp)), ii = -1;
        for (int i = 0; i < (int)g_mons.size(); i++) if (g_mons[i].internal) { ii = i; break; }
        if (ii < 0) {   // the monitor list isn't there yet (Knob just started): the card shows with the level the event carries
            if (!g_hasInternal) return 0;
            int prev0 = g_intPct; g_intPct = b;
            if (g_lvlDrag || BriIsOwn(b) || !(g_popMedia || g_osdReplace)) return 0;
            if (prev0 == b && !(g_popShown && g_popKind == POP_LVL && g_popLvlBri)) return 0;
            BriCardMaybe(b, L"");
            return 0;
        }
        g_intPct = b;
        int prev = g_mons[ii].pct;
        bool moved = prev != b; g_mons[ii].pct = b;
        if (g_visible) InvalidateRect(h, nullptr, FALSE);   // the panel's slider follows; the card still shows (the keys aren't the panel)
        if (g_lvlDrag) return 0;
        if (BriIsOwn(b) || !(g_popMedia || g_osdReplace)) return 0;   // a level Knob set itself (a shortcut shows its own card)
        if (!moved && !(g_popShown && g_popKind == POP_LVL && g_popLvlBri)) return 0;
        // the level is exactly what Windows set: the key's step and repeat speed are Windows' own, Knob only shows it
        BriCardMaybe(b, L"");   // the brightness keys are the laptop's own: always its built-in screen, so no name on the card
        return 0;
    }
    case WM_APP_MONITORS: {
        if (!g_demo) CountScreens();
        MonMsg* m = (MonMsg*)lp;
        if (g_demo) {   // the design's two screens
            m->mons.clear();
            MonUI a; a.rc = {0, 0, 1920, 1200}; a.name = L"Built-in display"; a.detail = L"Laptop panel"; a.pct = 62; a.ok = true; a.internal = true; a.hdrOk = true; a.rates = {60, 120}; a.rate = 120; a.gdi = L"\\\\.\\DISPLAY1";
            MonUI b; b.rc = {-320, -1440, 2240, 0}; b.name = L"DELL G2724D"; b.detail = L"DisplayPort"; b.pct = 100; b.con = 50; b.ok = true; b.hasCon = true; b.hdrOk = true; b.rates = {60, 120, 144, 165}; b.rate = 165;
            b.inputs = {15, 17, 18}; b.input = 15; b.gdi = L"\\\\.\\DISPLAY2";
            m->mons.push_back(a); m->mons.push_back(b);
        }
        bool draggingMon = g_dragEl >= 0 && g_dragEl < (int)g_els.size() && (g_els[g_dragEl].k == E_MONB || g_els[g_dragEl].k == E_MONC);
        static bool partialSeen = false, partialHad = false; static std::set<std::wstring> partialBefore;   // the list as it was before a partial one
        if (m->partial) {   // the built-in screen's part of a fresh look: show it now; the rest (restoring levels, retries) waits for the full list
            if (!partialSeen) { partialSeen = true; partialHad = g_monsLoaded; partialBefore.clear(); for (auto& x : g_mons) partialBefore.insert(x.name); }
            if (!draggingMon) {
                g_mons = m->mons; g_monGen = m->gen; g_monsLoaded = true;
                for (auto& u : g_mons) if (u.internal && u.ok) g_intPct = u.pct;
                BriWatchSync();
                if (g_visible) InvalidateRect(h, nullptr, FALSE);
            }
            delete m;
            return 0;
        }
        if (m->fromEnum || !draggingMon) {
            std::set<std::wstring> before;
            for (auto& x : g_mons) before.insert(x.name);
            bool hadList = g_monsLoaded;
            if (partialSeen && m->fromEnum) { partialSeen = false; before = partialBefore; hadList = partialHad; }
            g_mons = m->mons; g_monGen = m->gen; g_monsLoaded = true;
            for (auto& u : g_mons) if (u.internal && u.ok) g_intPct = u.pct;
            BriWatchSync();   // a built-in screen: its brightness keys can show the card
            auto failing = [](const MonUI& u) { return !u.ok && !u.internal && u.cloneOf < 0 && u.state != ST_OK && u.state != ST_SENDONLY; };
            for (auto& u : g_mons) if (u.sendOnly) { auto lm = g_lastMon.find(u.name); u.pct = lm != g_lastMon.end() && lm->second.first >= 0 ? lm->second.first : 50; }
            if (g_ddcArm && m->fromEnum) {   // first look after a display change or wake: give a slow hub two more chances
                g_ddcArm = false;
                if (std::any_of(g_mons.begin(), g_mons.end(), failing)) { g_ddcWait = true; g_ddcStep = 0; SetTimer(h, TIMER_DDCRECHECK, 2000, nullptr); }
            }
            if (g_ddcWait) {
                if (!std::any_of(g_mons.begin(), g_mons.end(), failing) || g_ddcStep >= 2) { g_ddcWait = false; KillTimer(h, TIMER_DDCRECHECK); }
                else for (auto& u : g_mons) if (failing(u) && u.canTry) u.state = ST_CHECKING;
            }
            if (g_ddcDirty) { g_ddcDirty = false; SaveSettings(); }
            if (m->fromEnum && !g_brightOwed.empty() && g_blackWnds.empty())   // a monitor that slept through the end of the black screen gets its brightness now
                for (int i = 0; i < (int)g_mons.size(); i++) { auto it = g_brightOwed.find(g_mons[i].name); if (it == g_brightOwed.end() || !g_mons[i].ok) continue; g_mons[i].pct = it->second; MonSet(i, 0, it->second); g_brightOwed.erase(it); }
            if (m->fromEnum && g_wakeAgainN <= 0 && !g_wakeAgain.empty() && g_blackWnds.empty()) {   // a monitor Knob switched off and that never said it's on: it reappeared, so ask again until it does
                KLog(L"OFF", L"a monitor reappeared: switching on again the ones not on yet");
                g_wakeAgainN = 15; SetTimer(g_hwnd, TIMER_WAKEAGAIN, 2000, nullptr);
                for (auto& n : g_wakeAgain) for (int i = 0; i < (int)g_mons.size(); i++) if (g_mons[i].name == n) SetMonitorPower(i, true);
            }
            if (m->fromEnum && hadList) {   // a monitor that just (re)appeared gets its last brightness/contrast back (always: there's no reason not to)
                for (int i = 0; i < (int)g_mons.size(); i++) {
                    if (!g_mons[i].ok || (!g_restoreAllNext && before.count(g_mons[i].name))) continue;
                    if (!g_blackWnds.empty() && std::any_of(g_blackPrev.begin(), g_blackPrev.end(), [&](const std::pair<std::wstring, int>& b) { return b.first == g_mons[i].name; })) continue;   // still behind the black: it stays dark until you're back
                    auto it = g_lastMon.find(g_mons[i].name);
                    if (it == g_lastMon.end()) continue;
                    if (it->second.first >= 0 && (g_mons[i].sendOnly || it->second.first != g_mons[i].pct)) { g_mons[i].pct = it->second.first; MonSet(i, 0, it->second.first); }
                    if (g_mons[i].hasCon && it->second.second >= 0 && it->second.second != g_mons[i].con) { g_mons[i].con = it->second.second; MonSet(i, 1, it->second.second); }
                }
            }
            if (m->fromEnum) { g_restoreAllNext = false; ApplyDim(); }
            if (g_ddOpen >= (int)g_mons.size()) g_ddOpen = -1;
            if (g_visible) InvalidateRect(h, nullptr, FALSE);
        }
        delete m;
        return 0;
    }
    case WM_TIMER:
        if (wp == TIMER_POP) {
            bool still = g_animating; g_animating = false;
            if (!still) { KillTimer(h, TIMER_POP); return 0; }
            if (g_visible) InvalidateRect(h, nullptr, FALSE);
            if (g_set) InvalidateRect(g_set, nullptr, FALSE);
            return 0;
        }
        if (wp == TIMER_DELAYAPPLY) { KillTimer(h, TIMER_DELAYAPPLY); RestartRouter(); return 0; }
        if (wp == TIMER_FADE) {
            if (g_visible) InvalidateRect(h, nullptr, FALSE);
            if (g_set) InvalidateRect(g_set, nullptr, FALSE);
            if (!g_fadeFly.on && !g_fadeSet.on) KillTimer(h, TIMER_FADE);
            return 0;
        }
        if (wp == TIMER_BTCONN) { BtBusyCheck(); return 0; }
        if (wp == TIMER_BUDSQ) { BudsPump(); return 0; }
        if (wp == TIMER_AUDIODEBOUNCE) {
            KillTimer(h, TIMER_AUDIODEBOUNCE);
            if (g_dragEl >= 0) { SetTimer(h, TIMER_AUDIODEBOUNCE, 300, nullptr); return 0; }
            LoadEndpoints(eRender, g_out);
            LoadEndpoints(eCapture, g_in);
            AutoSwitchCheck();
            BattWatch();
            BudsSync();
            if (!g_btBusy.empty() || !g_btOff.cont.empty()) BtBusyCheck();
            if (g_visible && g_tab == T_APPS) LoadApps();
            RestartRouter();
            UpdateTrayTip();
            if (g_visible) InvalidateRect(h, nullptr, FALSE);
        } else if (wp == TIMER_FOCUSWATCH) {
            if (!g_visible || g_set || g_pairHidden) return 0;   // with Settings open the two windows follow the pair rules instead
            HWND fg = GetForegroundWindow();
            if (!fg) return 0;   // Windows is switching windows
            DWORD pid = 0; GetWindowThreadProcessId(fg, &pid);
            if (fg == h) { g_hadFocus = true; return 0; }
            if (pid == GetCurrentProcessId()) return 0;   // one of Knob's own windows
            DWORD age = GetTickCount() - g_shownTick;
            if (g_hadFocus) HideFlyout();   // it was in front and another app took over
            else if (age > 400 && !g_focusRetried) { g_focusRetried = true; ForceForeground(h); }   // never got focus: one more try
            else if (age > 2000) HideFlyout();
            return 0;
        } else if (wp == TIMER_REFRESH && g_visible && g_dragEl < 0) {
            RefreshEndpointLevels(g_out);
            RefreshEndpointLevels(g_in);
            if (g_tab == T_APPS || g_tab == T_SOUND) { LoadApps(); UpdatePeaks(); }
            static int tick = 0;
            if (g_tab == T_DISPLAY && ++tick % 4 == 0) BrightRequest(false, true);   // picks up changes made with monitor buttons / laptop keys
            InvalidateRect(h, nullptr, FALSE);
        } else if (wp == TIMER_ANIM && g_visible && g_tab == T_APPS) {
            static bool wasAny = true;
            bool any = UpdatePeaks();
            if (any || wasAny) InvalidateRect(h, nullptr, FALSE);
            wasAny = any;
        } else if (wp == TIMER_IDENT) {
            KillTimer(h, TIMER_IDENT);
            CloseIdentify();
        } else if (wp == TIMER_WAKEAGAIN) {   // "on" again to monitors Knob switched off, until each says it's on; one still not on after this keeps getting it whenever it reappears
            std::vector<std::wstring> left;
            for (auto& n : g_wakeAgain) {
                EnterCriticalSection(&g_bcs); auto it = g_pwrSeen.find(n); bool on = it != g_pwrSeen.end() && it->second == 1; LeaveCriticalSection(&g_bcs);
                if (on) { KLog(L"OFF", L"%s is on again", n.c_str()); continue; }
                left.push_back(n);
                for (int i = 0; i < (int)g_mons.size(); i++) if (g_mons[i].name == n) SetMonitorPower(i, true);
                if (g_wakeAgainN == 55 || g_wakeAgainN == 30) for (int i = 0; i < (int)g_mons.size(); i++) if (g_mons[i].name == n && !g_mons[i].gdi.empty()) {   // still not on: send the picture again (a mode reset retrains the cable, which wakes many monitors behind a hub)
                    KLog(L"OFF", L"%s still not on: sending its picture again", n.c_str());
                    ChangeDisplaySettingsExW(g_mons[i].gdi.c_str(), nullptr, nullptr, 0, nullptr);
                }
            }
            g_wakeAgain = left;
            if (left.empty() || --g_wakeAgainN <= 0) { KillTimer(h, TIMER_WAKEAGAIN); g_wakeAgainN = 0; if (!left.empty()) KLog(L"OFF", L"%d monitor(s) never said they're on: they get 'on' whenever they reappear", (int)left.size()); }
        } else if (wp == TIMER_OFFAT) {   // Turn off displays after no keyboard or mouse activity (when Settings asks for it)
            int mins = OFF_MIN[std::max(0, std::min(6, g_offDelay))];
            if (!mins || !g_blackWnds.empty() || g_party || FullscreenBusy() || SessionLocked()) return 0;   // not set, already off, a party, a full-screen video / game, or locked
            LASTINPUTINFO li = {sizeof(li)};
            static DWORD firedFor = 0;   // the idle period it last turned the screens off for: once per idle period, never again until there's new input
            if (GetLastInputInfo(&li) && li.dwTime != firedFor && GetTickCount() - li.dwTime >= (DWORD)mins * 60000u && !WatchingSomething()) { firedFor = li.dwTime; ScreenOffNow(); }   // not while a video plays where you can see it (checked again next time)
            return 0;
        } else if (wp == TIMER_BRIEND) {   // Windows showed its bar and nothing else explains it: a brightness key at 0 or 100, the card shows where it stays
            KillTimer(h, TIMER_BRIEND);
            DWORD now = GetTickCount();
            if (now - g_briEvtT > 400 && now - g_otherKeyT > 500 && (g_intPct == 0 || g_intPct >= 100)) { KLog(L"FLY", L"brightness key at %d%% -> brightness card", g_intPct); PopLevel(true, g_intPct, false, L""); }
            return 0;
        } else if (wp == TIMER_BRIWAIT) {   // no bar came: the light sensor changed it; the level is already updated, no card
            KillTimer(h, TIMER_BRIWAIT);
            if (g_briPendPct >= 0) { g_briPendPct = -1; KLog(L"FLY", L"brightness changed without a key (light sensor): no card"); }
            return 0;
        } else if (wp == TIMER_VOLREST) {   // the rest of a volume change: every speaker and mic, the mic indicator, the tray tip, the panel
            KillTimer(h, TIMER_VOLREST);
            RefreshEndpointLevels(g_out); RefreshEndpointLevels(g_in);
            MicMuteCheck(true);
            UpdateTrayTip();
            if (g_visible && g_dragEl < 0) InvalidateRect(h, nullptr, FALSE);
            return 0;
        } else if (wp == TIMER_VOLKEY) { KillTimer(h, TIMER_VOLKEY); g_volKeyArmed = false; { RefreshEndpointLevels(g_out); PopVolumeChanged(); } return 0;   // a volume key: the card, also at 0 or 100 where the level doesn't change
        } else if (wp == TIMER_MEDIAFLIP) {
            KillTimer(h, TIMER_MEDIAFLIP);
            MSess* c = MediaCur();
            if (g_flipTo && c && c->aumid == g_flipId && c->status == g_flipTo && !g_visible && GetTickCount() - g_seekT > 4000 && GetTickCount() - g_mediaCmdTick > 1500) { g_popVolT0 = 0; PopShow(POP_MEDIA); }
            g_flipTo = 0; return 0;
        } else if (wp == TIMER_LVLANIM) {   // the level bar glides: a quick ease-out, about 120 ms
            float d = g_popLvlPct - g_lvlShown;
            if (fabsf(d) < 0.3f || !LevelCardUp()) { g_lvlShown = (float)g_popLvlPct; KillTimer(h, TIMER_LVLANIM); }
            else g_lvlShown += d * (g_lvlFast ? 0.75f : 0.45f);   // the bar arrives quickly, like Windows' own: about 60 ms in a stream of changes, about 100 ms for a single step
            if (g_vcOn) LevelBesideShow(); else if (g_popShown && g_popKind == POP_LVL) PopRedraw();
            return 0;
        } else if (wp == TIMER_POPKEY) { KillTimer(h, TIMER_POPKEY); g_popVolT0 = 0; VolCardLeave(false); PopShow(POP_MEDIA); return 0; }
        else if (wp == TIMER_VCANIM) { VolCardTick(); return 0; }
        else if (wp == TIMER_OSDPARK) { KillTimer(h, TIMER_OSDPARK); OsdEnsure(); if (g_osdReplace && !g_osdParked && ++g_osdParkTries < 5) SetTimer(h, TIMER_OSDPARK, 1500, nullptr); return 0; }
        else if (wp == TIMER_PANELIN) { if (g_panelInT0) PanelInStep(); if (!IsWindowVisible(h) || !(GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_LAYERED)) g_panelInT0 = 0; return 0; }
        else if (wp == TIMER_LOCKKEY) { KillTimer(h, TIMER_LOCKKEY); FlyoutLockNow(); return 0; }
        else if (wp == TIMER_DDCRECHECK) {
            KillTimer(h, TIMER_DDCRECHECK);
            if (g_ddcStep == 0) { g_ddcStep = 1; SetTimer(h, TIMER_DDCRECHECK, 6000, nullptr); BrightRecheck(); }   // +2 s, then +8 s
            else { g_ddcStep = 2; BrightRecheck(); }
            return 0;
        }
        else if (wp == TIMER_SCREENOFF) {
            KillTimer(h, TIMER_SCREENOFF);
            BlackoutStart();
            return 0;
        } else if (wp == TIMER_CALRETRY) {
            KillTimer(h, TIMER_CALRETRY);
            InterlockedExchange(&g_calibrating, 0);
            RestartRouter();
            g_calChained = true;
            StartAutoSync();   // second run with the new main output, or the check pass after a sync
            if (!g_calibrating && !g_calAfterReap) CalMuteOthers(false);   // it couldn't start: give everyone's sound back (not when it starts in a moment)
            if (g_set) InvalidateRect(g_set, nullptr, FALSE);
            return 0;
        } else if (wp == TIMER_TRAYPIN) {
            static int ticks = 0;
            ticks++;
            TrayPinSync(ticks <= 3);   // first ~20 s after start: restore your choice; afterwards: follow your changes
            SetTimer(h, TIMER_TRAYPIN, ticks < 3 ? 6000 : 60000, nullptr);
            return 0;
        } else if (wp == TIMER_BATT) { BattTick(); return 0;
        } else if (wp == TIMER_TRIM) {
            KillTimer(h, TIMER_TRIM);
            if (!g_visible && !g_set) {   // nothing on screen: free the frame buffers and let Windows reclaim idle memory
                if (!g_popShown) PopCacheFree(); CanvasFree(g_cvFly); FadeFree(g_fadeFly);
                SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
            }
            return 0;
        } else if (wp == TIMER_UPDCHECK) {
            SetTimer(h, TIMER_UPDCHECK, 6 * 60 * 60 * 1000, nullptr);   // then every 6 hours
            CheckForUpdates();
        } else if (wp == TIMER_SPIN) {
            if (GetTickCount() >= g_spinUntil) KillTimer(h, TIMER_SPIN);
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE && g_set && g_visible) PairShow(false);   // clicked the panel: Settings comes forward with it
        if (LOWORD(wp) == WA_INACTIVE && g_visible) {
            DWORD op = 0; if (BudsWinOpen() && lp) GetWindowThreadProcessId((HWND)lp, &op);
            if (op == GetCurrentProcessId() && (HWND)lp != g_set) { }   // the window beside it (or its picture chooser) came to the front
            else if (!g_set) HideFlyout();
            else if ((HWND)lp != g_set) PairBack();   // clicked another app: panel and Settings step back together, both still visible
        }
        return 0;
    case WM_SYSKEYDOWN:
    case WM_KEYDOWN:
        if (g_capture >= (int)g_sc.size()) g_capture = -1;
        if (g_capture >= 0) {   // recording a new shortcut
            UINT vk = (UINT)wp;
            if (vk == VK_CONTROL || vk == VK_MENU || vk == VK_SHIFT || vk == VK_LWIN || vk == VK_RWIN) return 0;
            UINT mods = (GetKeyState(VK_CONTROL) < 0 ? MOD_CONTROL : 0) | (GetKeyState(VK_MENU) < 0 ? MOD_ALT : 0) |
                        (GetKeyState(VK_SHIFT) < 0 ? MOD_SHIFT : 0) | ((GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) ? MOD_WIN : 0);
            if (vk == VK_ESCAPE && !mods) { g_capture = -1; }
            else if ((vk == VK_BACK || vk == VK_DELETE) && !mods) { g_sc[g_capture].k.mods = 0; g_sc[g_capture].k.vk = 0; g_capture = -1; }
            else if (mods || (vk >= VK_F13 && vk <= VK_F24)) { g_sc[g_capture].k.mods = mods; g_sc[g_capture].k.vk = vk; g_capture = -1; }
            else return 0;   // a plain key alone would steal normal typing: wait for a combo
            RegisterHotkeys(); SaveSettings();
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        if (msg == WM_SYSKEYDOWN) return DefWindowProcW(h, msg, wp, lp);
        if (wp == VK_ESCAPE) {
            if (g_ddOpen >= 0 || g_delayOpen >= 0) { g_ddOpen = -1; g_delayOpen = -1; InvalidateRect(h, nullptr, FALSE); }
            else if (g_calShow && !g_calibrating) { g_calShow = false; g_calAsk = false; InvalidateRect(h, nullptr, FALSE); }   // Esc closes the Auto sync card first
            else HideFlyout();
        } else if (wp == VK_TAB) SetTab((g_tab + (GetKeyState(VK_SHIFT) < 0 ? 2 : 1)) % 3);
        else if (wp == VK_F5) RefreshAll();
        return 0;
    case WM_MOUSEMOVE: {
        float x = (float)GET_X_LPARAM(lp), y = (float)GET_Y_LPARAM(lp);
        if (g_dragEl >= 0 && g_dragEl < (int)g_els.size()) {
            SetElValue(g_els[g_dragEl], SliderValueAt(g_els[g_dragEl], x));
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        Layout();
        Hit ht = HitTest(x, y);
        int sl = ht.h == H_SLIDER ? ht.el : -1;
        if (sl != g_hoverSlider) { g_hoverSlider = sl; g_hoverSince = GetTickCount(); }
        if (ht.h != g_hover.h || ht.el != g_hover.el || ht.idx != g_hover.idx) { g_hover = ht; InvalidateRect(h, nullptr, FALSE); }
        TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, h, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        g_hover = Hit(); g_hoverSlider = -1;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN: {
        float x = (float)GET_X_LPARAM(lp), y = (float)GET_Y_LPARAM(lp);
        Layout();
        Hit ht = HitTest(x, y);
        // an open popup swallows the click that closes it
        if (g_delayOpen >= 0 && ht.h != H_DLMINUS && ht.h != H_DLPLUS && ht.h != H_DLRESET && ht.h != H_DLZERO && ht.h != H_MENUBG) {
            bool same = ht.h == H_DELAYCHIP && ht.idx == g_delayOpen;
            g_delayOpen = -1; InvalidateRect(h, nullptr, FALSE);
            if (same || ht.h != H_DELAYCHIP) return 0;
        }
        if (g_capture >= 0) { g_capture = -1; RegisterHotkeys(); InvalidateRect(h, nullptr, FALSE); }
        if (g_ddOpen >= 0 && ht.h != H_DDOPT && ht.h != H_MENUBG) {
            int btnKind = ht.h == H_DROPDOWN ? 0 : ht.h == H_RATEDD ? 1 : ht.h == H_INPUTDD ? 2 : ht.h == H_PROFDD ? 3 : ht.h == H_APPOUT ? 4 : ht.h == H_MODEDD ? 5 : -1;
            bool sameBtn = btnKind == g_ddKind && (btnKind == 3 || ht.idx == g_ddOpen);
            g_ddOpen = -1; InvalidateRect(h, nullptr, FALSE);
            if (sameBtn || btnKind < 0) return 0;
        }
        switch (ht.h) {
        case H_MENUBG: return 0;
        case H_DDOPT: {
            int idx = g_ddOpen, kind = g_ddKind, k = ht.idx;
            int cur; auto opts = DropdownOptions(cur);
            g_ddOpen = -1;
            if (kind == 0) SetOrientation(idx, k);
            else if (kind == 1 && idx < (int)g_mons.size() && k < (int)g_mons[idx].rates.size()) SetRefreshRate(idx, g_mons[idx].rates[k]);
            else if (kind == 2 && idx < (int)g_mons.size() && k < (int)g_mons[idx].inputs.size()) SetMonitorInput(idx, g_mons[idx].inputs[k]);
            else if (kind == 5 && idx < (int)g_mons.size() && k < (int)g_ddModeMap.size()) {   // extend / duplicate / only, then confirm
                HideFlyout();   // so the "Keep these display settings?" box isn't hidden behind the panel
                SetDisplayMode(idx, g_ddModeMap[k]);
                CountScreens();
                BrightRequest(true, false);
            }
            else if (kind == 4 && idx < (int)g_apps.size()) {
                AppGroup& a = g_apps[idx];
                if (k == 0) AppRouteClear(a);
                else if (k - 1 < (int)g_out.size()) {
                    const std::wstring& id = g_out[k - 1].id;
                    auto r = AppRoutes(a);
                    if (std::find(r.begin(), r.end(), id) != r.end()) AppRouteRemove(a, id); else AppRouteAdd(a, id);
                    if (ProcLoopbackOk()) { g_ddOpen = idx; g_ddKind = 4; }   // ticking several: the list stays open
                }
            }
            else if (kind == 3 && k < (int)g_ddProfMap.size()) {
                int pi = g_ddProfMap[k];
                if (pi >= 0) ApplyProfile(pi);
                else { OpenSettings(2, pi == -1); return 0; }   // new profile / manage, in Settings > Display
            }
            InvalidateRect(h, nullptr, FALSE); return 0;
        }
        case H_RATEDD: g_ddOpen = ht.idx; g_ddKind = 1; break;
        case H_APPOUT: g_ddOpen = ht.idx; g_ddKind = 4; break;
        case H_RESETOUT: AppOutputResetAll(); for (auto& a : g_apps) a.outId.clear(); g_appExtra.clear(); RestartAppRouters(); break;
        case H_ROUTING: OpenSettings(SP_SOUND_PAGE, false); return 0;
        case H_AWAKE: g_keepAwake = !g_keepAwake; ApplyKeepAwake(); SaveSettings(); UpdateTrayTip(); InvalidateRect(h, nullptr, FALSE); if (g_set) InvalidateRect(g_set, nullptr, FALSE); return 0;
        case H_BTSET: ShellExecuteW(nullptr, L"open", L"ms-settings:bluetooth", nullptr, nullptr, SW_SHOWNORMAL); return 0;
        case H_ONESPK: OneSpeaker(); if (g_set) InvalidateRect(g_set, nullptr, FALSE); break;
        case H_INPUTDD: g_ddOpen = ht.idx; g_ddKind = 2; break;
        case H_MODEDD: g_ddOpen = ht.idx; g_ddKind = 5; break;
        case H_NIGHT: WinNightSet(WinNight() != 1); InvalidateRect(h, nullptr, FALSE); break;   // Windows' own night light (all screens)
        case H_HDR:
            if (ht.idx >= 0 && ht.idx < (int)g_mons.size()) {
                g_dispStatus = SetHdr(ht.idx, !g_mons[ht.idx].hdr) ? L"" : L"Windows didn't change HDR for this screen";
                BrightRequest(true, false);
            }
            break;
        case H_PROFDD: g_ddOpen = 0; g_ddKind = 3; break;
        case H_OFFEXT: case H_OFFDUP:
            if (!g_mons.empty()) { HideFlyout(); SetDisplayMode(0, ht.h == H_OFFEXT ? -1 : -3); CountScreens(); BrightRequest(true, false); }
            return 0;
        case H_SCREENOFF: ScreenOffNow(); return 0;   // right away
        case H_PARTY: HideFlyout(); PartyStart(); return 0;
        case H_TAB: SetTab(ht.idx); return 0;
        case H_MICALL: g_panelVolT = GetTickCount(); MicToggleMute(); break;
        case H_UPDATE: StartUpdate(); break;
        case H_VERSION: KLog(L"APP", L"footer clicked: update check"); g_updStatus = L"Checking\u2026"; g_updChecking = true; CheckForUpdates(); InvalidateRect(h, nullptr, FALSE); return 0;   // just look for an update: \"Checking…\" in place of the version, then the version again or the red update line
        case H_DELAYCHIP: g_delayOpen = ht.idx; break;
        case H_DLMINUS: case H_DLPLUS:
            NudgeDelay(g_delayOpen, ht.h == H_DLPLUS ? 5 : -5); SaveSettings();
            SetTimer(h, TIMER_DELAYAPPLY, 350, nullptr);   // apply once the clicking stops
            if (g_set) InvalidateRect(g_set, nullptr, FALSE);
            break;
        case H_DLZERO:   // this speaker doesn't wait at all
            if (g_delayOpen >= 0 && DelayOf(g_delayOpen)) { NudgeDelay(g_delayOpen, -DelayOf(g_delayOpen)); SaveSettings(); SetTimer(h, TIMER_DELAYAPPLY, 50, nullptr); if (g_set) InvalidateRect(g_set, nullptr, FALSE); }
            break;
        case H_DLRESET:   // back to what Auto sync measured
            for (auto& kv : g_delayMeasured) g_delay[kv.first] = kv.second;
            SaveSettings(); RestartRouter(); break;
                case H_CALSTART: g_calAsk = false; StartAutoSync(); break;
        case H_CALCANCEL: if (g_calAsk) { g_calAsk = false; g_calShow = false; } else InterlockedExchange(&g_calCancel, 1); break;
        case H_CALDONE: g_calShow = false; g_calStatus.clear(); break;
        case H_GEAR:   // open Settings, or bring it to the front if it's already open
            if (g_set) PairShow(true);
            else OpenSettings(0, false);
            return 0;
        case H_IDENT: IdentifyDisplays(); return 0;
        case H_REFRESH: RefreshAll(); return 0;
        case H_DROPDOWN: g_ddOpen = ht.idx; g_ddKind = 0; break;
        case H_SLIDER:
            g_dragEl = ht.el;
            SetCapture(h);
            SetElValue(g_els[ht.el], SliderValueAt(g_els[ht.el], x));
            break;
        case H_MUTE: ToggleMute(g_els[ht.el]); break;
        case H_DDCTRY: DdcTryStart(ht.idx); break;
        case H_DDCNO: g_tryPhase = 3; break;
        case H_DDCYES:
            if (ht.idx >= 0 && ht.idx < (int)g_mons.size()) {
                MonUI& u = g_mons[ht.idx];
                EnterCriticalSection(&g_bcs); g_sendOnly.insert(u.key); LeaveCriticalSection(&g_bcs);
                g_lastMon[u.name].first = 80;
                u.ok = true; u.sendOnly = true; u.state = ST_SENDONLY; u.pct = 80;
                g_tryPhase = 0; g_tryKey.clear();
                SaveSettings(); BrightRequest(true, false);
            }
            break;
        case H_BTDISC: if (BtDiscCan(ht.idx)) BtRequest(g_out[ht.idx].cont, !BtLeaving(g_out[ht.idx].cont) ? false : true); break;   // again while it's leaving: stay
        case H_BTCONN: if (!g_btOff.cont.empty()) BtRequest(g_btOff.cont, true); break;
        case H_BUDSWIN: OpenBudsWin(CtlFor(ht.idx)); return 0;
        case H_ROW: {
            El& e = g_els[ht.el];
            if (e.k == E_OUT) { g_outPickedT = GetTickCount(); ClickOutput(e.idx); }
            else if (e.k == E_IN && !g_in[e.idx].isDefault) { SetDefaultDevice(g_in[e.idx].id); LoadEndpoints(eCapture, g_in); }
            break;
        }
        default: break;
        }
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONUP:
        if (g_dragEl >= 0) {
            g_dragEl = -1; ReleaseCapture(); InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (g_dragEl >= 0 && (HWND)lp != h) { g_dragEl = -1; InvalidateRect(h, nullptr, FALSE); }
        return 0;
    case WM_MOUSEWHEEL: {
        if (g_ddOpen >= 0 || g_delayOpen >= 0) return 0;
        POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(h, &pt);
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        Layout();
        Hit ht = HitTest((float)pt.x, (float)pt.y);
        DWORD now = GetTickCount();
        (void)ht;   // the wheel only scrolls; sliders change by dragging or with shortcuts
        g_scroll[SI()] -= delta / 120.f * S(56);
        ClampScroll();
        g_hoverSince = now;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); Paint(dc); EndPaint(h, &ps); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_DPICHANGED: ApplyDpi(HIWORD(wp)); if (g_visible) PositionFlyout(); return 0;
    case WM_DISPLAYCHANGE: HasInternalCheck(); BriWatchSync(); DdcRearm(h); BrightRequest(true, false); if (g_visible) PositionFlyout(); return 0;
    case WM_SETTINGCHANGE:
        if (lp && lstrcmpiW((LPCWSTR)lp, L"ImmersiveColorSet") == 0) {
            LoadTheme(); ApplyStyle(); UpdateTrayIcon(); AllowDarkMenus();
            if (g_cover) { CoverColours(); BuildGlows(); }
            if (g_pop && g_popShown) { PopApplyStyle(); PopRedraw(); }
            if (g_set) { BuildSettingsTheme(); ApplySettingsStyle(); }
        }
        return 0;
    case WM_DWMCOLORIZATIONCOLORCHANGED: LoadTheme(); if (g_visible) InvalidateRect(h, nullptr, FALSE); return 0;
    case 0x02B1: {   // WM_WTSSESSION_CHANGE
        if (wp == 7) g_sessLocked = true;   // WTS_SESSION_LOCK
        else if (wp == 8) {   // WTS_SESSION_UNLOCK: you're back, so screens Knob turned off (before or during the lock) come back on
            g_sessLocked = false;
            if (!g_blackWnds.empty()) { LogLine(L"APP", L"unlocked: turning the screens back on"); BlackoutEnd(); }
        }
        return 0;
    }
    case WM_POWERBROADCAST:
        if (wp == PBT_APMRESUMEAUTOMATIC) { g_restoreAllNext = true; DdcRearm(h); BrightRequest(true, false); PostMessageW(h, WM_APP_AUDIOCHANGED, 0, 0); }
        if (wp == PBT_APMPOWERSTATUSCHANGE) { RateBatApply(); SYSTEM_POWER_STATUS ps{}; if (GetSystemPowerStatus(&ps) && ps.ACLineStatus == 1) EsGiveBack(); }   // plugged in or unplugged; on power, energy saver's borrowed level goes back
        if (wp == PBT_POWERSETTINGCHANGE && lp) {   // the laptop screen's brightness (its keys, Windows' slider): the same as the WMI event
            auto* ps = (POWERBROADCAST_SETTING*)lp;
            if (IsEqualGUID(ps->PowerSetting, kBriNow) && ps->DataLength >= sizeof(DWORD) && GetTickCount() - g_briPnT > 1500)
                PostMessageW(h, WM_APP_BRIKEY, (WPARAM)*(DWORD*)ps->Data, 0);
        }
        return TRUE;
    case WM_DESTROY:
        BlackoutEnd(true); StopMicRouters(); CalMuteOthers(false);
        if (g_party) DestroyWindow(g_party);
        if (g_pop) { if (g_popShown) PopEnd(); DestroyWindow(g_pop); g_pop = nullptr; }
        PostQuitMessage(0); return 0;   // never leave the screens dark; never leave a mic playing
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// ---------------------------------------------------------------- install / update
static std::wstring InstallPath() {   // %LOCALAPPDATA%\Knob\Knob.exe
    wchar_t p[MAX_PATH] = {};
    SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, p);
    std::wstring d = std::wstring(p) + L"\\Knob";
    CreateDirectoryW(d.c_str(), nullptr);
    return d + L"\\Knob.exe";
}
static void WaitForExit(HWND w) {
    DWORD pid = 0; GetWindowThreadProcessId(w, &pid);
    HANDLE ph = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
    if (ph) { WaitForSingleObject(ph, 6000); CloseHandle(ph); }
    else for (int i = 0; i < 60 && IsWindow(w); i++) Sleep(100);
}
static int FileVerPacked(const std::wstring& path) {   // the version stamped in an exe, in ParseVer's packing (0 if it can't be read)
    HMODULE vd = LoadLibraryW(L"version.dll"); if (!vd) return 0;
    typedef DWORD (WINAPI* Sz_t)(LPCWSTR, LPDWORD); typedef BOOL (WINAPI* Gi_t)(LPCWSTR, DWORD, DWORD, LPVOID); typedef BOOL (WINAPI* Vq_t)(LPCVOID, LPCWSTR, LPVOID*, PUINT);
    Sz_t sz = (Sz_t)GetProcAddress(vd, "GetFileVersionInfoSizeW"); Gi_t gi2 = (Gi_t)GetProcAddress(vd, "GetFileVersionInfoW"); Vq_t vq = (Vq_t)GetProcAddress(vd, "VerQueryValueW");
    int r = 0;
    if (sz && gi2 && vq) {
        DWORD z = 0, n = sz(path.c_str(), &z); std::vector<BYTE> buf(n ? n : 1);
        VS_FIXEDFILEINFO* fi = nullptr; UINT fl = 0;
        if (n && gi2(path.c_str(), 0, n, buf.data()) && vq(buf.data(), L"\\", (LPVOID*)&fi, &fl) && fi) r = (std::min<int>(HIWORD(fi->dwFileVersionMS), 1023) << 20) | (std::min<int>(LOWORD(fi->dwFileVersionMS), 1023) << 10) | std::min<int>(HIWORD(fi->dwFileVersionLS), 1023);
    }
    FreeLibrary(vd); return r;
}
static std::wstring g_installNote;   // what the install step did, for the log (the log isn't open yet then)
// Returns true when this process should exit (another copy takes over).
static bool InstallOrUpdate() {
    wchar_t self[MAX_PATH]; GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring inst = InstallPath();
    bool installed = lstrcmpiW(self, inst.c_str()) == 0;
    HWND running = FindWindowW(L"KnobFlyout", nullptr);
    if (running) {
        DWORD_PTR v = 0;
        SendMessageTimeoutW(running, WM_APP_VERSION, 0, 0, SMTO_ABORTIFHUNG, 2000, &v);
        if ((int)v > ParseVer(APP_VERSION)) {   // never downgrade
            MessageBoxW(nullptr, L"A newer version of Knob is already running.", APP_NAME, MB_OK | MB_ICONINFORMATION);
            return true;
        }
        if ((int)v == ParseVer(APP_VERSION)) { PostMessageW(running, WM_APP_SHOW, 0, 0); return true; }   // same version: just open it
        PostMessageW(running, WM_APP_QUIT, 0, 0);   // older Knob: let it save and close
        WaitForExit(running);
    }
    if (!installed && GetFileAttributesW(inst.c_str()) != INVALID_FILE_ATTRIBUTES && FileVerPacked(inst) > ParseVer(APP_VERSION)) {   // an old Knob.exe started by hand: run the newer installed one instead of replacing it with this
        if ((INT_PTR)ShellExecuteW(nullptr, L"open", inst.c_str(), nullptr, nullptr, SW_SHOWNORMAL) > 32) return true;
    }
    if (!installed) {
        // put this copy in Knob's place, so the shortcut, the startup entry and a restart after a crash all run THIS version. The old Knob
        // can take a while to let go of its file as it closes; a file that's still running can't be overwritten, but it can be renamed out
        // of the way, so after a few tries it is (and the renamed old one is deleted next time)
        bool copied = false; DWORD ce = 0;
        for (int i = 0; i < 30 && !copied; i++) { copied = CopyFileW(self, inst.c_str(), FALSE) != 0; if (!copied) { ce = GetLastError(); Sleep(200); } }
        if (!copied) {
            std::wstring old = inst.substr(0, inst.size() - 4) + L".old.exe";
            DeleteFileW(old.c_str());
            if (MoveFileExW(inst.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) { copied = CopyFileW(self, inst.c_str(), FALSE) != 0; if (!copied) ce = GetLastError(); }
            else ce = GetLastError();
        }
        g_installNote = copied ? L"installed this version into " + inst : L"COULDN'T put this version into " + inst + L" (error " + std::to_wstring(ce) + L"): running from " + self;
        if (copied) {
            if (StartupEnabled()) SetStartup(true, inst.c_str());
            if ((INT_PTR)ShellExecuteW(nullptr, L"open", inst.c_str(), L"--show", nullptr, SW_SHOWNORMAL) > 32) return true;
        }
    }
    if (installed) { g_installNote = L"running from " + inst; DeleteFileW((inst.substr(0, inst.size() - 4) + L".old.exe").c_str()); }   // (an old copy renamed out of the way last update)
    return false;   // run from here
}

// ---------------------------------------------------------------- entry
const char* g_crumb = "start";   // the last step the flyouts reached: written to crash.txt if Knob ever crashes
static std::wstring CrashDir() { size_t k = g_iniPath.find_last_of(L'\\'); return k == std::wstring::npos ? L"" : g_iniPath.substr(0, k + 1); }
static unsigned WinBuild() {
    typedef LONG (WINAPI* RtlGetVersion_t)(OSVERSIONINFOW*);
    RtlGetVersion_t f = (RtlGetVersion_t)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    OSVERSIONINFOW v = {sizeof(v)}; if (f && f(&v) == 0) return v.dwBuildNumber; return 0;
}
static void CrashAppend(const char* line, int n) {   // one line in crash.txt, which never grows past about 60 KB
    if (!g_crashLog || n <= 0) return;
    HANDLE f = CreateFileW((CrashDir() + L"crash.txt").c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER sz = {}; GetFileSizeEx(f, &sz);
    if (sz.QuadPart > 60000) { SetFilePointer(f, 0, nullptr, FILE_BEGIN); SetEndOfFile(f); } else SetFilePointer(f, 0, nullptr, FILE_END);
    DWORD w; WriteFile(f, line, n, &w, nullptr); CloseHandle(f);
}
static LONG WINAPI CrashLog(EXCEPTION_POINTERS* ep) {
    OsdUnpark();   // Windows' bar back before anything else: Knob won't be there to show its cards
    if (!g_crashLog) return EXCEPTION_CONTINUE_SEARCH;
    BYTE* base = (BYTE*)GetModuleHandleW(nullptr);
    DWORD imgSize = ((IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew))->OptionalHeader.SizeOfImage;
    char b[900]; int n = snprintf(b, sizeof(b), "Knob %ls, Windows build %u: crash %08lX at +%llX (access %llu at %llX), last step: %s, stack:", APP_VERSION, WinBuild(), ep->ExceptionRecord->ExceptionCode,
        (unsigned long long)((BYTE*)ep->ExceptionRecord->ExceptionAddress - base), (unsigned long long)(ep->ExceptionRecord->NumberParameters > 0 ? ep->ExceptionRecord->ExceptionInformation[0] : 0),
        (unsigned long long)(ep->ExceptionRecord->NumberParameters > 1 ? ep->ExceptionRecord->ExceptionInformation[1] : 0), g_crumb);
    ULONG_PTR stk[256]; SIZE_T got = 0;   // the places in Knob's own code that the stack points back to: a trail of where it was
    if (ReadProcessMemory(GetCurrentProcess(), (void*)ep->ContextRecord->Rsp, stk, sizeof(stk), &got)) {
        int found = 0;
        for (size_t i = 0; i < got / sizeof(ULONG_PTR) && found < 14 && n < (int)sizeof(b) - 24; i++)
            if (stk[i] >= (ULONG_PTR)base + 0x1000 && stk[i] < (ULONG_PTR)base + imgSize) { n += snprintf(b + n, sizeof(b) - n, " +%llX", (unsigned long long)(stk[i] - (ULONG_PTR)base)); found++; }
    }
    n += snprintf(b + n, sizeof(b) - n, "\r\n");
    CrashAppend(b, n);
    return EXCEPTION_CONTINUE_SEARCH;
}
static std::wstring RunFlagPath() { return CrashDir() + L"running.flag"; }
static void RunFlagStart() {   // a file that exists only while Knob runs: if it's still there next time, the last run ended unexpectedly
    std::wstring fl = RunFlagPath(); char old[32] = {}; DWORD rd = 0;
    HANDLE f = CreateFileW(fl.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        ReadFile(f, old, sizeof(old) - 1, &rd, nullptr); CloseHandle(f);
        char b[160]; int n = snprintf(b, sizeof(b), "Knob %s: the run before this one ended without a clean exit (crash, kill or power loss)\r\n", old);
        CrashAppend(b, n);
    }
    f = CreateFileW(fl.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) { char v[32]; int n = snprintf(v, sizeof(v), "%ls", APP_VERSION); DWORD w; WriteFile(f, v, n, &w, nullptr); CloseHandle(f); }
}
static void RunFlagEnd() { DeleteFileW(RunFlagPath().c_str()); }
static void CrashNote(const char* what) {   // a crash that isn't a Windows exception (an uncaught C++ error, an abort): say which, and where Knob had got to
    char b[500]; int n = snprintf(b, sizeof(b), "Knob %ls, Windows build %u: %s, last step: %s\r\n", APP_VERSION, WinBuild(), what, g_crumb); CrashAppend(b, n);
}
static void CrashTerminate() {
    const char* w = "uncaught C++ error or library failure (std::terminate)";
    CrashNote(w); abort();
}
static void CrashAbort(int) { CrashNote("abort (the program stopped itself)"); _exit(3); }
static std::string UrlEnc(const std::string& in) {
    std::string o; char h[4];
    for (unsigned char c : in) { if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c; else { snprintf(h, sizeof(h), "%%%02X", c); o += h; } }
    return o;
}
static void ReportProblem() {   // opens a GitHub issue with the version, Windows build and the last crash lines filled in; nothing is sent unless the person submits it
    std::string log; HANDLE f = CreateFileW((CrashDir() + L"crash.txt").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f != INVALID_HANDLE_VALUE) { char buf[60001]; DWORD rd = 0; ReadFile(f, buf, 60000, &rd, nullptr); CloseHandle(f); log.assign(buf, rd); }
    while (!log.empty() && (log.back() == '\n' || log.back() == '\r')) log.pop_back();
    size_t pos = log.size(); for (int i = 0; i < 3 && pos != std::string::npos && pos > 0; i++) pos = log.rfind('\n', pos - 1);   // the last three lines
    log = pos == std::string::npos ? log : (pos + 1 <= log.size() ? log.substr(pos + 1) : log);
    char head[160]; snprintf(head, sizeof(head), "Knob %ls, Windows build %u", APP_VERSION, WinBuild());
    std::string body = std::string("**What happened?**\n\n\n\n**What did you expect?**\n\n\n---\n") + head + "\n" + (log.empty() ? "" : "\nCrash log:\n```\n" + log + "\n```\n");
    std::wstring url = L"https://github.com/" UPDATE_REPO L"/issues/new?title=" + std::wstring(UrlEnc("Problem with Knob ").begin(), UrlEnc("Problem with Knob ").end()) + L"&body=";
    std::string enc = UrlEnc(body); url += std::wstring(enc.begin(), enc.end());
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    std::wstring cf = CrashDir() + L"crash.txt";   // and the folder with the log, so the file can be attached to the issue
    if (GetFileAttributesW(cf.c_str()) != INVALID_FILE_ATTRIBUTES) ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + cf + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
    else ShellExecuteW(nullptr, L"open", CrashDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
static DWORD WINAPI WatchdogProc(LPVOID tp) {   // if the window stops answering, note where it was stuck (the places in Knob's code its stack points to); nothing is sent anywhere
    DWORD tid = (DWORD)(ULONG_PTR)tp; int stuck = 0; bool logged = false;
    for (;;) {
        Sleep(1000);
        DWORD_PTR r = 0;
        if (SendMessageTimeoutW(g_hwnd, WM_NULL, 0, 0, SMTO_BLOCK, 1500, &r)) { stuck = 0; logged = false; continue; }
        if (++stuck < 4 || logged || !g_crashLog) continue;
        logged = true;
        HANDLE th = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
        char b[900]; BYTE* base = (BYTE*)GetModuleHandleW(nullptr);
        DWORD imgSize = ((IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew))->OptionalHeader.SizeOfImage;
        int n = snprintf(b, sizeof(b), "Knob %ls, Windows build %u: the window stopped answering for %d s, last step: %s, stuck at", APP_VERSION, WinBuild(), stuck + 1, g_crumb);
        if (th && SuspendThread(th) != (DWORD)-1) {
            CONTEXT cx = {}; cx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
            if (GetThreadContext(th, &cx)) {
                n += snprintf(b + n, sizeof(b) - n, " +%llX, stack:", (unsigned long long)(cx.Rip - (ULONG_PTR)base));
                ULONG_PTR stk[256]; SIZE_T got = 0;
                if (ReadProcessMemory(GetCurrentProcess(), (void*)cx.Rsp, stk, sizeof(stk), &got)) {
                    int found = 0;
                    for (size_t i = 0; i < got / sizeof(ULONG_PTR) && found < 14 && n < (int)sizeof(b) - 24; i++)
                        if (stk[i] >= (ULONG_PTR)base + 0x1000 && stk[i] < (ULONG_PTR)base + imgSize) { n += snprintf(b + n, sizeof(b) - n, " +%llX", (unsigned long long)(stk[i] - (ULONG_PTR)base)); found++; }
                }
            }
            ResumeThread(th);
        }
        if (th) CloseHandle(th);
        n += snprintf(b + n, sizeof(b) - n, "\r\n"); CrashAppend(b, n);
    }
    return 0;
}
int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, LPWSTR cmd, int) {
    SetUnhandledExceptionFilter(CrashLog); std::set_terminate(CrashTerminate); signal(SIGABRT, CrashAbort);
#ifdef KNOB_DEMO
    g_demo = cmd && wcsstr(cmd, L"--demo");
#endif
    g_inst = hi;
    g_logArg = cmd && wcsstr(cmd, L"--log");   // started with --log: the detailed log from the start
    g_startTick = GetTickCount();
    if (InstallOrUpdate()) return 0;
    {   // tidy up downloaded updates
        wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
        WIN32_FIND_DATAW fd; HANDLE fh = FindFirstFileW((std::wstring(tmp) + L"Knob-update*.exe").c_str(), &fd);
        if (fh != INVALID_HANDLE_VALUE) { do DeleteFileW((std::wstring(tmp) + fd.cFileName).c_str()); while (FindNextFileW(fh, &fd)); FindClose(fh); }
    }
    HANDLE mtx = CreateMutexW(nullptr, TRUE, L"Knob.SingleInstance.v1");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(L"KnobFlyout", nullptr);
        if (other) PostMessageW(other, WM_APP_SHOW, 0, 0);
        return 0;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    GdiplusStartupInput gsi;
    ULONG_PTR gtoken = 0;
    GdiplusStartup(&gtoken, &gsi, nullptr);

    InitializeCriticalSection(&g_bcs);
    LoadSettings();
    { SYSTEM_POWER_STATUS ps{}; if (g_esPrev >= 0 && GetSystemPowerStatus(&ps) && ps.ACLineStatus == 1) EsGiveBack(); }   // Knob was closed with energy saver's level borrowed
    if (g_logCleaned) { SaveSettingsImpl(); LogLine(L"APP", L"older log removed once (it could hold song titles)"); }   // remembered, so it happens only once
    RunFlagStart();
    if (StartupEnabled()) SetStartup(true);   // point "Start with Windows" at this copy 
    LoadTheme();
    {   // first lines of every run: which Knob, which Windows
        typedef LONG (WINAPI* RtlGetVer)(OSVERSIONINFOW*); OSVERSIONINFOW ov = {sizeof(ov)};
        HMODULE nt = GetModuleHandleW(L"ntdll.dll"); RtlGetVer rv = nt ? (RtlGetVer)GetProcAddress(nt, "RtlGetVersion") : nullptr;
        if (rv) rv(&ov);
        KLog(L"APP", L"---- Knob " APP_VERSION L" started; Windows %lu.%lu build %lu; %d monitors; dpi %u", ov.dwMajorVersion, ov.dwMinorVersion, ov.dwBuildNumber, GetSystemMetrics(SM_CMONITORS), GetDpiForSystem());
        if (!g_installNote.empty()) KLog(L"APP", L"%s", g_installNote.c_str());
    }
    AllowDarkMenus();
    ApplyDpi(GetDpiForSystem());
    if (g_keepAwake) ApplyKeepAwake();

    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&g_enum);
    WM_TASKBARCREATED = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc = {sizeof(wc)};
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"KnobFlyout";
    wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(1));
    RegisterClassExW(&wc);
    WNDCLASSEXW ic = {sizeof(ic)};
    ic.lpfnWndProc = IdentProc; ic.hInstance = hi; ic.lpszClassName = L"KnobIdent"; ic.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassExW(&ic);
    WNDCLASSEXW sc = {sizeof(sc)};
    sc.lpfnWndProc = SettingsProc; sc.hInstance = hi; sc.lpszClassName = L"KnobSettings"; sc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    sc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(1)); sc.hIconSm = LoadIconW(hi, MAKEINTRESOURCEW(1));
    RegisterClassExW(&sc);

    g_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, APP_NAME, WS_POPUP, 0, 0, 380, 568, nullptr, nullptr, hi, nullptr);
    if (!g_hwnd) return 1;
    if (HMODULE wts = LoadLibraryW(L"wtsapi32.dll")) {   // told when the session locks and unlocks
        typedef BOOL (WINAPI *WtsReg)(HWND, DWORD);
        if (auto reg = (WtsReg)(void*)GetProcAddress(wts, "WTSRegisterSessionNotification")) reg(g_hwnd, 0);   // NOTIFY_FOR_THIS_SESSION
    }
    CloseHandle(CreateThread(nullptr, 0, WatchdogProc, (LPVOID)(ULONG_PTR)GetCurrentThreadId(), 0, nullptr));
    {
        DWORD pref = 2;   // DWMWCP_ROUND (Windows 11)
        g_dwmRound = SUCCEEDED(DwmSetWindowAttribute(g_hwnd, 33, &pref, sizeof(pref)));
        if (g_dwmRound) { COLORREF bc = 0xFFFFFFFE; DwmSetWindowAttribute(g_hwnd, 34, &bc, sizeof(bc)); }   // no border
    }
    ApplyStyle();

    g_volCb = new VolCallback;
    if (g_enum) { g_notif = new NotifClient; g_enum->RegisterEndpointNotificationCallback(g_notif); }
    InitializeCriticalSection(&g_mcs);
    g_bEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE bthread = CreateThread(nullptr, 0, BrightProc, nullptr, 0, nullptr);
    BrightRequest(true, false);

    LoadEndpoints(eRender, g_out);
    LoadEndpoints(eCapture, g_in);
    MicMuteCheck(false);   // the mic's state now: only later changes show
    { int di = DefaultOut(); if (di >= 0) g_volSig = (int)lround(g_out[di].level * 100) * 2 + (g_out[di].mute ? 1 : 0); }   // so the very first real change shows the card
    AutoSwitchCheck();   // remember what's connected now, so only new headphones trigger a switch
    BudsSync();   // earbuds Knob can talk to, if they're connected already
    BattWatch(true);   // Bluetooth batteries: first look 10 s after start
    RestartRouter();
    TrayAdd();
    UpdateTrayTip();
    RegisterHotkeys();
    HasInternalCheck();   // a built-in screen: its brightness keys are listened to from the start, not after the monitor scan
    FlyoutKeysSync();   // media and lock keys, if those flyouts are on
    TrayWheelListen();   // scroll over the tray icon for volume
    if (g_demo) {   // the design's sample song, for side-by-side checks
        MediaSnap* m = new MediaSnap; MSess a; a.app = L"Brave"; a.aumid = L"brave"; a.title = L"Alfaaz | Hamza Malik x Zain Zohaib"; a.artist = L"Hamza Malik";
        a.status = 4; a.canPP = a.canNext = a.canPrev = a.canShuf = a.canRep = a.canSeek = true; a.end = 2310000000LL; a.pos = 830000000LL;
        FILETIME ft; GetSystemTimeAsFileTime(&ft); a.updated = ((INT64)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
        MSess b = a; b.app = L"Spotify"; b.aumid = L"spotify"; b.title = L"Kho Gaye Hum Kahan"; b.artist = L"Prateek Kuhad"; b.status = 5;
        m->s = {a, b}; m->cur = 0; m->newCover = true;
        m->cover = new Gdiplus::Bitmap(128, 128, PixelFormat32bppPARGB);
        { Graphics g(m->cover); LinearGradientBrush lb(PointF(0, 0), PointF(128, 128), Color(255, 107, 128, 54), Color(255, 196, 180, 110)); g.FillRectangle(&lb, 0, 0, 128, 128); }
        MediaApply(m);
    }
    g_osdReady = true; OsdParkSync();   // speakers loaded, brightness keys heard: Knob's cards can take over from Windows' bar now
    SetTimer(g_hwnd, TIMER_UPDCHECK, 15000, nullptr);   // first check 15 s after start
    SetTimer(g_hwnd, TIMER_OFFAT, 15000, nullptr);      // Turn off displays after no activity: looked at every 15 seconds, only when set
    SetTimer(g_hwnd, TIMER_TRAYPIN, 3000, nullptr);
    if (cmd && wcsstr(cmd, L"--show")) PostMessageW(g_hwnd, WM_APP_SHOW, 0, 0);   // just installed / updated: show it

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }

    SaveSettings();
    RunFlagEnd();
    if (g_inThread) { PostThreadMessageW(g_inTid, IN_QUIT, 0, 0); WaitForSingleObject(g_inThread, 1000); CloseHandle(g_inThread); g_inThread = nullptr; }
    if (g_mediaThread) { PostThreadMessageW(g_mediaTid, MC_QUIT, 0, 0); WaitForSingleObject(g_mediaThread, 2000); CloseHandle(g_mediaThread); g_mediaThread = nullptr; }
    if (g_calThread) {   // Auto sync still running: tell it to stop and wait for it before the router it's using goes away
        if (g_calibrating) InterlockedExchange(&g_calCancel, 1);
        WaitForSingleObject(g_calThread, 4000); CloseHandle(g_calThread); g_calThread = nullptr;
        CalMuteOthers(false);   // everyone's sound back
    }
    StopRouter();
    g_appExtra.clear(); BriWatchStop(); OsdUnpark(); StopAppRoutersNow(); StopMicRouters();   // stop every app and mic copy (here and now: Knob is closing)
    g_dim.clear(); ApplyDim();     // no dark layer left
    UnregisterHotkeys();
    CloseIdentify();
    Shell_NotifyIconW(NIM_DELETE, &g_nid);
    EnterCriticalSection(&g_bcs); g_bQuit = true; LeaveCriticalSection(&g_bcs);
    SetEvent(g_bEvent);
    if (bthread) { WaitForSingleObject(bthread, 3000); CloseHandle(bthread); }
    if (g_enum && g_notif) { g_enum->UnregisterEndpointNotificationCallback(g_notif); g_notif->Release(); }
    FreeApps();
    FreeEndpoints(g_out); FreeEndpoints(g_in);
    if (g_volCb) g_volCb->Release();
    if (g_enum) g_enum->Release();
    SetThreadExecutionState(ES_CONTINUOUS);
    GdiplusShutdown(gtoken);
    CoUninitialize();
    if (mtx) CloseHandle(mtx);
    if (g_restartAfterExit) { wchar_t self[MAX_PATH]; GetModuleFileNameW(nullptr, self, MAX_PATH); ShellExecuteW(nullptr, L"open", self, nullptr, nullptr, SW_SHOWNORMAL); }
    return 0;
}
