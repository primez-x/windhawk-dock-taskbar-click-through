// ==WindhawkMod==
// @id              taskbar-dock-click-through
// @name            Taskbar Dock Click-Through
// @description     Passes mouse clicks through the empty area of a centered/floating taskbar to the windows and desktop beneath, sized live to the visible dock.
// @version         1.4
// @author          Matt Pincoski
// @include         explorer.exe
// @architecture    x86-64
// @compilerOptions -lcomctl32 -lole32 -loleaut32 -luuid -lgdi32
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# Taskbar Dock Click-Through

Companion to **Windows 11 Taskbar Styler**. When a styler theme (e.g. *WindowGlass*)
shrinks the taskbar into a small centered/floating "dock", the underlying taskbar
window still spans the whole screen edge, so clicks on the visually-empty strip to
either side of the dock are swallowed instead of reaching the desktop or the window
beneath. This mod clips the taskbar window's input region down to the **actual
visible dock**, so the empty space becomes click-through.

It is purely additive: it does no styling and does not replace the Taskbar Styler.
Disable or remove it and the taskbar's input region returns to full width.

## How it works
A background thread measures the visible dock via UI Automation (the app-button
frame, task list, and system-tray buttons, in physical screen pixels). It groups
that content into one or more *islands* by horizontal gap, so it adapts
automatically to a single centered dock, a two-island app+tray layout, or a
three-island widgets+apps+tray layout, and applies a matching multi-rectangle
window region (`SetWindowRgn`) that keeps every island clickable while the empty
space between and around them stays click-through. Elements that are present
but expose no geometry to UI Automation at all (on some Windows builds this
includes the clock/notification button) are still detected: the mod first tries
the legacy MSAA accessibility bridge for their bounds, and otherwise reserves a
DPI-scaled allowance past their measurable neighbor (see *Unmeasurable element
allowance*) so they are never clipped. It re-measures on an interval,
so the region tracks the dock as apps open and close, and it handles every taskbar
(primary and secondary monitors) independently. When the dock can't be measured
(e.g. while the taskbar is auto-hidden), it falls safe to the full clickable bar.

## Notes
- Designed for a centered/floating taskbar. With a normal full-width taskbar there is
  no empty space, so the region simply spans the whole bar (no effect).
- If clicks still don't pass through, raise *Clickable side padding* to 0 and verify
  your styler dock is centered; the mod never clips away real buttons (it fails safe).
*/
// ==/WindhawkModReadme==

// ==WindhawkModSettings==
/*
- pollIntervalMs: 250
  $name: Refresh interval (ms)
  $description: >-
    How often the visible dock is re-measured and the click-through region updated.
    Lower is more responsive when apps open/close but uses slightly more CPU.
    Clamped to 50-2000.
- horizontalPadding: 0
  $name: Clickable side padding (px)
  $description: >-
    Extra clickable pixels kept on each side of the dock before the click-through
    area begins, scaled by each monitor's DPI (the value is in logical px, like
    the styler theme's own padding). 0 hugs the measured content exactly.
- ghostAllowance: 110
  $name: Unmeasurable element allowance (px)
  $description: >-
    Some taskbar elements are visible but expose no geometry to UI Automation
    at all (on some Windows builds this includes the clock/notification
    button). When such an element is detected, the dock island next to it is
    extended by this many pixels (scaled by the monitor's DPI) so the element
    is never clipped. Raise it if the dock's edge is still cut off next to an
    unmeasurable element; lower it if too much empty space stays clickable.
    Clamped to 0-600.
- maxContentWidthPercent: 90
  $name: Container-ignore threshold (% of bar width)
  $description: >-
    Any taskbar element wider than this percentage of the current taskbar width is
    treated as a full-width background/container and ignored when measuring the
    dock. Lower it if a wide background element is mistaken for the dock; 100
    disables the guard. Clamped to 10-100.
- islandGapPx: 120
  $name: Island split gap (px)
  $description: >-
    Dock content separated by a horizontal gap wider than this many physical
    pixels is treated as a separate floating island and gets its own
    click-through rectangle. This lets the mod adapt automatically to a single
    dock, a two-island app+tray layout, or a three-island widgets+apps+tray
    layout, keeping the empty space between every island click-through. Lower it
    if distinct islands sit close together; raise it if one island has a wide
    internal gap that gets split by mistake. Clamped to 8-4000.
*/
// ==/WindhawkModSettings==

#include <windhawk_utils.h>

#include <commctrl.h>
#include <oleacc.h>
#include <uiautomation.h>

#include <algorithm>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// An island whose outer edge lands within this many physical px of the taskbar
// window edge is snapped flush to that edge. This covers an edge-anchored styled
// pill (e.g. a right-aligned system tray) whose rounded edge sits a few
// DPI-scaled px from the screen edge, without clipping it -- and does so
// independently of per-monitor DPI, since a pill can never extend past the
// window edge. Centered islands sit far from the edges and are unaffected.
constexpr LONG kEdgeSnapPx = 48;

struct {
    int pollIntervalMs;
    int horizontalPadding;
    int ghostAllowance;
    int maxContentWidthPercent;
    int islandGapPx;
} g_settings;

// Desired region for a taskbar window, expressed in window-relative physical px.
// apply == false means "no region" (full window, fully clickable).
struct DesiredRegion {
    bool apply;
    std::vector<RECT> rects;  // window-relative physical px; one rect per island
};

std::mutex g_mutex;
std::unordered_map<HWND, DesiredRegion> g_desired;  // guarded by g_mutex

// Worker-thread-only state.
std::unordered_set<HWND> g_subclassed;
IUIAutomation* g_uia = nullptr;

HANDLE g_workerThread = nullptr;
HANDLE g_stopEvent = nullptr;

// Private message used to marshal region application onto each taskbar's own UI
// thread (SetWindowRgn must run there).
UINT GetSyncMsg() {
    static UINT msg = RegisterWindowMessageW(
        L"WindhawkTaskbarDockClickThrough_Sync_" WH_MOD_ID);
    return msg;
}

static bool RectValid(const RECT& r) {
    return r.right > r.left && r.bottom > r.top;
}

// Runs on the taskbar's UI thread. Reconciles the window's actual region with the
// desired one, only touching it when they differ (avoids a relayout feedback loop).
LRESULT CALLBACK TaskbarSubclassProc(HWND hWnd,
                                     UINT uMsg,
                                     WPARAM wParam,
                                     LPARAM lParam,
                                     DWORD_PTR dwRefData) {
    if (uMsg == GetSyncMsg()) {
        DesiredRegion d{};
        bool have = false;
        {
            std::lock_guard<std::mutex> lk(g_mutex);
            auto it = g_desired.find(hWnd);
            if (it != g_desired.end()) {
                d = it->second;
                have = true;
            }
        }
        if (have) {
            if (d.apply && !d.rects.empty()) {
                // Build the combined region: one rectangle per island, OR-ed
                // together, so the gaps between islands stay click-through.
                HRGN desired = CreateRectRgn(d.rects[0].left, d.rects[0].top,
                                             d.rects[0].right, d.rects[0].bottom);
                for (size_t i = 1; i < d.rects.size(); i++) {
                    HRGN piece =
                        CreateRectRgn(d.rects[i].left, d.rects[i].top,
                                      d.rects[i].right, d.rects[i].bottom);
                    CombineRgn(desired, desired, piece, RGN_OR);
                    DeleteObject(piece);
                }
                // Apply only when it actually differs from the current region
                // (avoids a relayout feedback loop). Handles multi-rect regions.
                HRGN cur = CreateRectRgn(0, 0, 0, 0);
                bool hasCur = GetWindowRgn(hWnd, cur) != ERROR;
                if (hasCur && EqualRgn(cur, desired)) {
                    DeleteObject(desired);
                } else {
                    // The system owns the region after a successful call.
                    SetWindowRgn(hWnd, desired, TRUE);
                }
                DeleteObject(cur);
            } else {
                RECT box{};
                if (GetWindowRgnBox(hWnd, &box) != ERROR) {
                    SetWindowRgn(hWnd, nullptr, TRUE);
                }
            }
        }
        return 0;
    }

    if (uMsg == WM_NCDESTROY) {
        std::lock_guard<std::mutex> lk(g_mutex);
        g_desired.erase(hWnd);
        // The Windhawk subclass wrapper removes the subclass itself on
        // WM_NCDESTROY; the worker prunes g_subclassed when the window vanishes.
    }

    return DefSubclassProc(hWnd, uMsg, wParam, lParam);
}

// Includes only real, visible taskbar content: the app-button frame, the task
// list, and the system-tray buttons. Deliberately excludes full-window input
// hosts (CoreWindow / InputSite) and the parked, empty TrayNotifyWnd.
static bool IsDockContentClass(std::wstring_view cn) {
    if (cn.find(L"Taskbar") != std::wstring_view::npos) return true;
    if (cn.find(L"MSTaskList") != std::wstring_view::npos) return true;
    if (cn.rfind(L"SystemTray.", 0) == 0) return true;
    return false;
}

// Attempts to resolve an element's bounding rect via the MSAA bridge
// (LegacyIAccessible / IAccessible::accLocation). Some automation peers
// (e.g. the Win11 clock/notification button on some builds) return no UIA
// bounding rectangle at all while remaining visible and clickable; the MSAA
// path is computed differently and sometimes still knows the geometry.
static bool TryLegacyAccessibleRect(IUIAutomationElement* el, RECT* out) {
    IUnknown* patUnk = nullptr;
    if (FAILED(el->GetCurrentPattern(UIA_LegacyIAccessiblePatternId,
                                     &patUnk)) ||
        !patUnk) {
        return false;
    }
    IUIAutomationLegacyIAccessiblePattern* pat = nullptr;
    HRESULT hr = patUnk->QueryInterface(IID_PPV_ARGS(&pat));
    patUnk->Release();
    if (FAILED(hr) || !pat) {
        return false;
    }
    IAccessible* acc = nullptr;
    hr = pat->GetIAccessible(&acc);
    pat->Release();
    if (FAILED(hr) || !acc) {
        return false;
    }
    long l = 0, t = 0, w = 0, h = 0;
    VARIANT self;
    VariantInit(&self);
    self.vt = VT_I4;
    self.lVal = CHILDID_SELF;
    hr = acc->accLocation(&l, &t, &w, &h, self);
    acc->Release();
    if (FAILED(hr) || w <= 0 || h <= 0) {
        return false;
    }
    *out = RECT{l, t, l + w, t + h};
    return true;
}

// Result of scanning the taskbar's automation tree for dock content.
struct DockScan {
    std::vector<RECT> items;  // measurable dock content, screen px
    // Ghosts: dock-content elements that exist in the tree but expose no
    // geometry through any channel (UIA bounding rect and MSAA both fail).
    // Each records the rect of the nearest preceding measurable dock element
    // in document order, so the caller can reserve space on that side.
    struct Ghost {
        bool hasPrev;
        RECT prevRect;
    };
    std::vector<Ghost> ghosts;
    bool hasLastValid = false;
    RECT lastValid{};
    LONG dockTop = MAXLONG;
    LONG dockBottom = MINLONG;
};

// Manual depth-first walk. FindAll(TreeScope_Subtree) aborts the whole query
// at the first faulty automation peer, silently hiding every element after
// it (observed with the Win11 clock/notification button) -- a per-node walk
// with per-call error handling keeps going past broken subtrees.
static void WalkDockContent(IUIAutomationTreeWalker* walker,
                            IUIAutomationElement* node,
                            LONG winWidth,
                            int depth,
                            int& budget,
                            DockScan& scan) {
    if (!node || depth > 24 || budget <= 0) {
        return;
    }
    budget--;

    BSTR cn = nullptr;
    bool include = false;
    if (SUCCEEDED(node->get_CurrentClassName(&cn)) && cn) {
        include = IsDockContentClass(cn);
        SysFreeString(cn);
    }

    if (include) {
        RECT r{};
        bool haveRect =
            (SUCCEEDED(node->get_CurrentBoundingRectangle(&r)) &&
             RectValid(r)) ||
            (TryLegacyAccessibleRect(node, &r) && RectValid(r));
        if (haveRect) {
            // Ignore any element at/above the container-width threshold:
            // that's a full-width background/host, not visible dock content.
            if ((r.right - r.left) * 100 <
                winWidth * g_settings.maxContentWidthPercent) {
                scan.items.push_back(r);
                scan.hasLastValid = true;
                scan.lastValid = r;
                if (r.top < scan.dockTop) scan.dockTop = r.top;
                if (r.bottom > scan.dockBottom) scan.dockBottom = r.bottom;
            }
        } else {
            scan.ghosts.push_back({scan.hasLastValid, scan.lastValid});
        }
    }

    IUIAutomationElement* child = nullptr;
    if (SUCCEEDED(walker->GetFirstChildElement(node, &child)) && child) {
        IUIAutomationElement* cur = child;
        while (cur) {
            WalkDockContent(walker, cur, winWidth, depth + 1, budget, scan);
            IUIAutomationElement* next = nullptr;
            if (FAILED(walker->GetNextSiblingElement(cur, &next))) {
                next = nullptr;
            }
            cur->Release();
            cur = next;
            if (budget <= 0 && cur) {
                cur->Release();
                break;
            }
        }
    }
}

// Measures the visible dock content and groups it into one or more islands by
// horizontal gap. Outputs the taskbar window rect plus one bounding box per
// island (physical px, all sharing the dock's common top/bottom). Returns false
// if nothing measurable is found (caller then falls safe to no region).
static bool ComputeDock(IUIAutomationElement* root, HWND hWnd, RECT& winOut,
                        std::vector<RECT>& islandsOut) {
    if (FAILED(root->get_CurrentBoundingRectangle(&winOut)) ||
        !RectValid(winOut)) {
        return false;
    }
    const LONG winWidth = winOut.right - winOut.left;

    IUIAutomationTreeWalker* walker = nullptr;
    if (FAILED(g_uia->get_RawViewWalker(&walker)) || !walker) {
        return false;
    }

    DockScan scan;
    int budget = 512;
    WalkDockContent(walker, root, winWidth, 0, budget, scan);
    walker->Release();

    if (scan.items.empty() || scan.dockTop >= scan.dockBottom) {
        return false;
    }

    // Left-to-right, splitting into a new island wherever the gap to the next
    // element exceeds the threshold. Works for any island count (1..N): a single
    // dock yields one rect, app+tray yields two, widgets+apps+tray yields three.
    std::sort(scan.items.begin(), scan.items.end(),
              [](const RECT& a, const RECT& b) { return a.left < b.left; });

    islandsOut.clear();
    LONG islLeft = scan.items[0].left;
    LONG islRight = scan.items[0].right;
    for (size_t i = 1; i < scan.items.size(); i++) {
        if (scan.items[i].left - islRight > g_settings.islandGapPx) {
            islandsOut.push_back(
                {islLeft, scan.dockTop, islRight, scan.dockBottom});
            islLeft = scan.items[i].left;
            islRight = scan.items[i].right;
        } else if (scan.items[i].right > islRight) {
            islRight = scan.items[i].right;
        }
    }
    islandsOut.push_back({islLeft, scan.dockTop, islRight, scan.dockBottom});

    // Ghost accommodation: an element that is present but unmeasurable still
    // occupies visual space next to its measurable neighbor. Reserve a
    // DPI-scaled allowance on that side so it is never clipped -- worst case
    // some empty strip stays clickable, which beats shearing real content.
    if (!scan.ghosts.empty() && g_settings.ghostAllowance > 0) {
        UINT dpi = GetDpiForWindow(hWnd);
        if (!dpi) {
            dpi = 96;
        }
        const LONG allowance = MulDiv(g_settings.ghostAllowance, dpi, 96);
        for (const auto& ghost : scan.ghosts) {
            if (ghost.hasPrev) {
                for (RECT& isl : islandsOut) {
                    if (ghost.prevRect.left >= isl.left &&
                        ghost.prevRect.right <= isl.right) {
                        LONG want = ghost.prevRect.right + allowance;
                        if (want > isl.right) {
                            isl.right = want;
                        }
                        break;
                    }
                }
            } else {
                // Ghost precedes all measurable content: reserve to the left
                // of the first island instead.
                RECT& isl = islandsOut.front();
                isl.left -= allowance;
            }
        }
    }

    return !islandsOut.empty();
}

static std::vector<HWND> EnumTaskbars() {
    std::vector<HWND> v;
    EnumWindows(
        [](HWND hWnd, LPARAM lParam) -> BOOL {
            DWORD pid = 0;
            GetWindowThreadProcessId(hWnd, &pid);
            if (pid != GetCurrentProcessId()) {
                return TRUE;
            }
            WCHAR cls[32];
            if (!GetClassNameW(hWnd, cls, ARRAYSIZE(cls))) {
                return TRUE;
            }
            if (wcscmp(cls, L"Shell_TrayWnd") == 0 ||
                wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0) {
                reinterpret_cast<std::vector<HWND>*>(lParam)->push_back(hWnd);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&v));
    return v;
}

static void UpdateWindowRegion(HWND hWnd) {
    DesiredRegion d{};
    d.apply = false;

    IUIAutomationElement* root = nullptr;
    if (SUCCEEDED(g_uia->ElementFromHandle(hWnd, &root)) && root) {
        RECT win{};
        std::vector<RECT> islands;
        if (ComputeDock(root, hWnd, win, islands)) {
            const LONG ww = win.right - win.left;
            const LONG wh = win.bottom - win.top;
            // The padding covers the styled dock's own chrome (background
            // padding, borders) beyond the measured content. That chrome is
            // authored in DIPs, so scale by the monitor's DPI -- a raw-px
            // value that clears the dock edge at 100% clips it at 125%+.
            UINT dpi = GetDpiForWindow(hWnd);
            if (!dpi) {
                dpi = 96;
            }
            const LONG hPad = MulDiv(g_settings.horizontalPadding, dpi, 96);
            for (const RECT& isl : islands) {
                LONG left = isl.left - win.left - hPad;
                LONG right = isl.right - win.left + hPad;
                // Islands span the window's full height: click-through only
                // ever reclaims the horizontal strips beside/between islands,
                // and SetWindowRgn clips rendering too -- a content-height
                // rect would shave the dock background's vertical margins,
                // borders, and rounded corners (measured content sits a few
                // px inside the styled background).
                LONG top = 0;
                LONG bottom = wh;
                if (left < 0) left = 0;
                if (right > ww) right = ww;
                // Snap an outer edge that sits against the window edge flush to
                // it, so an edge-anchored pill (e.g. the right-aligned tray) is
                // never clipped regardless of per-monitor DPI.
                if (left <= kEdgeSnapPx) left = 0;
                if (right >= ww - kEdgeSnapPx) right = ww;
                if (right > left && bottom > top) {
                    d.rects.push_back({left, top, right, bottom});
                }
            }
            // Worth clipping only if there is genuine empty space: more than one
            // island, or a single island that doesn't fill the whole window.
            if (d.rects.size() > 1) {
                d.apply = true;
            } else if (d.rects.size() == 1) {
                const RECT& r = d.rects[0];
                if (r.left > 0 || r.right < ww || r.top > 0 || r.bottom < wh) {
                    d.apply = true;
                }
            }
        }
        root->Release();
    }

    {
        std::lock_guard<std::mutex> lk(g_mutex);
        g_desired[hWnd] = d;
    }
    PostMessageW(hWnd, GetSyncMsg(), 0, 0);
}

static DWORD WINAPI WorkerProc(LPVOID) {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr,
                                CLSCTX_INPROC_SERVER, IID_IUIAutomation,
                                reinterpret_cast<void**>(&g_uia))) ||
        !g_uia) {
        Wh_Log(L"Failed to create UIAutomation instance");
        if (SUCCEEDED(hrCo)) {
            CoUninitialize();
        }
        return 0;
    }

    while (WaitForSingleObject(g_stopEvent, g_settings.pollIntervalMs) ==
           WAIT_TIMEOUT) {
        std::vector<HWND> tbs = EnumTaskbars();
        std::unordered_set<HWND> present(tbs.begin(), tbs.end());

        for (auto it = g_subclassed.begin(); it != g_subclassed.end();) {
            if (!present.count(*it)) {
                it = g_subclassed.erase(it);
            } else {
                ++it;
            }
        }

        for (HWND h : tbs) {
            if (!g_subclassed.count(h)) {
                if (WindhawkUtils::SetWindowSubclassFromAnyThread(
                        h, TaskbarSubclassProc, 0)) {
                    g_subclassed.insert(h);
                }
            }
            UpdateWindowRegion(h);
        }
    }

    // Teardown: clear regions on their own UI threads, then unsubclass.
    for (HWND h : g_subclassed) {
        {
            std::lock_guard<std::mutex> lk(g_mutex);
            g_desired[h] = {false, {}};
        }
        SendMessageW(h, GetSyncMsg(), 0, 0);
        WindhawkUtils::RemoveWindowSubclassFromAnyThread(h, TaskbarSubclassProc);
    }
    g_subclassed.clear();
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        g_desired.clear();
    }

    g_uia->Release();
    g_uia = nullptr;
    if (SUCCEEDED(hrCo)) {
        CoUninitialize();
    }
    return 0;
}

static void LoadSettings() {
    g_settings.pollIntervalMs = Wh_GetIntSetting(L"pollIntervalMs");
    if (g_settings.pollIntervalMs < 50) g_settings.pollIntervalMs = 50;
    if (g_settings.pollIntervalMs > 2000) g_settings.pollIntervalMs = 2000;

    g_settings.horizontalPadding = Wh_GetIntSetting(L"horizontalPadding");
    if (g_settings.horizontalPadding < 0) g_settings.horizontalPadding = 0;

    g_settings.ghostAllowance = Wh_GetIntSetting(L"ghostAllowance");
    if (g_settings.ghostAllowance < 0) g_settings.ghostAllowance = 0;
    if (g_settings.ghostAllowance > 600) g_settings.ghostAllowance = 600;

    g_settings.maxContentWidthPercent =
        Wh_GetIntSetting(L"maxContentWidthPercent");
    if (g_settings.maxContentWidthPercent < 10)
        g_settings.maxContentWidthPercent = 10;
    if (g_settings.maxContentWidthPercent > 100)
        g_settings.maxContentWidthPercent = 100;

    g_settings.islandGapPx = Wh_GetIntSetting(L"islandGapPx");
    if (g_settings.islandGapPx < 8) g_settings.islandGapPx = 8;
    if (g_settings.islandGapPx > 4000) g_settings.islandGapPx = 4000;
}

BOOL Wh_ModInit() {
    Wh_Log(L"Init");
    LoadSettings();

    g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_stopEvent) {
        return FALSE;
    }

    g_workerThread = CreateThread(nullptr, 0, WorkerProc, nullptr, 0, nullptr);
    if (!g_workerThread) {
        CloseHandle(g_stopEvent);
        g_stopEvent = nullptr;
        return FALSE;
    }
    return TRUE;
}

void Wh_ModUninit() {
    Wh_Log(L"Uninit");
    if (g_stopEvent) {
        SetEvent(g_stopEvent);
    }
    if (g_workerThread) {
        WaitForSingleObject(g_workerThread, 5000);
        CloseHandle(g_workerThread);
        g_workerThread = nullptr;
    }
    if (g_stopEvent) {
        CloseHandle(g_stopEvent);
        g_stopEvent = nullptr;
    }
}

void Wh_ModSettingsChanged() {
    Wh_Log(L"SettingsChanged");
    LoadSettings();
}
