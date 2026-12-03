/* Entry point of our winmm.dll: passes winmm to the system DLL, hooks the game's imports, keeps the game's
   files (RATS.INI, rats.dat, level.lvl, sounds) in the game folder whatever the current directory is. */
#include "common.h"
#include <string.h>
#include <mmsystem.h>

char g_dir[MAX_PATH];
char g_ini[MAX_PATH];

static DWORD (WINAPI *sys_timeGetTime)(void);
static BOOL (WINAPI *sys_sndPlaySoundA)(LPCSTR, UINT);
static UINT (WINAPI *sys_timeBeginPeriod)(UINT);
static UINT (WINAPI *real_GetPrivateProfileIntA)(LPCSTR, LPCSTR, INT, LPCSTR);
static BOOL (WINAPI *real_WritePrivateProfileStringA)(LPCSTR, LPCSTR, LPCSTR, LPCSTR);
static HFILE (WINAPI *real_OpenFile)(LPCSTR, OFSTRUCT *, UINT);

/* The one build we know: Rats! 3.0 from the 2004 installer (Rats.exe 282624 bytes, linked 2004-11-04). */
#define RATS_TIMESTAMP 0x418a10d9

void hook_iat(HMODULE mod, const char *dll, const char *fn, void *repl, void **orig)
{
    BYTE *base = (BYTE *)mod;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return;
    for (IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir.VirtualAddress); d->Name; d++) {
        if (lstrcmpiA((char *)base + d->Name, dll)) continue;
        IMAGE_THUNK_DATA *names = (IMAGE_THUNK_DATA *)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        IMAGE_THUNK_DATA *addrs = (IMAGE_THUNK_DATA *)(base + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, addrs++) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            IMAGE_IMPORT_BY_NAME *ibn = (IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData);
            if (lstrcmpA((char *)ibn->Name, fn)) continue;
            DWORD old;
            VirtualProtect(&addrs->u1.Function, sizeof(void *), PAGE_READWRITE, &old);
            *orig = (void *)addrs->u1.Function;
            addrs->u1.Function = (ULONG_PTR)repl;
            VirtualProtect(&addrs->u1.Function, sizeof(void *), old, &old);
            return;
        }
    }
    log_line("hook_iat: %s!%s not imported", dll, fn);
}

BOOL patch_bytes(DWORD addr, const BYTE *orig, const BYTE *repl, int n)
{
    BYTE *p = (BYTE *)(ULONG_PTR)addr;
    if (memcmp(p, orig, n)) {
        log_line("patch 0x%08lx: unexpected bytes, not patched", addr);
        return FALSE;
    }
    DWORD old;
    VirtualProtect(p, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy(p, repl, n);
    VirtualProtect(p, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, n);
    return TRUE;
}

void game_path(char *out, const char *name)
{
    lstrcpynA(out, g_dir, MAX_PATH);
    lstrcpynA(out + lstrlenA(out), name, MAX_PATH - lstrlenA(out));
}

/* A bare file name (no drive, no folder) is a game file: look for it in the game folder. */
static const char *game_file(const char *name, char *buf)
{
    if (!name || !*name || name[1] == ':' || name[0] == '\\' || name[0] == '/') return name;
    game_path(buf, name);
    return buf;
}

/* ---- winmm exports we implement ---- */

/* The game waits in busy loops on timeGetTime (level bonus count, 2 s pause after a level) and draws while it
   waits: show those frames, and give the CPU back while the clock does not move. */
DWORD WINAPI px_timeGetTime(void)
{
    static DWORD last, same;
    DWORD t = sys_timeGetTime();
    if (t == last) {
        if (++same > 50) {
            Sleep(1);
            same = 0;
        }
    } else {
        last = t;
        same = 0;
    }
    display_poll();
    return t;
}

BOOL WINAPI px_sndPlaySoundA(LPCSTR sound, UINT flags)
{
    char buf[MAX_PATH];
    if (sound && !(flags & SND_MEMORY)) {
        const char *path = game_file(sound, buf);
        if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) sound = path;
    }
    if (sound_play(sound, flags)) return TRUE;
    return sys_sndPlaySoundA(sound, flags);
}

/* ---- game files ---- */

/* RATS.INI without a path would go to C:\Windows, which Windows redirects to AppData\Local\VirtualStore. */
static UINT WINAPI my_GetPrivateProfileIntA(LPCSTR app, LPCSTR key, INT def, LPCSTR file)
{
    char buf[MAX_PATH];
    return real_GetPrivateProfileIntA(app, key, def, game_file(file, buf));
}

static BOOL WINAPI my_WritePrivateProfileStringA(LPCSTR app, LPCSTR key, LPCSTR value, LPCSTR file)
{
    char buf[MAX_PATH];
    return real_WritePrivateProfileStringA(app, key, value, game_file(file, buf));
}

/* level.lvl (read) and rats.dat (high scores, read and written) are opened by bare name. */
static HFILE WINAPI my_OpenFile(LPCSTR name, OFSTRUCT *of, UINT style)
{
    char buf[MAX_PATH];
    HFILE h = real_OpenFile(game_file(name, buf), of, style);
    log_debug("OpenFile %s style 0x%x -> %d", name, style, h);
    return h;
}

static void hook_game(HMODULE exe)
{
    hook_iat(exe, "kernel32.dll", "GetPrivateProfileIntA", my_GetPrivateProfileIntA, (void **)&real_GetPrivateProfileIntA);
    hook_iat(exe, "kernel32.dll", "WritePrivateProfileStringA", my_WritePrivateProfileStringA, (void **)&real_WritePrivateProfileStringA);
    hook_iat(exe, "kernel32.dll", "OpenFile", my_OpenFile, (void **)&real_OpenFile);
    display_install_hooks(exe);
    help_install_hooks(exe);
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)inst;
    (void)reserved;
    if (reason != DLL_PROCESS_ATTACH) return TRUE;

    char sys[MAX_PATH];
    GetSystemDirectoryA(sys, MAX_PATH);   /* SysWOW64 for us: the file system redirector maps it */
    lstrcatA(sys, "\\winmm.dll");
    HMODULE real = LoadLibraryA(sys);
    if (!real) return FALSE;
    winmm_forward_init(real);
    sys_timeGetTime = (void *)GetProcAddress(real, "timeGetTime");
    sys_sndPlaySoundA = (void *)GetProcAddress(real, "sndPlaySoundA");
    sys_timeBeginPeriod = (void *)GetProcAddress(real, "timeBeginPeriod");

    GetModuleFileNameA(NULL, g_dir, MAX_PATH);
    char *slash = strrchr(g_dir, '\\');
    if (slash) slash[1] = 0;
    game_path(g_ini, "RATS.INI");
    log_open();

    HMODULE exe = GetModuleHandleA(NULL);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)((BYTE *)exe + ((IMAGE_DOS_HEADER *)exe)->e_lfanew);
    if (nt->FileHeader.TimeDateStamp != RATS_TIMESTAMP) {
        log_line("unknown exe (timestamp 0x%08lx): winmm only, no fixes", nt->FileHeader.TimeDateStamp);
        return TRUE;
    }
    log_line("Rats! Revived: game folder %s", g_dir);
    sys_timeBeginPeriod(1);               /* 1 ms Sleep and timer precision for the frame pacing */
    display_config();
    hook_game(exe);
    return TRUE;
}
