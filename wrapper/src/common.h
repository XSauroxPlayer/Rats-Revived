/* Rats! Revived: our winmm.dll, loaded by the unchanged Rats.exe from the game folder. */
#pragma once
#include <windows.h>

/* log.c: rats_log.txt next to the game. RATS_LOG_LEVEL=0 off, 1 (default) important, 2 debug. */
extern int g_log_level;
void log_open(void);
void log_line(const char *fmt, ...);
#define log_debug(...) do { if (g_log_level >= 2) log_line(__VA_ARGS__); } while (0)

/* main.c */
extern char g_dir[MAX_PATH];            /* game folder, with a trailing backslash */
extern char g_ini[MAX_PATH];            /* RATS.INI in the game folder */
void hook_iat(HMODULE mod, const char *dll, const char *fn, void *repl, void **orig);
void game_path(char *out, const char *name);  /* name relative to the game folder -> full path */
BOOL patch_bytes(DWORD addr, const BYTE *orig, const BYTE *repl, int n);   /* same-length code patch */

/* winmm_fwd.c (generated) */
void winmm_forward_init(HMODULE sys);

/* display.c */
void display_config(void);
void display_install_hooks(HMODULE exe);
void display_poll(void);                /* called from timeGetTime: shows frames drawn in busy loops */

/* sound.c: TRUE when the sound was played by our mixer */
BOOL sound_play(const char *path, UINT flags);

/* help.c */
void help_install_hooks(HMODULE exe);
