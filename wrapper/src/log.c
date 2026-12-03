#include "common.h"
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>

int g_log_level = 1;
static FILE *g_log;
static CRITICAL_SECTION g_lock;
static DWORD g_start;

void log_open(void)
{
    char v[16], path[MAX_PATH];
    if (GetEnvironmentVariableA("RATS_LOG_LEVEL", v, sizeof v)) g_log_level = atoi(v);
    if (g_log_level <= 0) return;
    InitializeCriticalSection(&g_lock);
    game_path(path, "rats_log.txt");
    g_log = fopen(path, "w");
    g_start = GetTickCount();
}

void log_line(const char *f, ...)
{
    if (!g_log) return;
    DWORD err = GetLastError();
    EnterCriticalSection(&g_lock);
    fprintf(g_log, "%7lu ", GetTickCount() - g_start);
    va_list ap;
    va_start(ap, f);
    vfprintf(g_log, f, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
    LeaveCriticalSection(&g_lock);
    SetLastError(err);
}
