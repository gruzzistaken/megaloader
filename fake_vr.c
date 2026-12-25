/* Stands in for SteamVR's openvr_api.dll: one headset and two controllers, and it keeps what it was asked. */
#include <windows.h>
#include <string.h>
typedef struct { DWORD number; unsigned __int64 pressed, touched; struct { float x, y; } axis[5]; } State;
__declspec(dllexport) struct { DWORD token; int shown, pictures, w, h, bright; float width, z; State pad[2]; float head[3][4], sign[3][4]; int seen, moves; struct { int shown, w, h; DWORD first; float width, at[3]; } corner[4]; } fake = {1};
#define CORNER(s) (&fake.corner[(int)(s) - 100])
#define IS_CORNER(s) ((s) >= 100 && (s) < 104)
static void *signs[72], *system_list[48], *table[48], *game = table;
static int WINAPI bad(void) { MessageBoxA(NULL, "wrong function", "fake_vr", 0); return 99; }
static int WINAPI make(const char *key, const char *name, unsigned __int64 *out) { (void)name; *out = strstr(key, "corner") ? 100 + key[strlen(key) - 1] - '0' : 0x1234567890; return 0; }
static int WINAPI order(unsigned __int64 s, DWORD n) { (void)n; return s != 0x1234567890; }
static int WINAPI width(unsigned __int64 s, float w) { if (IS_CORNER(s)) { CORNER(s)->width = w; return 0; } fake.width = w; return s != 0x1234567890; }
static int WINAPI on_device(unsigned __int64 s, DWORD d, float (*m)[4]) { if (IS_CORNER(s)) { CORNER(s)->at[0] = m[0][3]; CORNER(s)->at[1] = m[1][3]; CORNER(s)->at[2] = m[2][3]; return d; } fake.z = m[2][3]; return s != 0x1234567890 || d; }
static int WINAPI in_room(unsigned __int64 s, int from, float (*m)[4]) { memcpy(fake.sign, m, 48); fake.moves++; return s != 0x1234567890 || from != 1; }
static void WINAPI poses(int from, float ahead, BYTE *p, DWORD n) { (void)ahead; memset(p, 0, 80 * n); memcpy(p, fake.head, 48); p[76] = fake.seen && from == 1 && n == 1; }
static int WINAPI show(unsigned __int64 s) { if (IS_CORNER(s)) { CORNER(s)->shown = 1; return 0; } fake.shown = 1; return s != 0x1234567890; }
static int WINAPI hide(unsigned __int64 s) { if (IS_CORNER(s)) { CORNER(s)->shown = 0; return 0; } fake.shown = 0; return s != 0x1234567890; }
static int WINAPI picture(unsigned __int64 s, DWORD *p, DWORD w, DWORD h, DWORD deep)
{
    DWORD i;
    if (IS_CORNER(s)) { CORNER(s)->w = w; CORNER(s)->h = h; CORNER(s)->first = *p; return deep != 4; }
    fake.pictures++; fake.w = w; fake.h = h;
    for (fake.bright = 0, i = 0; i < w * h; i++) if (p[i] == 0xffffffff) fake.bright++;
    return s != 0x1234567890 || deep != 4;
}
static int WINAPI class_of(DWORD d) { return d == 0 ? 1 : d < 3 ? 2 : 0; }
static int WINAPI role(DWORD d) { return d; }
static BYTE __thiscall state_of(void *me, DWORD d, State *s, DWORD size) { if (me != &game || d < 1 || d > 2 || size != sizeof *s || size != 64) return 0; *s = fake.pad[d - 1]; return 1; }
static BYTE __thiscall state_pose(void *me, int from, DWORD d, State *s, DWORD size, void *pose) { (void)from; (void)pose; return state_of(me, d, s, size); }
static BYTE WINAPI list_state(DWORD d, State *s, DWORD size) { return ((BYTE (__thiscall *)(void *, DWORD, State *, DWORD))table[34])(&game, d, s, size); }     /* like the real one */
__declspec(dllexport) DWORD __cdecl VR_GetInitToken(void) { return fake.token; }
__declspec(dllexport) void *__cdecl VR_GetGenericInterface(const char *name, int *error)
{
    int i;
    *error = 0;
    if (!table[34]) {
        for (i = 0; i < 72; i++) signs[i] = bad;
        for (i = 0; i < 48; i++) system_list[i] = table[i] = bad;
        signs[1] = make; signs[20] = order; signs[22] = width; signs[33] = in_room; signs[35] = on_device; signs[41] = show; signs[42] = hide; signs[60] = picture;
        system_list[11] = poses; system_list[19] = role; system_list[20] = class_of; system_list[34] = list_state;
        table[34] = state_of; table[35] = state_pose;
    }
    if (!strcmp(name, "FnTable:IVROverlay_018")) return signs;
    if (!strcmp(name, "FnTable:IVRSystem_019")) return system_list;
    if (!strcmp(name, "IVRSystem_019")) return &game;
    *error = 105;
    return NULL;
}
