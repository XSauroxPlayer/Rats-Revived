/* Windows 10 and 11 no longer open WinHelp (.hlp) files. tools/hlp2html.py converts RATS.HLP to HTML pages
   in the help folder at build time; the game's help calls open them in the default browser. */
#include "common.h"
#include <shellapi.h>

static BOOL (WINAPI *real_WinHelpA)(HWND, LPCSTR, UINT, ULONG_PTR);

static BOOL WINAPI my_WinHelpA(HWND hwnd, LPCSTR file, UINT cmd, ULONG_PTR data)
{
    char page[MAX_PATH], name[32];
    log_line("WinHelp %s cmd %u data 0x%lx", file ? file : "(null)", cmd, (unsigned long)data);
    if (cmd == HELP_QUIT) return TRUE;
    lstrcpyA(name, "help\\index.html");
    if (cmd == HELP_CONTEXT) {
        wsprintfA(name, "help\\context_%lu.html", (unsigned long)data);
        game_path(page, name);
        if (GetFileAttributesA(page) == INVALID_FILE_ATTRIBUTES) lstrcpyA(name, "help\\index.html");
    }
    game_path(page, name);
    if (GetFileAttributesA(page) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxA(hwnd, "The help pages (help\\index.html) are missing from the game folder.", "Rats!", MB_ICONINFORMATION);
        return FALSE;
    }
    return (INT_PTR)ShellExecuteA(hwnd, "open", page, NULL, NULL, SW_SHOWNORMAL) > 32;
}

void help_install_hooks(HMODULE exe)
{
    hook_iat(exe, "user32.dll", "WinHelpA", my_WinHelpA, (void **)&real_WinHelpA);
}
