#pragma once
#include <windows.h>

/* filter: 0 nearest, 1 sharp, 2 smooth. FALSE when Direct3D 11 cannot be used: then draw with GDI. */
BOOL gpu_present(HWND hwnd, const DWORD *bits, int w, int h, const RECT *dst, int filter);
