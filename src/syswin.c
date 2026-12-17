/* ============================================================
 * src/syswin.c —— Windows 平台专用实现（隔离 windows.h，避免污染）
 *
 * 只在 _WIN32 下编译。builtins.c 通过外部声明调用这里的函数。
 * 本文件不 include mx.h（windows.h 的 TokenType 会与 mx.h 冲突），
 * 只用纯 Windows API 与标准库实现。
 * ============================================================ */
#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* 与 mx.h 中一致的回调签名（避免使用 mx.h 类型） */
typedef void (*MxDirEntryCb)(void *ctx, const char *name, int is_dir);

/* mx.h 的分配器（这里仅用其做临时缓冲区，退出时统一回收） */
void *mx_alloc(size_t size);

/* ---------------------- 可执行文件真实路径 ---------------------- */

int mx_exe_path(char *out, size_t out_size) {
    if (!out || out_size == 0) return 0;
    DWORD n = GetModuleFileNameA(NULL, out, (DWORD)out_size);
    if (n == 0 || n >= out_size) return 0;
    out[n] = '\0';
    return 1;
}

/* ---------------------- 高精度计时 ---------------------- */

double mx_monotonic_sec(void) {
    LARGE_INTEGER freq, counter;
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart == 0) {
        return (double)clock() / CLOCKS_PER_SEC;
    }
    QueryPerformanceCounter(&counter);
    return (double)counter.QuadPart / (double)freq.QuadPart;
}

void mx_sleep_ms(double ms) {
    DWORD millis = (ms < 0) ? 0 : (DWORD)ms;
    Sleep(millis);
}

/* ---------------------- 目录扫描 ---------------------- */

static void scan_dir_w(const wchar_t *wpath, MxDirEntryCb fn, void *ctx) {
    WIN32_FIND_DATAW data;
    size_t len = wcslen(wpath);
    wchar_t *pattern = (wchar_t *)mx_alloc((len + 3) * sizeof(wchar_t));
    if (!pattern) return;
    wcscpy(pattern, wpath);
    wcscat(pattern, L"\\*");

    HANDLE h = FindFirstFileW(pattern, &data);
    if (h == INVALID_HANDLE_VALUE) return;

    do {
        if (wcscmp(data.cFileName, L".") == 0 || wcscmp(data.cFileName, L"..") == 0) {
            continue;
        }
        char name[512];
        int n = WideCharToMultiByte(CP_UTF8, 0, data.cFileName, -1,
                                    name, (int)sizeof(name), NULL, NULL);
        if (n > 0) {
            int is_dir = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 1 : 0;
            fn(ctx, name, is_dir);
        }
    } while (FindNextFileW(h, &data));

    FindClose(h);
}

void mx_scan_dir(const char *path, MxDirEntryCb fn, void *ctx) {
    if (!path || !fn) return;
    int wlen = MultiByteToWideChar(CP_UTF8, 0, path, -1, NULL, 0);
    if (wlen <= 0) return;
    wchar_t *wpath = (wchar_t *)mx_alloc((size_t)wlen * sizeof(wchar_t));
    if (!wpath) return;
    MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, wlen);
    scan_dir_w(wpath, fn, ctx);
}

/* ---------------------- 目录创建 / 判断 ---------------------- */

int mx_make_dir(const char *path) {
    if (!path || !*path) return 0;
    if (CreateDirectoryA(path, NULL)) return 1;
    return GetLastError() == ERROR_ALREADY_EXISTS ? 1 : 0;
}

int mx_is_dir(const char *path) {
    if (!path || !*path) return 0;
    DWORD attrs = GetFileAttributesA(path);
    return (attrs != INVALID_FILE_ATTRIBUTES &&
            (attrs & FILE_ATTRIBUTE_DIRECTORY)) ? 1 : 0;
}

#endif /* _WIN32 */
