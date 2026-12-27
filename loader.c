/* MegaLoader: loads our own mods into Megaton Rainfall.
 *
 * The game asks Windows for dinput8.dll. This file has that name and sits in
 * the game folder, so it is loaded first; it passes everything on to the real
 * one. No game file is changed. Delete dinput8.dll to remove the loader.
 *
 * Nothing here depends on addresses inside the game. */
#define COBJMACROS
#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <d3d11.h>
#include <dinput.h>
#include <stdarg.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "megaloader.h"

#define GAME_EXE "MegatonRainfall.exe"
#define MAX_CALLBACKS 32
#define COUNT_OF(list) ((int)(sizeof(list) / sizeof *(list)))
#define GRACE_MS 100            /* a key counts as let go after this long up */

static HMODULE self;
static char folder[MAX_PATH];   /* the game folder, ending in a backslash */
static CRITICAL_SECTION lock;
static int active;

/* ------------------------------------------------------------------ log */
static void log_line(const char *format, ...)
{
    static FILE *file;          /* stays open: opening it takes 50 times longer than writing a line */
    char path[MAX_PATH + 32], line[1024];
    va_list args;
    SYSTEMTIME t;
    va_start(args, format);
    vsnprintf(line, sizeof line, format, args);
    va_end(args);
    if (!file) {
        snprintf(path, sizeof path, "%sMods\\loader_log.txt", folder);
        if (!(file = fopen(path, "a"))) return;
    }
    GetLocalTime(&t);
    fprintf(file, "%02d:%02d:%02d.%03d %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, line);
    fflush(file);               /* so nothing is missing after a crash */
}

/* Keeps one older log, so the file can't grow without end. */
static void trim_log(void)
{
    char path[MAX_PATH + 32], older[MAX_PATH + 32];
    WIN32_FILE_ATTRIBUTE_DATA info;
    snprintf(path, sizeof path, "%sMods\\loader_log.txt", folder);
    snprintf(older, sizeof older, "%sMods\\loader_log_old.txt", folder);
    if (GetFileAttributesExA(path, GetFileExInfoStandard, &info) && info.nFileSizeLow > 2000000)
        MoveFileExA(path, older, MOVEFILE_REPLACE_EXISTING);
}

/* Replaces one entry in a table of functions and returns the old one. */
static void *swap_pointer(void **slot, void *with)
{
    DWORD old;
    void *was = *slot;
    if (was == with) return NULL;
    if (!VirtualProtect(slot, sizeof *slot, PAGE_EXECUTE_READWRITE, &old)) return NULL;
    *slot = with;
    VirtualProtect(slot, sizeof *slot, old, &old);
    return was;
}

/* ----------------------------------------------------------- keys, frames */
static void (*callbacks[MAX_CALLBACKS])(void);
static int callback_count, block_keys;
static BYTE down[256], pressed[256], hidden[256];
static DWORD last_down[256];
static unsigned frames;
static LONGLONG last_frame, clock_now(void);

#ifdef LOADER_TEST
__declspec(dllexport) BYTE test_keys[256], test_away;
#endif

static int key_held(int key) { return key >= 0 && key < 256 && down[key]; }
static int key_pressed(int key) { return key >= 0 && key < 256 && pressed[key]; }
static void block_game_keys(int on) { block_keys = on; }
static void hide_key(int key, int on) { if (key >= 0 && key < 256) hidden[key] = on != 0; }

static void on_frame(void (*function)(void))
{
    if (function && callback_count < MAX_CALLBACKS) callbacks[callback_count++] = function;
}

static void guard_done(void);

/* Keys and mouse buttons go in the log, but only while the game is in front:
 * nothing typed in another program is ever looked at. */
static void read_vr(void);
static int vr_ready(void), sign_shown, float_sign(void);
static int game_in_front(void)
{
#ifdef LOADER_TEST
    return 1;
#else
    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    return process == GetCurrentProcessId();
#endif
}

static void log_input(int key, int is, DWORD now)
{
    static DWORD since[256];
    char name[64];
    if (is) since[key] = now;
    if (!GetKeyNameTextA((key & 0x7f) << 16 | (key & 0x80) << 17, name, sizeof name)) snprintf(name, sizeof name, "key 0x%02X", key);
    if (is) log_line("key down: %s", name);
    else log_line("key up: %s (held %.1f s)", name, (now - since[key]) / 1000.0);
}

static void log_mouse(DWORD now)
{
    static const struct { int code; const char *name; } buttons[] = {
        {VK_LBUTTON, "left"}, {VK_RBUTTON, "right"}, {VK_MBUTTON, "middle"}, {VK_XBUTTON1, "side 1"}, {VK_XBUTTON2, "side 2"}};
    static DWORD since[5];
    static BYTE was[5];
    int i;
    for (i = 0; i < 5; i++) {
        BYTE is = (GetAsyncKeyState(buttons[i].code) & 0x8000) != 0;
        if (is == was[i]) continue;
        was[i] = is;
        if (is) { since[i] = now; log_line("mouse down: %s", buttons[i].name); }
        else log_line("mouse up: %s (held %.1f s)", buttons[i].name, (now - since[i]) / 1000.0);
    }
}

static void new_frame(const BYTE *keys)
{
    DWORD now = GetTickCount();
    int i, front = game_in_front();
    if (front) log_mouse(now);
    for (i = 0; i < 256; i++) {
        BYTE is;
        if (keys[i] & 0x80) last_down[i] = now ? now : 1;
        is = last_down[i] && now - last_down[i] < GRACE_MS;
        pressed[i] = is && !down[i];
        if (front && is != down[i]) log_input(i, is, now);
        down[i] = is;
    }
    if (++frames >= 600 && frames % 60 == 0) guard_done();
    read_vr();
    for (i = 0; i < callback_count; i++) callbacks[i]();
    if (sign_shown && vr_ready()) float_sign();
    last_frame = clock_now();
}

/* ------------------------------------------------------------ the headset
 * The game talks to SteamVR by itself. This asks the same openvr_api.dll for a sign in front of the player's eyes, for the
 * text, and for the controllers' buttons. SteamVR gives out its functions as plain lists; the numbers are places in those. */
#define VR_OVERLAY       "FnTable:IVROverlay_018"
#define VR_SYSTEM        "FnTable:IVRSystem_019"
enum { MAKE_SIGN = 1, SIGN_ERROR = 9, SIGN_ORDER = 20, SIGN_WIDTH = 22, SIGN_IN_ROOM = 33, SIGN_ON_DEVICE = 35, SIGN_SHOW = 41, SIGN_HIDE = 42, SIGN_PICTURE = 60 };
enum { DEVICE_POSES = 11, DEVICE_ROLE = 19, DEVICE_CLASS = 20, DEVICE_STATE = 34, DEVICE_STATE_POSE = 35 };
#define VR_CONTROLLER    2              /* a class of device */
#define VR_DEVICES       16             /* the first ones are enough: headset, base stations and controllers */
#define STICK_FAR        0.6f
typedef struct { DWORD number; unsigned __int64 pressed, touched; struct { float x, y; } axis[5]; } VrState;
static HBITMAP draw_text(const char *text, int size, UINT *w, UINT *h, DWORD **pixels);
typedef BYTE (__thiscall *VrStateFn)(void *, DWORD, VrState *, DWORD);
typedef BYTE (__thiscall *VrStatePoseFn)(void *, int, DWORD, VrState *, DWORD, void *);
static VrStateFn real_vr_state;
static VrStatePoseFn real_vr_state_pose;
static void **vr_system, **vr_overlay;
static DWORD (__cdecl *vr_token)(void);
static DWORD vr_started;
static unsigned vr_held;
static volatile int vr_blocked, vr_waiting, vr_failed;
static volatile DWORD vr_asking;        /* the thread that is asking for the mods, which always get an answer */

static BYTE __thiscall my_vr_state(void *, DWORD, VrState *, DWORD), __thiscall my_vr_state_pose(void *, int, DWORD, VrState *, DWORD, void *);
/* 1 once the game has started SteamVR. It looks again now and then, because that can take a while. */
static int find_headset(void)
{
    static DWORD next;
    HMODULE dll;
    void *(__cdecl *get)(const char *, int *), **game, **found;
    int error = 0;
    if ((int)(GetTickCount() - next) < 0) return 0;
    next = GetTickCount() + 1000;
    if (!(dll = GetModuleHandleA("openvr_api.dll"))) return 0;
    vr_token = (void *)GetProcAddress(dll, "VR_GetInitToken");
    get = (void *)GetProcAddress(dll, "VR_GetGenericInterface");
    if (!vr_token || !get || !vr_token()) return 0;
    vr_overlay = get(VR_OVERLAY, &error);
    if (!vr_overlay || error) { vr_failed = 1; log_line("headset: no signs, error %d", error); return 0; }
    game = get(VR_SYSTEM + 8, &error);          /* the same thing the way the game has it: an object with a table */
    found = get(VR_SYSTEM, &error);
    if (!found || error) { vr_failed = 1; log_line("headset: no controllers, error %d", error); return 0; }
    if (game) {
        real_vr_state = (VrStateFn)swap_pointer(&(*(void ***)game)[DEVICE_STATE], my_vr_state);
        real_vr_state_pose = (VrStatePoseFn)swap_pointer(&(*(void ***)game)[DEVICE_STATE_POSE], my_vr_state_pose);
    }
    vr_started = vr_token();
    vr_system = found;          /* last: from here on it's used */
    log_line("headset connected%s", real_vr_state ? "" : ", but the game keeps seeing the controllers");
    return 1;
}

/* The game's own thread and the one that draws both ask, so only one of them at a time does the looking. */
static int vr_ready(void)
{
    static volatile LONG looking;
    int ready = 0;
    if (vr_failed || InterlockedExchange(&looking, 1)) return 0;        /* the next frame asks again */
    if (!vr_system) ready = find_headset();
    else if (vr_token() == vr_started) ready = 1;
    else { log_line("headset gone"); vr_failed = 1; vr_held = 0; vr_blocked = vr_waiting = 0; }   /* its number changes when SteamVR stops */
    InterlockedExchange(&looking, 0);
    return ready;
}

/* The controllers rest, as far as the game knows, while a mod uses them. */
static void rest_vr(VrState *state, DWORD size)
{
    if (!state || size < sizeof *state || !(vr_blocked || vr_waiting) || vr_asking == GetCurrentThreadId()) return;
    state->pressed = state->touched = 0;
    memset(state->axis, 0, sizeof state->axis);
}
static BYTE __attribute__((thiscall, force_align_arg_pointer)) my_vr_state(void *system, DWORD device, VrState *state, DWORD size)
{
    BYTE result = real_vr_state(system, device, state, size);
    rest_vr(state, size);
    return result;
}
static BYTE __attribute__((thiscall, force_align_arg_pointer)) my_vr_state_pose(void *system, int from, DWORD device, VrState *state, DWORD size, void *pose)
{
    BYTE result = real_vr_state_pose(system, from, device, state, size, pose);
    rest_vr(state, size);
    return result;
}

static void read_vr(void)
{
    static unsigned __int64 before[VR_DEVICES];
    static int logged;
    unsigned now = 0;
    int clicks = 0;
    DWORD i;
    if (!vr_ready()) return;
    vr_asking = GetCurrentThreadId();
    for (i = 1; i < VR_DEVICES; i++) {
        VrState state = {0};
        int k;
        if (((int (WINAPI *)(DWORD))vr_system[DEVICE_CLASS])(i) != VR_CONTROLLER) continue;
        if (!((BYTE (WINAPI *)(DWORD, VrState *, DWORD))vr_system[DEVICE_STATE])(i, &state, sizeof state)) continue;
        if (state.pressed != before[i] && logged < 200) {
            logged++;
            log_line("controller %lu (%s): buttons %08lx%08lx, sticks %.1f %.1f, %.1f, %.1f", i, ((int (WINAPI *)(DWORD))vr_system[DEVICE_ROLE])(i) == 1 ? "left" : "right",
                     (DWORD)(state.pressed >> 32), (DWORD)state.pressed, state.axis[0].x, state.axis[0].y, state.axis[1].x, state.axis[2].x);
        }
        before[i] = state.pressed;
        if (state.pressed >> 32 & 1) clicks++;
        if (state.axis[0].y > STICK_FAR) now |= VR_UP;
        if (state.axis[0].y < -STICK_FAR) now |= VR_DOWN;
        if (state.axis[0].x > STICK_FAR) now |= VR_RIGHT;
        if (state.axis[0].x < -STICK_FAR) now |= VR_LEFT;
        for (k = 0; k < 64; k++) if (state.pressed >> k & 1) now |= k == 33 ? VR_TRIGGER : k == 1 ? VR_UPPER : k == 7 ? VR_LOWER : VR_OTHER;
    }
    vr_asking = 0;
    if (clicks > 1) now |= VR_BOTH_STICKS;
    vr_held = now;
    if (vr_waiting && !now) vr_waiting = 0;
}
static unsigned vr_buttons(void) { return vr_held; }
/* When it's over, the game only gets the controllers back once every button is up. */
static void block_vr(int on)
{
    if (vr_blocked && !on) vr_waiting = 1;
    vr_blocked = on != 0;
}

/* The text floats in the room, straight ahead and a bit down. It stays where it is while he looks around on it, and
 * glides after him when he turns further away. It never tilts. */
#define SIGN_FAR         1.8f           /* meters */
#define SIGN_LOOSE       0.26f          /* radians, 15 degrees: this far he can look away before it follows, */
#define SIGN_CLOSE       0.03f          /* until it's this close again */
#define SIGN_SPEED       4.0f           /* how fast it glides: this many times the way that's left, each second */
#define ROOM             1              /* measured from the floor */
typedef struct { float at[3][4], speed[3], turn[3]; int result; BYTE valid, connected; } VrPose;
static unsigned __int64 vr_sign;
static float sign_down;
static int sign_shown, sign_new, sign_moving;
static LONGLONG clock_now(void);
static float length_of(const float *v) { return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
static int float_sign(void)
{
    static float way[3], head[3];           /* from the head to the sign, and the head itself, both smoothed */
    static LONGLONG before, per_second;
    float want[3], at[3][4], seconds, share, away, size, flat;
    VrPose pose;
    LONGLONG now = clock_now();
    int k;
    memset(&pose, 0, sizeof pose);
    ((void (WINAPI *)(int, float, VrPose *, DWORD))vr_system[DEVICE_POSES])(ROOM, 0, &pose, 1);
    if (!pose.valid) return 0;
    if (!per_second) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); per_second = f.QuadPart; }
    seconds = (float)(now - before) / per_second;
    before = now;
    for (k = 0; k < 3; k++) want[k] = -pose.at[k][2];        /* a headset looks along its -z */
    flat = sqrtf(want[0] * want[0] + want[2] * want[2]);
    if (flat < 0.3f) {                                      /* straight up or down says nothing about where ahead is */
        if (sign_new) { want[0] = -pose.at[0][1] * want[1]; want[2] = -pose.at[2][1] * want[1]; flat = sqrtf(want[0] * want[0] + want[2] * want[2]); }
        else { want[0] = way[0]; want[2] = way[2]; flat = sqrtf(way[0] * way[0] + way[2] * way[2]); }
        if (flat < 0.01f) return 0;
        want[1] = want[1] > 0 ? 0.9f : -0.9f;
        want[0] *= 0.44f / flat; want[2] *= 0.44f / flat;
    }
    want[1] -= sign_down / SIGN_FAR;
    size = length_of(want);
    for (k = 0; k < 3; k++) want[k] /= size;
    if (sign_new || seconds > 1) {
        memcpy(way, want, sizeof way);
        for (k = 0; k < 3; k++) head[k] = pose.at[k][3];
        sign_new = sign_moving = 0;
    }
    away = acosf(fminf(1, way[0] * want[0] + way[1] * want[1] + way[2] * want[2]));
    if (away > SIGN_LOOSE) sign_moving = 1;
    if (away < SIGN_CLOSE) sign_moving = 0;
    share = 1 - expf(-SIGN_SPEED * seconds);
    for (k = 0; k < 3; k++) {
        head[k] += (pose.at[k][3] - head[k]) * share;
        if (sign_moving) way[k] += (want[k] - way[k]) * share;
    }
    size = length_of(way);
    if (size < 0.1f) { sign_new = 1; return 1; }            /* he turned right around: it starts again in front */
    for (k = 0; k < 3; k++) way[k] /= size;
    flat = sqrtf(way[0] * way[0] + way[2] * way[2]);
    if (flat < 0.01f) return 1;
    /* its front looks at him: z is towards him, x to his right, y up */
    at[0][2] = -way[0]; at[1][2] = -way[1]; at[2][2] = -way[2];
    at[0][0] = -way[2] / flat; at[1][0] = 0; at[2][0] = way[0] / flat;
    at[0][1] = at[1][2] * at[2][0] - at[2][2] * at[1][0];
    at[1][1] = at[2][2] * at[0][0] - at[0][2] * at[2][0];
    at[2][1] = at[0][2] * at[1][0] - at[1][2] * at[0][0];
    for (k = 0; k < 3; k++) at[k][3] = head[k] + way[k] * SIGN_FAR;
    return !((int (WINAPI *)(unsigned __int64, int, void *))vr_overlay[SIGN_IN_ROOM])(vr_sign, ROOM, at);
}

static void show_vr_text(const char *text)
{
    static char shown[4096];
    float at[3][4] = {{1, 0, 0, 0}, {0, 1, 0, -0.1f}, {0, 0, 1, -1.8f}};
    const char *c;
    DWORD *pixels;
    HBITMAP bitmap;
    UINT w, h;
    int lines = 1, error;
    if (!strcmp(text, shown) || !vr_ready()) return;
    snprintf(shown, sizeof shown, "%s", text);
#define SIGN(place, ...) ((int (WINAPI *)(unsigned __int64, __VA_ARGS__))vr_overlay[place])
    if (!vr_sign) {
        if ((error = ((int (WINAPI *)(const char *, const char *, unsigned __int64 *))vr_overlay[MAKE_SIGN])("megaloader.text", "MegaLoader", &vr_sign))) {
            log_line("headset: can't make a vr_sign, %s", ((const char *(WINAPI *)(int))vr_overlay[SIGN_ERROR])(error));
            vr_failed = 1; vr_sign = 0;
            return;
        }
        SIGN(SIGN_ORDER, DWORD)(vr_sign, 10);
    }
    if (!*text) { ((int (WINAPI *)(unsigned __int64))vr_overlay[SIGN_HIDE])(vr_sign); sign_shown = 0; return; }
    if (!(bitmap = draw_text(text, 28, &w, &h, &pixels))) return;
    for (c = text; *c; c++) lines += *c == '\n';
    sign_down = lines < 4 ? 0.45f : 0.1f;       /* a message: out of the way */
    at[1][3] = -sign_down;
    if (!sign_shown) sign_new = 1;
    error = SIGN(SIGN_PICTURE, void *, DWORD, DWORD, DWORD)(vr_sign, pixels, w, h, 4);
    if (!error) error = SIGN(SIGN_WIDTH, float)(vr_sign, w * 0.0014f);
    if (!error && !float_sign()) error = SIGN(SIGN_ON_DEVICE, DWORD, void *)(vr_sign, 0, at);         /* the headset is not seen: stuck to it */
    if (!error) sign_shown = 1;
    if (!error) error = ((int (WINAPI *)(unsigned __int64))vr_overlay[SIGN_SHOW])(vr_sign);
    DeleteObject(bitmap);
    if (error) log_line("headset: the text can't be shown, %s", ((const char *(WINAPI *)(int))vr_overlay[SIGN_ERROR])(error));
#undef SIGN
}

typedef HRESULT (WINAPI *GetStateFn)(IDirectInputDevice8A *, DWORD, void *);
typedef HRESULT (WINAPI *CreateDeviceFn)(IDirectInput8A *, REFGUID, IDirectInputDevice8A **, IUnknown *);
/* The game doesn't read the keyboard while another window is in front, and with a headset on that is
 * normal. It still asks Windows for the window in front every time, so mods get their frame there. */
typedef HWND (WINAPI *ForegroundFn)(void);
static ForegroundFn real_foreground;
static LONGLONG last_frame;
static LONGLONG clock_now(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static HWND WINAPI my_foreground(void)
{
    static const BYTE no_keys[256];
    static LONGLONG per_ms;
    static int told;
    HWND window = real_foreground();
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
#ifdef LOADER_TEST
    process = test_away ? 0 : GetCurrentProcessId();
#endif
    if (process == GetCurrentProcessId()) return window;
    if (!per_ms) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); per_ms = f.QuadPart / 1000; }
    if (clock_now() - last_frame < 3 * per_ms) return window;       /* it can ask more than once in a frame */
    if (!told) log_line("another window is in front, mods carry on without the keyboard");
    told = 1;
    new_frame(no_keys);
    return window;
}

static GetStateFn real_get_state;
static CreateDeviceFn real_create_device;

static HRESULT WINAPI my_get_state(IDirectInputDevice8A *device, DWORD size, void *data)
{
    HRESULT result = real_get_state(device, size, data);
    if (size != 256 || !data) return result;        /* only the keyboard */
#ifdef LOADER_TEST
    memcpy(data, test_keys, 256);
    result = DI_OK;
#endif
    if (SUCCEEDED(result)) {
        new_frame(data);
        if (block_keys) {
            memset(data, 0, 256);
        } else {
            int i;
            for (i = 0; i < 256; i++) if (hidden[i]) ((BYTE *)data)[i] = 0;
        }
    }
    return result;
}

static HRESULT WINAPI my_create_device(IDirectInput8A *input, REFGUID which,
                                       IDirectInputDevice8A **device, IUnknown *outer)
{
    HRESULT result = real_create_device(input, which, device, outer);
    if (SUCCEEDED(result) && device && *device && !real_get_state) {
        real_get_state = (GetStateFn)swap_pointer((void **)&(*device)->lpVtbl->GetDeviceState, my_get_state);
        log_line(real_get_state ? "keyboard connected" : "could not connect to the keyboard");
    }
    return result;
}

/* --------------------------------------------------------- text on screen */
static char wanted[4096];
static int text_changed;

static void show_text(const char *text)
{
    EnterCriticalSection(&lock);
    if (strcmp(wanted, text ? text : "") != 0) {
        snprintf(wanted, sizeof wanted, "%s", text ? text : "");
        text_changed = 1;
    }
    LeaveCriticalSection(&lock);
}

/* ---- pictures in the corners. The lock guards all of it but the views, which only the drawing thread uses. */
static struct { DWORD *pixels; int w, h, changed, vr_changed; float size; } corners[TOP_MIDDLE + 1];       /* TOP_LEFT and the others */
static ID3D11ShaderResourceView *corner_views[COUNT_OF(corners)];
static void show_picture(int corner, const unsigned *pixels, int w, int h, float size)
{
    DWORD *copy = NULL, *old;
    if (corner < 0 || corner >= COUNT_OF(corners)) return;
    if (pixels && w > 0 && h > 0 && w <= 4096 && h <= 4096 && size > 0 && (copy = malloc(w * h * 4))) memcpy(copy, pixels, w * h * 4);
    EnterCriticalSection(&lock);
    old = corners[corner].pixels;
    if (old || copy) corners[corner].changed = corners[corner].vr_changed = 1;
    corners[corner].pixels = copy;
    corners[corner].w = w; corners[corner].h = h;
    corners[corner].size = size;
    LeaveCriticalSection(&lock);
    free(old);
}

/* In a headset they sit at the edge of what he sees, and move with his head. */
#define CORNER_FAR       1.8f           /* m */
#define CORNER_SIDE      0.62f          /* m to the picture's outer edge */
#define CORNER_UP        0.52f
#define CORNER_SCALE     1.5f           /* m for a picture as high as the screen */
static void show_vr_corners(void)
{
    static unsigned __int64 signs[COUNT_OF(corners)];
    int i, k, n, error, w, h;
    float size;
    for (i = 0; i < COUNT_OF(corners); i++) {
        float at[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, -CORNER_FAR}};
        BYTE *pixels = NULL;
        char name[32];
        if (!corners[i].vr_changed || !vr_ready()) continue;
        EnterCriticalSection(&lock);
        corners[i].vr_changed = 0;
        w = corners[i].w; h = corners[i].h; size = corners[i].size;
        if (corners[i].pixels && (pixels = malloc(w * h * 4))) memcpy(pixels, corners[i].pixels, w * h * 4);
        LeaveCriticalSection(&lock);
        if (!pixels) { if (signs[i]) ((int (WINAPI *)(unsigned __int64))vr_overlay[SIGN_HIDE])(signs[i]); continue; }
        for (n = 0; n < w * h; n++) {           /* SteamVR wants red first, and plain colors */
            BYTE *p = pixels + n * 4, blue = p[0];
            p[0] = p[2]; p[2] = blue;
            for (k = 0; k < 3 && p[3]; k++) p[k] = p[k] >= p[3] ? 255 : p[k] * 255 / p[3];
        }
        snprintf(name, sizeof name, "megaloader.corner%d", i);
        error = signs[i] ? 0 : ((int (WINAPI *)(const char *, const char *, unsigned __int64 *))vr_overlay[MAKE_SIGN])(name, "MegaLoader", &signs[i]);
        at[0][3] = (CORNER_SIDE - size * CORNER_SCALE * w / h / 2) * (i & 1 ? 1 : -1);
        at[1][3] = (CORNER_UP - size * CORNER_SCALE / 2) * (i & 2 ? -1 : 1);
        if (i == MIDDLE) at[0][3] = 0;
        if (i >= MIDDLE) at[1][3] = 0;
        if (i == TOP_MIDDLE) { at[0][3] = 0; at[1][3] = CORNER_UP - size * CORNER_SCALE / 2; }
        if (!error) error = ((int (WINAPI *)(unsigned __int64, void *, DWORD, DWORD, DWORD))vr_overlay[SIGN_PICTURE])(signs[i], pixels, w, h, 4);
        if (!error) error = ((int (WINAPI *)(unsigned __int64, float))vr_overlay[SIGN_WIDTH])(signs[i], size * CORNER_SCALE * w / h);
        if (!error) error = ((int (WINAPI *)(unsigned __int64, DWORD, void *))vr_overlay[SIGN_ON_DEVICE])(signs[i], 0, at);
        if (!error) error = ((int (WINAPI *)(unsigned __int64))vr_overlay[SIGN_SHOW])(signs[i]);
        if (error) log_line("headset: the picture in corner %d can't be shown, %s", i, ((const char *(WINAPI *)(int))vr_overlay[SIGN_ERROR])(error));
        free(pixels);
    }
}

static volatile float white;            /* how white the screen is, 0 to 1 */
static void flash(float amount) { white = amount > 0 ? amount < 1 ? amount : 1 : 0; }

typedef HRESULT (WINAPI *PresentFn)(IDXGISwapChain *, UINT, UINT);
typedef HRESULT (WINAPI *CreateFn)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *,
    UINT, UINT, const DXGI_SWAP_CHAIN_DESC *, IDXGISwapChain **, ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
typedef HRESULT (WINAPI *CompileFn)(LPCVOID, SIZE_T, LPCSTR, const void *, void *, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob **, ID3DBlob **);
static PresentFn real_present;
static CreateFn real_create;

static ID3D11Device *gpu;               /* the device the items below belong to */
static ID3D11DeviceContext *recorder;
static ID3D11VertexShader *vertex_shader;
static ID3D11PixelShader *pixel_shader, *white_shader;
static ID3D11SamplerState *sampler, *smooth_sampler;
static ID3D11BlendState *blend, *white_blend;
static ID3D11RasterizerState *raster;
static ID3D11DepthStencilState *no_depth;
static ID3D11ShaderResourceView *picture;
static UINT picture_w, picture_h, made_for_height;
static int overlay_failed;

static const char shader_source[] =
    "Texture2D t:register(t0);SamplerState s:register(s0);"
    "struct V{float4 p:SV_Position;float2 u:TEXCOORD0;};"
    "V vs(uint i:SV_VertexID){V o;o.u=float2(i&1,i>>1);o.p=float4(o.u.x*2-1,1-o.u.y*2,0,1);return o;}"
    "float4 ps(V v):SV_Target{return t.Sample(s,v.u);}"
    "float4 white(V v):SV_Target{return float4(1,1,1,1);}";

#define RELEASE(x) do { if (x) { IUnknown_Release((IUnknown *)(x)); (x) = NULL; } } while (0)

static ID3DBlob *compile(CompileFn d3dcompile, const char *entry, const char *target)
{
    ID3DBlob *code = NULL, *errors = NULL;
    if (FAILED(d3dcompile(shader_source, sizeof shader_source - 1, NULL, NULL, NULL, entry, target, 0, 0, &code, &errors)))
        log_line("overlay: shader %s failed: %s", entry, errors ? (char *)ID3D10Blob_GetBufferPointer(errors) : "?");
    RELEASE(errors);
    return code;
}

static int setup_overlay(ID3D11Device *device)
{
    HMODULE compiler;
    CompileFn d3dcompile = NULL;
    ID3DBlob *vs, *ps, *ws;
    D3D11_SAMPLER_DESC sd = {0};
    D3D11_BLEND_DESC bd = {0};
    D3D11_RASTERIZER_DESC rd = {0};
    D3D11_DEPTH_STENCIL_DESC dd = {0};
    HRESULT hr = E_FAIL;
    int i;

    for (i = 0; i < COUNT_OF(corners); i++) { RELEASE(corner_views[i]); corners[i].changed = 1; }
    RELEASE(smooth_sampler);
    RELEASE(recorder); RELEASE(vertex_shader); RELEASE(pixel_shader); RELEASE(sampler);
    RELEASE(white_shader); RELEASE(white_blend);
    RELEASE(blend); RELEASE(raster); RELEASE(no_depth); RELEASE(picture); RELEASE(gpu);
    made_for_height = 0;

    compiler = LoadLibraryA("D3DCompiler_47.dll");
    if (!compiler) compiler = LoadLibraryA("D3DCompiler_43.dll");
    if (compiler) d3dcompile = (CompileFn)(void *)GetProcAddress(compiler, "D3DCompile");
    if (!d3dcompile) { log_line("overlay: no shader compiler"); return 0; }

    vs = compile(d3dcompile, "vs", "vs_4_0");
    ps = compile(d3dcompile, "ps", "ps_4_0");
    ws = compile(d3dcompile, "white", "ps_4_0");
    if (vs && ps && ws) {
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
        bd.RenderTarget[0].BlendEnable = TRUE;
        bd.RenderTarget[0].SrcBlend = bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlend = bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOp = bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = 7;
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
        dd.FrontFace.StencilFailOp = dd.FrontFace.StencilDepthFailOp = dd.FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
        dd.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
        dd.BackFace = dd.FrontFace;
        if (SUCCEEDED(hr = ID3D11Device_CreateVertexShader(device, ID3D10Blob_GetBufferPointer(vs), ID3D10Blob_GetBufferSize(vs), NULL, &vertex_shader)) &&
            SUCCEEDED(hr = ID3D11Device_CreatePixelShader(device, ID3D10Blob_GetBufferPointer(ps), ID3D10Blob_GetBufferSize(ps), NULL, &pixel_shader)) &&
            SUCCEEDED(hr = ID3D11Device_CreateSamplerState(device, &sd, &sampler)) &&
            (sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR, SUCCEEDED(hr = ID3D11Device_CreateSamplerState(device, &sd, &smooth_sampler))) &&
            SUCCEEDED(hr = ID3D11Device_CreateBlendState(device, &bd, &blend)) &&
            SUCCEEDED(hr = ID3D11Device_CreatePixelShader(device, ID3D10Blob_GetBufferPointer(ws), ID3D10Blob_GetBufferSize(ws), NULL, &white_shader)) &&
            (bd.RenderTarget[0].SrcBlend = bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_BLEND_FACTOR,
             bd.RenderTarget[0].DestBlend = bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_BLEND_FACTOR,
             SUCCEEDED(hr = ID3D11Device_CreateBlendState(device, &bd, &white_blend))) &&
            SUCCEEDED(hr = ID3D11Device_CreateRasterizerState(device, &rd, &raster)) &&
            SUCCEEDED(hr = ID3D11Device_CreateDepthStencilState(device, &dd, &no_depth)))
            hr = ID3D11Device_CreateDeferredContext(device, 0, &recorder);
    }
    RELEASE(vs); RELEASE(ps); RELEASE(ws);
    if (FAILED(hr)) { log_line("overlay: setup failed, code %08lx", hr); return 0; }
    gpu = device;
    ID3D11Device_AddRef(gpu);
    log_line("overlay ready");
    return 1;
}

/* Draws the text with Windows' own fonts: white on see-through black. The caller deletes the bitmap. */
static HBITMAP draw_text(const char *text, int size, UINT *w, UINT *h, DWORD **pixels)
{
    int pad = size / 2, x, y;
    HDC dc = CreateCompatibleDC(NULL);
    HFONT font = CreateFontA(-size, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Segoe UI");
    HGDIOBJ old_font = SelectObject(dc, font), old_bitmap;
    RECT box = {0, 0, 0, 0};
    BITMAPINFO info = {0};
    HBITMAP bitmap;

    DrawTextA(dc, text, -1, &box, DT_CALCRECT | DT_NOPREFIX);
    *w = box.right + 2 * pad;
    *h = box.bottom + 2 * pad;
    if (*w > 4096) *w = 4096;
    if (*h > 4096) *h = 4096;
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = *w;
    info.bmiHeader.biHeight = -(LONG)*h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, (void **)pixels, NULL, 0);
    if (bitmap) {
        old_bitmap = SelectObject(dc, bitmap);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        OffsetRect(&box, pad, pad);
        DrawTextA(dc, text, -1, &box, DT_NOPREFIX);
        GdiFlush();
        for (y = 0; y < (int)*h; y++)
            for (x = 0; x < (int)*w; x++) {
                DWORD *p = &(*pixels)[y * *w + x], c = *p & 255;
                *p = (170 + c * 85 / 255) << 24 | c << 16 | c << 8 | c;
            }
        SelectObject(dc, old_bitmap);
    }
    SelectObject(dc, old_font);
    DeleteObject(font);
    DeleteDC(dc);
    return bitmap;
}

/* Gives a picture to the graphics card. */
static void upload(const DWORD *pixels, UINT w, UINT h, ID3D11ShaderResourceView **view)
{
    D3D11_TEXTURE2D_DESC td = {0};
    D3D11_SUBRESOURCE_DATA data = {0};
    ID3D11Texture2D *texture = NULL;
    RELEASE(*view);
    td.Width = w; td.Height = h;
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    data.pSysMem = pixels;
    data.SysMemPitch = w * 4;
    if (SUCCEEDED(ID3D11Device_CreateTexture2D(gpu, &td, &data, &texture)))
        ID3D11Device_CreateShaderResourceView(gpu, (ID3D11Resource *)texture, NULL, view);
    RELEASE(texture);
}

static void make_picture(const char *text, UINT screen_h)
{
    DWORD *pixels = NULL;
    int size = screen_h / 40 < 14 ? 14 : (int)screen_h / 40;
    HBITMAP bitmap = draw_text(text, size, &picture_w, &picture_h, &pixels);
    if (bitmap && picture_h > screen_h * 9 / 10) {          /* a long menu gets smaller letters, so all of it fits */
        size = (int)(size * (screen_h * 0.89f) / picture_h);
        DeleteObject(bitmap);
        bitmap = draw_text(text, size < 9 ? 9 : size, &picture_w, &picture_h, &pixels);
    }

    RELEASE(picture);
    if (!bitmap) return;
    upload(pixels, picture_w, picture_h, &picture);
    DeleteObject(bitmap);
}

/* Where each corner's picture goes. Gives how many there are. */
static int place_corners(UINT screen_w, UINT screen_h, D3D11_VIEWPORT *views)
{
    int i, count = 0;
    EnterCriticalSection(&lock);
    for (i = 0; i < COUNT_OF(corners); i++) {
        D3D11_VIEWPORT v = {0, 0, 0, 0, 0, 1};
        views[i] = v;
        if (corners[i].changed) {
            corners[i].changed = 0;
            if (corners[i].pixels) upload(corners[i].pixels, corners[i].w, corners[i].h, &corner_views[i]);
            else RELEASE(corner_views[i]);
        }
        if (!corner_views[i] || !corners[i].pixels) continue;
        v.Height = floorf(corners[i].size * screen_h + 0.5f);
        v.Width = floorf(v.Height * corners[i].w / corners[i].h + 0.5f);
        v.TopLeftX = i & 1 ? screen_w - screen_w / 40 - v.Width : screen_w / 40;
        v.TopLeftY = i & 2 ? screen_h - screen_h / 40 - v.Height : screen_h / 40;
        if (i == MIDDLE) v.TopLeftX = floorf((screen_w - v.Width) / 2);
        if (i >= MIDDLE) v.TopLeftY = floorf((screen_h - v.Height) / 2);
        if (i == TOP_MIDDLE) { v.TopLeftX = floorf((screen_w - v.Width) / 2); v.TopLeftY = floorf(screen_h / 14.0f); }
        views[i] = v;
        count++;
    }
    LeaveCriticalSection(&lock);
    return count;
}

static void draw_overlay(IDXGISwapChain *chain)
{
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *context = NULL;
    ID3D11Texture2D *back = NULL;
    ID3D11RenderTargetView *target = NULL;
    ID3D11CommandList *commands = NULL;
    D3D11_TEXTURE2D_DESC desc;
    char text[sizeof wanted];
    D3D11_VIEWPORT places[COUNT_OF(corners)];
    int changed, i, pictures = 0;
    float bright = white;

    EnterCriticalSection(&lock);
    memcpy(text, wanted, sizeof text);
    changed = text_changed;
    text_changed = 0;
    LeaveCriticalSection(&lock);
    show_vr_text(text);
    show_vr_corners();
    for (i = 0; i < COUNT_OF(corners); i++) pictures += corners[i].pixels != NULL;
    if ((!text[0] && bright <= 0 && !pictures) || overlay_failed) return;

    if (FAILED(IDXGISwapChain_GetDevice(chain, &IID_ID3D11Device, (void **)&device))) return;
    if (device != gpu && !setup_overlay(device)) { overlay_failed = 1; RELEASE(device); return; }
    if (SUCCEEDED(IDXGISwapChain_GetBuffer(chain, 0, &IID_ID3D11Texture2D, (void **)&back))) {
        ID3D11Texture2D_GetDesc(back, &desc);
        if (text[0] && (changed || desc.Height != made_for_height)) {
            made_for_height = desc.Height;
            make_picture(text, desc.Height);
        }
        pictures = place_corners(desc.Width, desc.Height, places);
        if ((bright > 0 || pictures || (text[0] && picture)) && SUCCEEDED(ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)back, NULL, &target))) {
            D3D11_VIEWPORT view = {(float)(desc.Width / 40), (float)(desc.Height / 12), (float)picture_w, (float)picture_h, 0, 1};
            ID3D11DeviceContext_OMSetRenderTargets(recorder, 1, &target, NULL);
            ID3D11DeviceContext_OMSetDepthStencilState(recorder, no_depth, 0);
            ID3D11DeviceContext_RSSetState(recorder, raster);
            ID3D11DeviceContext_IASetPrimitiveTopology(recorder, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
            ID3D11DeviceContext_VSSetShader(recorder, vertex_shader, NULL, 0);
            if (bright > 0) {
                D3D11_VIEWPORT all = {0, 0, (float)desc.Width, (float)desc.Height, 0, 1};
                float factor[4] = {bright, bright, bright, bright};
                ID3D11DeviceContext_OMSetBlendState(recorder, white_blend, factor, 0xffffffff);
                ID3D11DeviceContext_RSSetViewports(recorder, 1, &all);
                ID3D11DeviceContext_PSSetShader(recorder, white_shader, NULL, 0);
                ID3D11DeviceContext_Draw(recorder, 4, 0);
            }
            for (i = 0; i < COUNT_OF(corners); i++) {
                if (!places[i].Width) continue;
                ID3D11DeviceContext_OMSetBlendState(recorder, blend, NULL, 0xffffffff);
                ID3D11DeviceContext_RSSetViewports(recorder, 1, &places[i]);
                ID3D11DeviceContext_PSSetShader(recorder, pixel_shader, NULL, 0);
                ID3D11DeviceContext_PSSetSamplers(recorder, 0, 1, &smooth_sampler);
                ID3D11DeviceContext_PSSetShaderResources(recorder, 0, 1, &corner_views[i]);
                ID3D11DeviceContext_Draw(recorder, 4, 0);
            }
            if (text[0] && picture) {
                ID3D11DeviceContext_OMSetBlendState(recorder, blend, NULL, 0xffffffff);
                ID3D11DeviceContext_RSSetViewports(recorder, 1, &view);
                ID3D11DeviceContext_PSSetShader(recorder, pixel_shader, NULL, 0);
                ID3D11DeviceContext_PSSetSamplers(recorder, 0, 1, &sampler);
                ID3D11DeviceContext_PSSetShaderResources(recorder, 0, 1, &picture);
                ID3D11DeviceContext_Draw(recorder, 4, 0);
            }
            if (SUCCEEDED(ID3D11DeviceContext_FinishCommandList(recorder, FALSE, &commands))) {
                ID3D11Device_GetImmediateContext(device, &context);
                /* TRUE: the game's own drawing settings are put back afterwards */
                ID3D11DeviceContext_ExecuteCommandList(context, commands, TRUE);
                RELEASE(context);
            }
            RELEASE(commands);
        }
        RELEASE(target);
    }
    RELEASE(back);
    RELEASE(device);
}

#ifdef TEST_LINK      /* only for testing: a mod can ask for a picture of the screen */
static char snap_path[MAX_PATH];
__declspec(dllexport) void test_snap(const char *path) { snprintf(snap_path, sizeof snap_path, "%s", path); }
static void test_picture(IDXGISwapChain *chain)
{
    static ID3D11Texture2D *copy; static int bad;
    ID3D11Device *d = NULL; ID3D11DeviceContext *c = NULL; ID3D11Texture2D *back = NULL; D3D11_TEXTURE2D_DESC desc; D3D11_MAPPED_SUBRESOURCE m;
    if (!snap_path[0] || bad) return;
    if (FAILED(IDXGISwapChain_GetDevice(chain, &IID_ID3D11Device, (void **)&d))) return;
    ID3D11Device_GetImmediateContext(d, &c);
    if (SUCCEEDED(IDXGISwapChain_GetBuffer(chain, 0, &IID_ID3D11Texture2D, (void **)&back))) {
        ID3D11Texture2D_GetDesc(back, &desc);
        if (!copy) {
            D3D11_TEXTURE2D_DESC e = desc;
            log_line("pictures: %ux%u format %d samples %u", desc.Width, desc.Height, desc.Format, desc.SampleDesc.Count);
            e.Usage = D3D11_USAGE_STAGING; e.BindFlags = e.MiscFlags = 0; e.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (desc.SampleDesc.Count != 1 || FAILED(ID3D11Device_CreateTexture2D(d, &e, NULL, &copy))) bad = 1;
        }
        if (copy) {
            ID3D11DeviceContext_CopyResource(c, (ID3D11Resource *)copy, (ID3D11Resource *)back);
            if (SUCCEEDED(ID3D11DeviceContext_Map(c, (ID3D11Resource *)copy, 0, D3D11_MAP_READ, 0, &m))) {
                int w = desc.Width / 2, h = desc.Height / 2, x, y, k, swap = desc.Format == 28 || desc.Format == 29;
                static BYTE row[4096 * 3 + 4]; FILE *f;
                int line = (w * 3 + 3) & ~3;
                BITMAPFILEHEADER a = {0x4d42, 54 + line * h, 0, 0, 54}; BITMAPINFOHEADER b = {40, w, -h, 1, 24, 0, 0, 0, 0, 0, 0};
                if ((f = fopen(snap_path, "wb"))) {
                    fwrite(&a, 14, 1, f); fwrite(&b, 40, 1, f);
                    for (y = 0; y < h; y++) {
                        const BYTE *p = (BYTE *)m.pData + y * 2 * m.RowPitch;
                        for (x = 0; x < w; x++) for (k = 0; k < 3; k++) row[x * 3 + k] = p[x * 8 + (swap ? 2 - k : k)];
                        fwrite(row, line, 1, f);
                    }
                    fclose(f);
                }
                ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)copy, 0);
            }
        }
        RELEASE(back);
    }
    RELEASE(c); RELEASE(d);
    snap_path[0] = 0;
}
#endif

static HRESULT WINAPI my_present(IDXGISwapChain *chain, UINT interval, UINT flags)
{
    if (!(flags & DXGI_PRESENT_TEST)) draw_overlay(chain);
#ifdef TEST_LINK
    if (!(flags & DXGI_PRESENT_TEST)) test_picture(chain);
#endif
    return real_present(chain, interval, flags);
}

static HRESULT WINAPI my_create(IDXGIAdapter *adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags,
    const D3D_FEATURE_LEVEL *levels, UINT level_count, UINT sdk, const DXGI_SWAP_CHAIN_DESC *desc,
    IDXGISwapChain **chain, ID3D11Device **device, D3D_FEATURE_LEVEL *level, ID3D11DeviceContext **context)
{
    /* the overlay needs a recording context, which this flag forbids */
    HRESULT result = real_create(adapter, type, software, flags & ~D3D11_CREATE_DEVICE_SINGLETHREADED,
                                 levels, level_count, sdk, desc, chain, device, level, context);
    if (SUCCEEDED(result) && chain && *chain && !real_present) {
        real_present = (PresentFn)swap_pointer((void **)&(*chain)->lpVtbl->Present, my_present);
        log_line(real_present ? "screen connected" : "could not connect to the screen");
    }
    return result;
}

/* --------------------------------------------------------------- the mods */
static const MegaApi api = { MEGA_API_VERSION, log_line, on_frame, key_held, key_pressed, block_game_keys, show_text, hide_key, flash, vr_buttons, block_vr, show_picture };

#ifdef LOADER_TEST
__declspec(dllexport) const MegaApi *test_api = &api;
#endif

/* If the game closed too soon last time, start once without mods. */
static char guard_path[MAX_PATH + 32];
static int guard_left;
/* Another program, such as a virus scanner, can have the file open, so this tries again until it's gone. */
static void guard_done(void)
{
    static int told;
    DWORD error;
    if (!guard_left) return;
    if (DeleteFileA(guard_path) || (error = GetLastError()) == ERROR_FILE_NOT_FOUND) { guard_left = 0; return; }
    if (!told) log_line("can't delete starting.tmp yet (error %lu), trying again", error);
    told = 1;
}

static void load_mods(void)
{
    char pattern[MAX_PATH + 32], path[2 * MAX_PATH + 16];
    WIN32_FIND_DATAA found;
    HANDLE search, guard;

    snprintf(guard_path, sizeof guard_path, "%sMods\\starting.tmp", folder);
    if (GetFileAttributesA(guard_path) != INVALID_FILE_ATTRIBUTES) {
        DeleteFileA(guard_path);
        log_line("the game closed soon after starting last time, so no mods are loaded this once");
        return;
    }
    guard = CreateFileA(guard_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (guard != INVALID_HANDLE_VALUE) { CloseHandle(guard); guard_left = 1; }

    snprintf(pattern, sizeof pattern, "%sMods\\*.dll", folder);
    search = FindFirstFileA(pattern, &found);
    if (search == INVALID_HANDLE_VALUE) { log_line("no mods found"); return; }
    do {
        HMODULE mod;
        int (*start)(const MegaApi *);
        snprintf(path, sizeof path, "%sMods\\%s", folder, found.cFileName);
        mod = LoadLibraryA(path);
        if (!mod) { log_line("%s: could not load, code %lu", found.cFileName, GetLastError()); continue; }
        start = (int (*)(const MegaApi *))(void *)GetProcAddress(mod, "mod_start");
        if (!start) { log_line("%s: not a MegaLoader mod", found.cFileName); FreeLibrary(mod); continue; }
        log_line("%s: %s", found.cFileName, start(&api) ? "started" : "chose not to start");
    } while (FindNextFileA(search, &found));
    FindClose(search);
}

/* ---------------------------------------------------- standing in for dinput8 */
typedef HRESULT (WINAPI *DirectInput8CreateFn)(HINSTANCE, DWORD, REFIID, LPVOID *, LPUNKNOWN);

__declspec(dllexport) HRESULT WINAPI DirectInput8Create(HINSTANCE instance, DWORD version, REFIID which, LPVOID *out, LPUNKNOWN outer)
{
    static DirectInput8CreateFn real;
    static int mods_loaded;
    HRESULT result;
    if (!real) {
        char path[MAX_PATH + 16];
        HMODULE dll;
        GetSystemDirectoryA(path, MAX_PATH);
        strcat(path, "\\dinput8.dll");
        dll = LoadLibraryA(path);
        if (dll) real = (DirectInput8CreateFn)(void *)GetProcAddress(dll, "DirectInput8Create");
        if (!real) return E_FAIL;
    }
    result = real(instance, version, which, out, outer);
    if (active && SUCCEEDED(result) && out && *out) {
        IDirectInput8A *input = *out;
        if (!real_create_device)
            real_create_device = (CreateDeviceFn)swap_pointer((void **)&input->lpVtbl->CreateDevice, my_create_device);
        if (!mods_loaded) { mods_loaded = 1; load_mods(); }
    }
    return result;
}

/* Points one of the game's own entries for a Windows function at ours. Gives the real one. */
static void *swap_import(const char *from, const char *function, void *with)
{
    BYTE *base = (BYTE *)GetModuleHandleA(NULL);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_IMPORT_DESCRIPTOR *dll = (IMAGE_IMPORT_DESCRIPTOR *)(base + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    for (; dll->Name; dll++) {
        IMAGE_THUNK_DATA *name, *slot;
        if (_stricmp((char *)base + dll->Name, from) != 0 || !dll->OriginalFirstThunk) continue;
        name = (IMAGE_THUNK_DATA *)(base + dll->OriginalFirstThunk);
        slot = (IMAGE_THUNK_DATA *)(base + dll->FirstThunk);
        for (; name->u1.AddressOfData; name++, slot++) {
            if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) continue;
            if (strcmp((char *)((IMAGE_IMPORT_BY_NAME *)(base + name->u1.AddressOfData))->Name, function) == 0)
                return swap_pointer((void **)&slot->u1.Function, with);
        }
    }
    return NULL;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        char *name;
        self = instance;
        DisableThreadLibraryCalls(instance);
        InitializeCriticalSection(&lock);
        GetModuleFileNameA(NULL, folder, sizeof folder);
        name = strrchr(folder, '\\');
        name = name ? name + 1 : folder;
        active = _stricmp(name, GAME_EXE) == 0;       /* stay out of the VR version */
        *name = 0;
        if (active) {
            trim_log();
            log_line("---- MegaLoader starting");
            real_create = (CreateFn)swap_import("d3d11.dll", "D3D11CreateDeviceAndSwapChain", my_create);
            real_foreground = GetForegroundWindow;
            if (!swap_import("user32.dll", "GetForegroundWindow", my_foreground)) log_line("mods will rest while another window is in front");
            if (!real_create) log_line("could not find the game's screen setup, so no text can be shown");
        }
    }
    return TRUE;
}
