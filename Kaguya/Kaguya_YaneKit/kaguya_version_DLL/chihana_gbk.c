/* chihana_gbk.c -- version.dll 代理 DLL：讓 Kaguya 遊戲在簡中區域(ACP 936)下正確顯示指定 GBK 欄位
 *
 * ChihanaGBK v2.4.5.0
 *
 * 本版本修正 ReaderWrap 內 CP936 的 WCTMB 容量差 1 byte（沿用 v2.4.2.1）：
 *   1. Query/Convert 配對不再依賴 Debug 設定。
 *   2. 配對狀態依執行緒及 ReaderWrap 巢狀層級隔離。
 *   3. 僅在參數完全相符、CP936、wl=-1、need=sl+1 時增加 1 byte。
 *   4. 其他 WCTMB 呼叫維持原始容量及參數。
 *   5. Debug=2 的目的緩衝區快照仍只讀取原始 sl 範圍，不修改緩衝區。
 *
 * v2.4.2.2 新增：
 *   6. +1 修正再加三道防護：Query/Convert 兩個呼叫位置都必須在主 EXE 映像內；
 *      目的緩衝區的 need 位元組必須是可寫入的已提交記憶體；need 不得超過 64 KB。
 *   7. [Font] Charset 驗證：只接受 134、1(DEFAULT_CHARSET)、0(=自動，等同 134)。
 *      其他值（例如 136 Big5、128 日文）與 GBK 文字不相容，會寫入警告並改用 134。
 *      此警告與 HeightScale 超出範圍的訊息不受 Debug 設定影響，一律寫入 Log。
 *   8. 以具名常數取代 932/936/134 字面值；消除 -Wall -Wextra 警告。
 *
 * v2.4.3.0 新增：
 *   9. 載入系統原版 version.dll 失敗時不再靜默：記錄失敗階段與錯誤碼並寫入 Log
 *      （不受 Debug 影響），預設再顯示一次警告訊息（[Options] ShowErrors=0 可關閉）。
 *      原版缺少匯出函式時，匯出函式回傳 FALSE/0 並設定 ERROR_PROC_NOT_FOUND。
 *  10. [Font] FontDir：啟動時以 FR_PRIVATE 載入資料夾內的 .ttf/.ttc/.otf，
 *      字型不必安裝在系統（只對本程序有效，程序結束即釋放）。
 *
 * v2.4.5.0 變更：本地字型缺 CP936 旗標時在記憶體中補上（[Font] CharsetFix）。
 *
 * v2.4.4.0 變更（本地字型改為「DLL 同資料夾」並自動採用）：
 *  11. 預設掃描 version.dll 所在資料夾（FontDir 留空）；FontDir 可指定子資料夾或絕對路徑，
 *      相對路徑以 DLL 資料夾為基準。
 *  12. 載入後讀取字型檔 name 表的家族名稱（nameID 1，即 GDI 使用的 Face 名稱）並自動採用，
 *      不必再讓 Face 與字型檔名稱相符；多個字型檔時以 FontFile 指定，未指定則取檔名排序第一個。
 *  13. 沒有字型檔、或讀取/載入失敗時，退回 ini [Font] Face 指定的系統字型。
 *  14. [Font] LocalFont=0 可停用本地字型（強制使用 Face）。
 *  15. 字型名稱解析器不信任檔案內容：所有位移與長度都經過檢查，名稱含控制字元（含 NUL）一律拒絕。
 *
 * 保留：CP936 / CP932 路由、五個 params ReaderWrap、FLS、
 * GBK 標點及全形空白修補、字型 Hook、UTF-8 Log 與 LastError 保護。
 */

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>

#include "kaguya_scan.h"
#include "chihana_version.h"

/* ---------------- 常數 ---------------- */

#define CP_SJIS_TEXT        932    /* 資源名、一般文字：Shift-JIS（與封包內名稱一致） */
#define CP_GBK_TEXT         936    /* ReaderWrap 內的五個 params 顯示欄位：GBK */
#define GBK_CHARSET         134    /* GB2312_CHARSET：GDI 依字型字集決定 ANSI 文字的解碼頁 */
#define PLUS1_MAX_CAPACITY  65536  /* 條件式 +1 的需求容量上限（防呆） */
#define MAX_FONT_FILES      512    /* FontDir 最多載入的字型檔數（防呆） */

/* ---------------- 設定 ---------------- */

static char g_face[LF_FACESIZE] = "SimHei";
static int  g_charset = GBK_CHARSET;
static int  g_weight = 0;
static int  g_hscale = 100;
static int  g_show_errors = 1;      /* 1 = 原版 version.dll 載入失敗時顯示訊息 */
static char g_font_dir[MAX_PATH] = "";       /* 空字串 = DLL 所在資料夾；可填子資料夾或絕對路徑 */
static char g_font_file[MAX_PATH] = "";      /* 空字串 = 取檔名排序第一個 */
static int  g_local_font = 1;                /* 1 = 載入並採用 DLL 資料夾內的字型 */
static int  g_charset_fix = 1;               /* 1 = 本地字型缺 CP936 旗標時在記憶體中補上 */
static int  g_debug = 0;
static int  g_encoding_enabled = 1;
static char g_logpath[MAX_PATH];
static DWORD g_exe_base = 0;
static DWORD g_exe_size = 0;

#define READER_MAX_DEPTH 128

/*
 * 每個 ReaderWrap 層級各自保存一筆 WCTMB Query。
 * FLS 隔離不同執行緒，陣列索引隔離巢狀 ReaderWrap。
 */
typedef struct {
    LPCWSTR text;
    LPCSTR defaultChar;
    LPBOOL usedDefaultChar;
    UINT codePage;
    DWORD flags;
    int wideLen;
    int required;
    DWORD callerRva;
    BOOL valid;
} WCTMBQueryState;

typedef struct {
    DWORD depth;
    DWORD returnAddress[READER_MAX_DEPTH];
    WCTMBQueryState wctmbQuery[READER_MAX_DEPTH];
} ReaderThreadState;

static DWORD g_readerFls = FLS_OUT_OF_INDEXES;

__attribute__((used))
volatile DWORD g_realReader = 0;

/* 呼叫位置不在主 EXE 映像內時回傳 0xFFFFFFFF。 */
static DWORD exe_rva_from_address(DWORD address) {
    if (!g_exe_base || !g_exe_size || address < g_exe_base)
        return 0xFFFFFFFFUL;

    DWORD rva = address - g_exe_base;
    return rva < g_exe_size ? rva : 0xFFFFFFFFUL;
}

/* ---------------- UTF-8 Log ---------------- */

static void log_vwrite_(const char *fmt, va_list ap) {
    char line[4096];

    int prefix = snprintf(
        line,
        sizeof(line),
        "[PID=%lu TID=%lu] ",
        (unsigned long)GetCurrentProcessId(),
        (unsigned long)GetCurrentThreadId()
    );

    if (prefix < 0 || prefix >= (int)sizeof(line) - 3)
        return;

    int body_cap = (int)sizeof(line) - prefix - 3;

    int body_len = vsnprintf(
        line + prefix,
        (size_t)body_cap + 1,
        fmt,
        ap
    );

    if (body_len < 0)
        return;

    if (body_len > body_cap)
        body_len = body_cap;

    size_t total = (size_t)prefix + (size_t)body_len;

    line[total++] = '\r';
    line[total++] = '\n';

    FILE *f = fopen(g_logpath, "ab+");

    if (!f)
        return;

    /* 新檔案才寫入 BOM，不覆蓋舊檔案。 */
    if (fseek(f, 0, SEEK_END) == 0 && ftell(f) == 0) {
        static const unsigned char bom[3] = {
            0xEF, 0xBB, 0xBF
        };

        fwrite(bom, 1, sizeof(bom), f);
    }

    fwrite(line, 1, total, f);

    fclose(f);
}

/* 一般 Log：只在 Debug>=1 時寫入。 */
static void logf_(const char *fmt, ...) {
    if (!g_debug) return;

    va_list ap;
    va_start(ap, fmt);
    log_vwrite_(fmt, ap);
    va_end(ap);
}

/* 警告：無論 Debug 設定都寫入。只用於設定錯誤這類使用者必須看見的訊息。 */
static void warnf_(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    log_vwrite_(fmt, ap);
    va_end(ap);
}

/*
 * 將 ANSI 字串轉成 UTF-8。
 * 優先使用目前執行緒 ANSI Code Page，再嘗試系統 ANSI Code Page。
 */
static BOOL ansi_to_utf8(
    const char *src,
    char *dst,
    int dst_cap
) {
    if (!src || !dst || dst_cap <= 0)
        return FALSE;

    dst[0] = 0;

    const UINT codepages[2] = {
        CP_THREAD_ACP,
        CP_ACP
    };

    for (int i = 0; i < 2; i++) {

        if (i == 1 && codepages[1] == codepages[0])
            continue;

        int wide_count = MultiByteToWideChar(
            codepages[i],
            0,
            src,
            -1,
            NULL,
            0
        );

        if (wide_count <= 0)
            continue;

        WCHAR *wide = (WCHAR *)HeapAlloc(
            GetProcessHeap(),
            0,
            (SIZE_T)wide_count * sizeof(WCHAR)
        );

        if (!wide)
            return FALSE;

        BOOL ok = FALSE;

        if (MultiByteToWideChar(
                codepages[i],
                0,
                src,
                -1,
                wide,
                wide_count
            ) == wide_count) {

            int utf8_count = WideCharToMultiByte(
                CP_UTF8,
                0,
                wide,
                -1,
                NULL,
                0,
                NULL,
                NULL
            );

            if (utf8_count > 0 && utf8_count <= dst_cap) {

                int written = WideCharToMultiByte(
                    CP_UTF8,
                    0,
                    wide,
                    -1,
                    dst,
                    dst_cap,
                    NULL,
                    NULL
                );

                ok = (written == utf8_count);
            }
        }

        HeapFree(GetProcessHeap(), 0, wide);

        if (ok)
            return TRUE;

        dst[0] = 0;
    }

    return FALSE;
}

/* ---------------- 真正的 version.dll 轉接 ---------------- */

static HMODULE g_realVer;

/*
 * 載入原版 version.dll 發生在讀取 ini 之前，此時 Log 路徑尚未決定，
 * 所以先把結果記在這裡，等 init() 讀完 ini 後再回報。
 */
enum {
    RV_OK = 0,
    RV_NO_SYSDIR,     /* 取不到系統目錄，或路徑過長 */
    RV_LOAD_FAILED,   /* LoadLibraryA 失敗 */
    RV_MISSING_EXPORT /* 載入成功，但缺少需要的匯出函式 */
};

typedef struct {
    int   stage;
    DWORD lastError;
    char  path[MAX_PATH];
    char  missing[160];   /* 缺少的匯出函式名稱，逗號分隔 */
} RealVerStatus;

static RealVerStatus g_realVerStatus;
static volatile LONG g_pending_error;  /* 1 = 有待顯示的錯誤訊息 */
static volatile LONG g_error_shown;    /* 1 = 已顯示過（每個程序只顯示一次） */

typedef BOOL (WINAPI *PFN_GFVI)(
    LPCSTR, DWORD, DWORD, LPVOID
);

typedef DWORD (WINAPI *PFN_GFVIS)(
    LPCSTR, LPDWORD
);

typedef BOOL (WINAPI *PFN_VQV)(
    LPCVOID, LPCSTR, LPVOID *, PUINT
);

static PFN_GFVI p_GFVI;
static PFN_GFVIS p_GFVIS;
static PFN_VQV p_VQV;

static BOOL ensure_initialized(void);

__declspec(dllexport)
BOOL WINAPI GetFileVersionInfoA(
    LPCSTR a,
    DWORD b,
    DWORD c,
    LPVOID d
) {
    DWORD saved = GetLastError();

    if (!ensure_initialized()) {
        SetLastError(saved);
        return FALSE;
    }

    SetLastError(saved);

    if (!p_GFVI) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return FALSE;
    }

    return p_GFVI(a, b, c, d);
}

__declspec(dllexport)
DWORD WINAPI GetFileVersionInfoSizeA(
    LPCSTR a,
    LPDWORD b
) {
    DWORD saved = GetLastError();

    if (!ensure_initialized()) {
        SetLastError(saved);
        return 0;
    }

    SetLastError(saved);

    if (!p_GFVIS) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return 0;
    }

    return p_GFVIS(a, b);
}

__declspec(dllexport)
BOOL WINAPI VerQueryValueA(
    LPCVOID a,
    LPCSTR b,
    LPVOID *c,
    PUINT d
) {
    DWORD saved = GetLastError();

    if (!ensure_initialized()) {
        SetLastError(saved);
        return FALSE;
    }

    SetLastError(saved);

    if (!p_VQV) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return FALSE;
    }

    return p_VQV(a, b, c, d);
}

static void note_missing_export(const char *name) {
    size_t used = strlen(g_realVerStatus.missing);
    size_t need = strlen(name) + (used ? 2 : 0);

    if (used + need + 1 > sizeof(g_realVerStatus.missing))
        return;

    if (used) {
        g_realVerStatus.missing[used++] = ',';
        g_realVerStatus.missing[used++] = ' ';
    }

    memcpy(g_realVerStatus.missing + used, name, strlen(name) + 1);
}

static void load_real_version(void) {
    char p[MAX_PATH];

    memset(&g_realVerStatus, 0, sizeof(g_realVerStatus));

    UINT n = GetSystemDirectoryA(p, MAX_PATH);

    static const char suffix[] = "\\version.dll";

    if (!n ||
        n >= MAX_PATH ||
        n + sizeof(suffix) > MAX_PATH) {

        g_realVerStatus.stage = RV_NO_SYSDIR;
        g_realVerStatus.lastError = GetLastError();
        return;
    }

    memcpy(p + n, suffix, sizeof(suffix));

    lstrcpynA(g_realVerStatus.path, p, sizeof(g_realVerStatus.path));

    g_realVer = LoadLibraryA(p);

    if (!g_realVer) {
        g_realVerStatus.stage = RV_LOAD_FAILED;
        g_realVerStatus.lastError = GetLastError();
        return;
    }

    p_GFVI = (PFN_GFVI)(void *)GetProcAddress(
        g_realVer,
        "GetFileVersionInfoA"
    );

    p_GFVIS = (PFN_GFVIS)(void *)GetProcAddress(
        g_realVer,
        "GetFileVersionInfoSizeA"
    );

    p_VQV = (PFN_VQV)(void *)GetProcAddress(
        g_realVer,
        "VerQueryValueA"
    );

    if (!p_GFVI)
        note_missing_export("GetFileVersionInfoA");

    if (!p_GFVIS)
        note_missing_export("GetFileVersionInfoSizeA");

    if (!p_VQV)
        note_missing_export("VerQueryValueA");

    if (g_realVerStatus.missing[0]) {
        g_realVerStatus.stage = RV_MISSING_EXPORT;
        g_realVerStatus.lastError = ERROR_PROC_NOT_FOUND;
    }
}

/* ---------------- IAT 修補 ---------------- */

static BOOL patch_iat(
    HMODULE mod,
    const char *dll,
    const char *func,
    void *hook
) {
    BYTE *b = (BYTE *)mod;

    IMAGE_DOS_HEADER *dh =
        (IMAGE_DOS_HEADER *)b;

    if (dh->e_magic != IMAGE_DOS_SIGNATURE)
        return FALSE;

    IMAGE_NT_HEADERS *nt =
        (IMAGE_NT_HEADERS *)(b + dh->e_lfanew);

    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return FALSE;

    DWORD rva =
        nt->OptionalHeader.DataDirectory[
            IMAGE_DIRECTORY_ENTRY_IMPORT
        ].VirtualAddress;

    if (!rva)
        return FALSE;

    for (
        IMAGE_IMPORT_DESCRIPTOR *d =
            (IMAGE_IMPORT_DESCRIPTOR *)(b + rva);
        d->Name;
        d++
    ) {
        if (lstrcmpiA(
                (const char *)(b + d->Name),
                dll
            ))
            continue;

        IMAGE_THUNK_DATA *oft =
            (IMAGE_THUNK_DATA *)(
                b + (
                    d->OriginalFirstThunk
                    ? d->OriginalFirstThunk
                    : d->FirstThunk
                )
            );

        IMAGE_THUNK_DATA *ft =
            (IMAGE_THUNK_DATA *)(b + d->FirstThunk);

        for (; oft->u1.AddressOfData; oft++, ft++) {

            if (IMAGE_SNAP_BY_ORDINAL32(oft->u1.Ordinal))
                continue;

            IMAGE_IMPORT_BY_NAME *n =
                (IMAGE_IMPORT_BY_NAME *)(
                    b + oft->u1.AddressOfData
                );

            if (strcmp((const char *)n->Name, func))
                continue;

            DWORD old;

            if (!VirtualProtect(
                    &ft->u1.Function,
                    4,
                    PAGE_READWRITE,
                    &old
                ))
                return FALSE;

            ft->u1.Function = (DWORD)hook;

            VirtualProtect(
                &ft->u1.Function,
                4,
                old,
                &old
            );

            return TRUE;
        }
    }

    return FALSE;
}

/* ---------------- HEX Log ---------------- */

static void hex_(
    char *dst,
    size_t n,
    const unsigned char *p,
    int len
) {
    size_t o = 0;

    for (int i = 0; i < len && o + 4 < n; i++) {
        o += wsprintfA(
            dst + o,
            "%02X ",
            p[i]
        );
    }

    dst[o] = 0;
}

/*
 * 僅供 Debug=2 診斷使用。
 * 透過 ReadProcessMemory 讀取目前程序的目的緩衝區，避免直接解參考
 * 無效位址；讀取長度不超過呼叫端原始提供的 sl，也不超過本地快照容量。
 * 保留呼叫前的 LastError，避免診斷讀取影響後續 WCTMB。
 */
#define WCTMB_DIAG_CAPTURE_MAX 96

static BOOL snapshot_output_buffer(
    LPCSTR source,
    int capacity,
    BYTE *buffer,
    SIZE_T buffer_capacity,
    SIZE_T *bytes_read
) {
    DWORD saved_error = GetLastError();
    SIZE_T request = 0;
    SIZE_T got = 0;
    BOOL ok = FALSE;

    if (bytes_read)
        *bytes_read = 0;

    if (source && capacity > 0 && buffer && buffer_capacity > 0) {
        request = (SIZE_T)capacity;

        if (request > buffer_capacity)
            request = buffer_capacity;

        ok = ReadProcessMemory(
            GetCurrentProcess(),
            (LPCVOID)source,
            buffer,
            request,
            &got
        );

        if (bytes_read)
            *bytes_read = got;
    }

    SetLastError(saved_error);

    return ok && got == request;
}

/*
 * 檢查 [p, p+n) 是否整段都是已提交、可寫入、非 guard 的記憶體。
 * 供條件式 +1 使用：只有確認多出的 1 byte 位於可寫入記憶體時才放大容量。
 * VirtualQuery 失敗時可能改變 LastError，呼叫端須自行保存與還原。
 */
static BOOL range_writable(const void *p, SIZE_T n) {
    const BYTE *cur = (const BYTE *)p;
    const BYTE *end = cur + n;

    if (!p || n == 0 || end < cur)
        return FALSE;

    while (cur < end) {
        MEMORY_BASIC_INFORMATION mbi;

        if (VirtualQuery(cur, &mbi, sizeof(mbi)) == 0)
            return FALSE;

        if (mbi.State != MEM_COMMIT ||
            (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
            !(mbi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY |
                             PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
            return FALSE;

        const BYTE *region_end =
            (const BYTE *)mbi.BaseAddress + mbi.RegionSize;

        if (region_end <= cur)
            return FALSE;

        cur = region_end;
    }

    return TRUE;
}

/* ---------------- hooks ---------------- */

typedef HFONT (WINAPI *PFN_CFIA)(
    const LOGFONTA *
);

typedef int (WINAPI *PFN_WCTMB)(
    UINT,
    DWORD,
    LPCWSTR,
    int,
    LPSTR,
    int,
    LPCSTR,
    LPBOOL
);

typedef HMODULE (WINAPI *PFN_LLA)(
    LPCSTR
);

static PFN_CFIA real_CFIA;
static PFN_WCTMB real_WCTMB;
static PFN_LLA real_LLA;

/* ---------------- 字型 Hook ---------------- */

static HFONT WINAPI My_CFIA(
    const LOGFONTA *in
) {
    if (!in)
        return real_CFIA(in);

    LOGFONTA lf = *in;

    /*
     * EncodingEnabled=0：
     * 保留遊戲原始 lfCharSet，只替換字型名稱。
     *
     * EncodingEnabled=1：
     * 使用 INI Charset。
     */
    if (g_encoding_enabled)
        lf.lfCharSet = (BYTE)g_charset;

    if (g_face[0]) {
        memset(lf.lfFaceName, 0, LF_FACESIZE);

        lstrcpynA(
            lf.lfFaceName,
            g_face,
            LF_FACESIZE
        );
    }

    if (g_weight > 0 && lf.lfWeight < 400)
        lf.lfWeight = g_weight;

    if (g_hscale != 100) {
        long h = lf.lfHeight * g_hscale;

        lf.lfHeight = (LONG)(
            (h < 0)
            ? (h - 50) / 100
            : (h + 50) / 100
        );
    }

    return real_CFIA(&lf);
}

/* ---------------- FLS 狀態 ---------------- */

static VOID CALLBACK reader_state_cleanup(PVOID data) {
    if (data)
        HeapFree(GetProcessHeap(), 0, data);
}

static ReaderThreadState *reader_state_get(BOOL create) {
    if (g_readerFls == FLS_OUT_OF_INDEXES)
        return NULL;

    ReaderThreadState *state =
        (ReaderThreadState *)FlsGetValue(g_readerFls);

    if (!state && create) {

        HANDLE heap = GetProcessHeap();

        state = (ReaderThreadState *)HeapAlloc(
            heap,
            HEAP_ZERO_MEMORY,
            sizeof(*state)
        );

        if (!state)
            return NULL;

        if (!FlsSetValue(g_readerFls, state)) {
            HeapFree(heap, 0, state);
            return NULL;
        }
    }

    return state;
}

static BOOL reader_active(void) {
    DWORD saved = GetLastError();

    ReaderThreadState *state =
        reader_state_get(FALSE);

    BOOL active =
        (state && state->depth != 0);

    SetLastError(saved);

    return active;
}

/* 由 ReaderWrap 組語呼叫。 */

BOOL __attribute__((noinline, used))
reader_enter(DWORD return_address) {
    DWORD saved = GetLastError();

    ReaderThreadState *state =
        reader_state_get(TRUE);

    BOOL ok = FALSE;

    if (state && state->depth < READER_MAX_DEPTH) {
        DWORD index = state->depth;

        /*
         * 新 ReaderWrap 層級先清空自己的查詢槽。
         * 不沿用前一次 ReaderWrap 留下的配對資料。
         */
        memset(
            &state->wctmbQuery[index],
            0,
            sizeof(state->wctmbQuery[index])
        );

        state->returnAddress[index] = return_address;
        state->depth = index + 1;

        ok = TRUE;
    }

    SetLastError(saved);

    return ok;
}

/* 由 ReaderWrap 組語呼叫。 */

DWORD __attribute__((noinline, used))
reader_leave(void) {
    DWORD saved = GetLastError();

    ReaderThreadState *state =
        reader_state_get(FALSE);

    DWORD return_address = 0;

    if (state && state->depth != 0) {
        DWORD index = state->depth - 1;

        return_address =
            state->returnAddress[index];

        /*
         * 離開本層 ReaderWrap 時清除本層查詢紀錄。
         * 不清除父層資料，避免巢狀 ReaderWrap 互相干擾。
         */
        memset(
            &state->wctmbQuery[index],
            0,
            sizeof(state->wctmbQuery[index])
        );

        state->depth = index;
    }

    SetLastError(saved);

    return return_address;
}

/* ---------------- WideCharToMultiByte Hook ---------------- */

/*
 * noinline is intentional: __builtin_return_address(0) must identify
 * the EXE call site, not a compiler-inlined copy of this hook.
 */
static int WINAPI My_WCTMB(
    UINT cp,
    DWORD fl,
    LPCWSTR ws,
    int wl,
    LPSTR s,
    int sl,
    LPCSTR dc,
    LPBOOL ud
) __attribute__((noinline));

static int WINAPI My_WCTMB(
    UINT cp,
    DWORD fl,
    LPCWSTR ws,
    int wl,
    LPSTR s,
    int sl,
    LPCSTR dc,
    LPBOOL ud
) {
    UINT in = cp;

    BOOL in_reader = reader_active();

    DWORD caller =
        (DWORD)(ULONG_PTR)__builtin_return_address(0);

    DWORD caller_rva =
        exe_rva_from_address(caller);

    /* ReaderWrap 內固定 CP936；範圍外維持 CP932。 */
    if (cp == CP_THREAD_ACP)
        cp = in_reader ? CP_GBK_TEXT : CP_SJIS_TEXT;

    BOOL is_query =
        (s == NULL && sl == 0);

    /*
     * Query/Convert 配對屬於實際執行邏輯，不依賴 Debug。
     *
     * FLS 隔離不同執行緒。
     * wctmbQuery[depth-1] 隔離目前 ReaderWrap 巢狀層級。
     */
    DWORD error_before_state = GetLastError();

    ReaderThreadState *state = NULL;
    WCTMBQueryState *query_state = NULL;

    if (in_reader) {
        state = reader_state_get(FALSE);

        if (state &&
            state->depth != 0 &&
            state->depth <= READER_MAX_DEPTH) {

            query_state =
                &state->wctmbQuery[state->depth - 1];
        }
    }

    int api_sl = sl;

    BOOL paired = FALSE;
    BOOL fix_plus1 = FALSE;

    int paired_required = -1;
    int capacity_gap = -1;

    DWORD query_caller_rva = 0xFFFFFFFFUL;

    if (query_state) {

        if (is_query) {

            /*
             * 新 Query 覆蓋本層舊 Query。
             * API 成功後才會重新建立有效紀錄。
             */
            query_state->valid = FALSE;

        } else {

            /*
             * 下一次非 Query 呼叫會消耗本層查詢。
             * 所有參數完全相符才視為有效配對。
             */
            if (query_state->valid &&
                query_state->text == ws &&
                query_state->defaultChar == dc &&
                query_state->usedDefaultChar == ud &&
                query_state->codePage == cp &&
                query_state->flags == fl &&
                query_state->wideLen == wl) {

                paired = TRUE;

                paired_required =
                    query_state->required;

                query_caller_rva =
                    query_state->callerRva;

                if (paired_required >= 0 && sl >= 0)
                    capacity_gap = paired_required - sl;

                /*
                 * 條件式 +1：
                 *
                 * 1. 位於 ReaderWrap。
                 * 2. Query/Convert 已配對。
                 * 3. Query/Convert 參數完全相同。
                 * 4. CP936。
                 * 5. cchWideChar = -1。
                 * 6. Query need 恰好比 sl 多 1 byte。
                 * 7. Query 與 Convert 兩個呼叫位置都在主 EXE 映像內。
                 * 8. 目的緩衝區的 need 位元組是可寫入的已提交記憶體。
                 * 9. need 不超過 PLUS1_MAX_CAPACITY。
                 *
                 * 使用 Query 回傳的實際需求容量，不自行計算 sl+1。
                 */
                if (s != NULL &&
                    cp == CP_GBK_TEXT &&
                    wl == -1 &&
                    sl >= 0 &&
                    paired_required > sl &&
                    paired_required - sl == 1 &&
                    paired_required <= PLUS1_MAX_CAPACITY &&
                    caller_rva != 0xFFFFFFFFUL &&
                    query_caller_rva != 0xFFFFFFFFUL &&
                    range_writable(s, (SIZE_T)paired_required)) {

                    api_sl = paired_required;
                    fix_plus1 = TRUE;
                }
            }

            /*
             * 不論配對成功與否，本次非 Query 呼叫都消耗紀錄，
             * 避免舊 Query 被後續無關呼叫誤用。
             */
            query_state->valid = FALSE;
        }
    }

    /*
     * FLS 狀態查詢不得改變真正 WCTMB 呼叫所看到的 LastError。
     */
    SetLastError(error_before_state);

    /*
     * 僅在 Debug=2、ReaderWrap 範圍內擷取目的緩衝區。
     *
     * 快照嚴格限制在呼叫端原始 sl 範圍：
     * 不讀取額外增加的 1 byte，也不修改遊戲緩衝區。
     */
    BOOL capture_destination =
        (g_debug >= 2 && in_reader && ws && s && sl > 0);

    BYTE destination_before[WCTMB_DIAG_CAPTURE_MAX];

    SIZE_T destination_before_read = 0;

    BOOL destination_before_ok = FALSE;

    if (capture_destination) {
        memset(
            destination_before,
            0,
            sizeof(destination_before)
        );

        destination_before_ok =
            snapshot_output_buffer(
                s,
                sl,
                destination_before,
                sizeof(destination_before),
                &destination_before_read
            );
    }

    /*
     * 只有符合條件的呼叫使用 api_sl。
     * 其餘呼叫仍使用原始 sl。
     */
    int r = real_WCTMB(
        cp,
        fl,
        ws,
        wl,
        s,
        api_sl,
        dc,
        ud
    );

    DWORD api_error = GetLastError();

    /*
     * 成功的 Query 才建立配對資料。
     * Query 本身的原始 API 參數、回傳值與 LastError 不變。
     */
    if (is_query && query_state) {

        if (r > 0) {

            query_state->text = ws;
            query_state->defaultChar = dc;
            query_state->usedDefaultChar = ud;
            query_state->codePage = cp;
            query_state->flags = fl;
            query_state->wideLen = wl;
            query_state->required = r;
            query_state->callerRva = caller_rva;
            query_state->valid = TRUE;

            paired_required = r;
            query_caller_rva = caller_rva;

        } else {

            query_state->valid = FALSE;
        }
    }

    /* ---------------- Debug 診斷 ---------------- */

    if (g_debug >= 2 && in_reader && ws) {

        char w[300];
        char o[300];

        BYTE destination_after[WCTMB_DIAG_CAPTURE_MAX];

        SIZE_T destination_after_read = 0;

        BOOL destination_after_ok = FALSE;

        SIZE_T destination_snapshot_request = 0;

        int destination_changed = -1;

        char destination_before_hex[300] = "<skip>";
        char destination_after_hex[300] = "<skip>";

        if (capture_destination) {

            memset(
                destination_after,
                0,
                sizeof(destination_after)
            );

            destination_snapshot_request =
                (SIZE_T)sl;

            if (destination_snapshot_request >
                WCTMB_DIAG_CAPTURE_MAX) {

                destination_snapshot_request =
                    WCTMB_DIAG_CAPTURE_MAX;
            }

            destination_after_ok =
                snapshot_output_buffer(
                    s,
                    sl,
                    destination_after,
                    sizeof(destination_after),
                    &destination_after_read
                );

            if (destination_before_read > 0) {

                hex_(
                    destination_before_hex,
                    sizeof(destination_before_hex),
                    destination_before,
                    (int)destination_before_read
                );

            } else {

                lstrcpynA(
                    destination_before_hex,
                    "<unreadable>",
                    sizeof(destination_before_hex)
                );
            }

            if (destination_after_read > 0) {

                hex_(
                    destination_after_hex,
                    sizeof(destination_after_hex),
                    destination_after,
                    (int)destination_after_read
                );

            } else {

                lstrcpynA(
                    destination_after_hex,
                    "<unreadable>",
                    sizeof(destination_after_hex)
                );
            }

            if (destination_before_read > 0 &&
                destination_after_read > 0) {

                SIZE_T compare_count =
                    destination_before_read <
                    destination_after_read
                    ? destination_before_read
                    : destination_after_read;

                destination_changed = 0;

                for (SIZE_T i = 0; i < compare_count; i++) {

                    if (destination_before[i] !=
                        destination_after[i]) {

                        destination_changed++;
                    }
                }
            }
        }

        int n = wl;

        if (n < 0) {

            n = 0;

            while (n < 64 && ws[n])
                n++;

            n++;

            if (n > 64)
                n = 64;
        }

        if (n > 40)
            n = 40;

        hex_(
            w,
            sizeof(w),
            (const unsigned char *)ws,
            n * 2
        );

        /*
         * 只在 API 成功時記錄輸出。
         * 輸出診斷仍限制在原始 sl 範圍，不額外讀取第 sl byte。
         */
        if (r > 0 && s && sl > 0) {

            int out_len = r;

            if (out_len > sl)
                out_len = sl;

            if (out_len > 48)
                out_len = 48;

            hex_(
                o,
                sizeof(o),
                (const unsigned char *)s,
                out_len
            );

        } else {

            lstrcpynA(
                o,
                "<none>",
                sizeof(o)
            );
        }

        logf_(
            "WCTMB kind=%s caller=%08lX rva=%08lX query_rva=%08lX paired=%d need=%d sl=%d api_sl=%d fix_plus1=%d gap=%d in=%u->cp=%u wl=%d r=%d err=%lu src=%p dst=%p dst_req=%lu pre_read=%lu pre_ok=%d pre=%s post_read=%lu post_ok=%d post=%s changed=%d | UTF16: %s| out: %s",

            is_query ? "QUERY" : (s ? "CONVERT" : "OTHER"),

            (unsigned long)caller,
            (unsigned long)caller_rva,
            (unsigned long)query_caller_rva,

            paired,
            paired_required,
            sl,
            api_sl,
            fix_plus1,
            capacity_gap,

            in,
            cp,
            wl,
            r,

            (unsigned long)(r == 0 ? api_error : 0),

            (const void *)ws,
            (void *)s,

            (unsigned long)destination_snapshot_request,

            (unsigned long)destination_before_read,
            destination_before_ok,
            destination_before_hex,

            (unsigned long)destination_after_read,
            destination_after_ok,
            destination_after_hex,

            destination_changed,

            w,
            o
        );
    }

    /*
     * Debug 診斷與內部配對不得改變真正 WCTMB 回傳後的 LastError。
     */
    SetLastError(api_error);

    return r;
}

/* ---------------- 視窗標題追蹤 ---------------- */

typedef HWND (WINAPI *PFN_CWEA)(
    DWORD,
    LPCSTR,
    LPCSTR,
    DWORD,
    int,
    int,
    int,
    int,
    HWND,
    HMENU,
    HINSTANCE,
    LPVOID
);

typedef BOOL (WINAPI *PFN_SWTA)(
    HWND,
    LPCSTR
);

static PFN_CWEA real_CWEA;
static PFN_SWTA real_SWTA;

static void log_title_(
    const char *api,
    LPCSTR t
) {
    if (!t || (((ULONG_PTR)t) >> 16) == 0)
        return;

    int n = lstrlenA(t);

    char h[400];

    hex_(
        h,
        sizeof(h),
        (const unsigned char *)t,
        n > 60 ? 60 : n
    );

    logf_(
        "%s title(%d bytes): %s",
        api,
        n,
        h
    );
}

static HWND WINAPI My_CWEA(
    DWORD ex,
    LPCSTR cls,
    LPCSTR name,
    DWORD st,
    int x,
    int y,
    int w,
    int h,
    HWND p,
    HMENU m,
    HINSTANCE i,
    LPVOID lp
) {
    if (g_debug >= 2)
        log_title_("CreateWindowExA", name);

    return real_CWEA(
        ex,
        cls,
        name,
        st,
        x,
        y,
        w,
        h,
        p,
        m,
        i,
        lp
    );
}

static BOOL WINAPI My_SWTA(
    HWND h,
    LPCSTR t
) {
    if (g_debug >= 2)
        log_title_("SetWindowTextA", t);

    return real_SWTA(h, t);
}

/* ---------------- 動態模組字型 Hook ---------------- */

static void hook_module_fonts(HMODULE m) {
    patch_iat(
        m,
        "GDI32.dll",
        "CreateFontIndirectA",
        My_CFIA
    );
}

static HMODULE WINAPI My_LLA(LPCSTR name) {

    HMODULE h = real_LLA(name);

    DWORD api_error = GetLastError();

    if (h) {

        hook_module_fonts(h);

        if (name) {

            char path_utf8[4096];

            if (ansi_to_utf8(
                    name,
                    path_utf8,
                    sizeof(path_utf8)
                )) {

                logf_(
                    "LoadLibraryA(%s) -> font hook applied",
                    path_utf8
                );

            } else {

                char raw[256];

                int raw_len = lstrlenA(name);

                if (raw_len > 60)
                    raw_len = 60;

                hex_(
                    raw,
                    sizeof(raw),
                    (const unsigned char *)name,
                    raw_len
                );

                logf_(
                    "LoadLibraryA(<ANSI-to-UTF-8 failed; raw bytes: %s>) -> font hook applied",
                    raw
                );
            }

        } else {

            logf_(
                "LoadLibraryA(?) -> font hook applied"
            );
        }
    }

    SetLastError(api_error);

    return h;
}

/* ---------------- ReaderWrap ---------------- */

__asm__(
    ".text\n.globl _ReaderWrap\n_ReaderWrap:\n"

    "  pushl %eax\n"
    "  pushl %ecx\n"
    "  pushl %edx\n"

    "  movl 12(%esp), %eax\n"
    "  pushl %eax\n"

    "  call _reader_enter\n"

    "  testl %eax, %eax\n"
    "  jz 1f\n"

    "  addl $4, %esp\n"

    "  popl %edx\n"
    "  popl %ecx\n"
    "  popl %eax\n"

    "  addl $4, %esp\n"

    "  call *_g_realReader\n"

    "  pushl %edx\n"
    "  pushl %eax\n"

    "  call _reader_leave\n"

    "  pushl %eax\n"

    "  movl 4(%esp), %eax\n"
    "  movl 8(%esp), %edx\n"

    "  ret $8\n"

    "1:\n"

    "  addl $4, %esp\n"

    "  popl %edx\n"
    "  popl %ecx\n"
    "  popl %eax\n"

    "  jmp *_g_realReader\n"
);

extern void ReaderWrap(void);

/* ---------------- Reader 呼叫點修補 ---------------- */

static BOOL patch_reader_site(DWORD va) {

    BYTE *p = (BYTE *)va;

    DWORD old;

    if (IsBadReadPtr(p, 5) || p[0] != 0xE8)
        return FALSE;

    if (
        (DWORD)(p + 5 + *(int *)(p + 1))
        != g_realReader
    )
        return FALSE;

    if (!VirtualProtect(
            p,
            5,
            PAGE_EXECUTE_READWRITE,
            &old
        ))
        return FALSE;

    *(int *)(p + 1) =
        (int)((BYTE *)ReaderWrap - (p + 5));

    VirtualProtect(p, 5, old, &old);

    FlushInstructionCache(
        GetCurrentProcess(),
        p,
        5
    );

    return TRUE;
}

/* ---------------- GBK 位元組修補 ---------------- */

static BOOL patch_bytes(
    DWORD va,
    const BYTE *expect,
    const BYTE *repl,
    int n
) {
    BYTE *p = (BYTE *)va;

    DWORD old;

    if (IsBadReadPtr(p, n) ||
        memcmp(p, expect, n))
        return FALSE;

    if (!VirtualProtect(
            p,
            n,
            PAGE_READWRITE,
            &old
        ))
        return FALSE;

    memcpy(p, repl, n);

    VirtualProtect(p, n, old, &old);

    return TRUE;
}

/* ---------------- INI ---------------- */

static void read_ini(void) {

    char exe[MAX_PATH];
    char ini[MAX_PATH];

    GetModuleFileNameA(
        NULL,
        exe,
        MAX_PATH
    );

    char *s = strrchr(exe, '\\');

    if (s)
        *s = 0;

    wsprintfA(
        ini,
        "%s\\ChihanaGBK.ini",
        exe
    );

    wsprintfA(
        g_logpath,
        "%s\\ChihanaGBK.log",
        exe
    );

    g_encoding_enabled =
        GetPrivateProfileIntA(
            "Options",
            "EncodingEnabled",
            1,
            ini
        ) != 0;

    g_debug =
        GetPrivateProfileIntA(
            "Options",
            "Debug",
            0,
            ini
        );

    g_show_errors =
        GetPrivateProfileIntA(
            "Options",
            "ShowErrors",
            1,
            ini
        ) != 0;

    GetPrivateProfileStringA(
        "Font",
        "Face",
        "SimHei",
        g_face,
        LF_FACESIZE,
        ini
    );

    g_local_font =
        GetPrivateProfileIntA(
            "Font",
            "LocalFont",
            1,
            ini
        ) != 0;

    g_charset_fix =
        GetPrivateProfileIntA("Font", "CharsetFix", 1, ini) != 0;

    GetPrivateProfileStringA(
        "Font",
        "FontDir",
        "",
        g_font_dir,
        sizeof(g_font_dir),
        ini
    );

    GetPrivateProfileStringA(
        "Font",
        "FontFile",
        "",
        g_font_file,
        sizeof(g_font_file),
        ini
    );

    g_charset =
        GetPrivateProfileIntA(
            "Font",
            "Charset",
            GBK_CHARSET,
            ini
        );

    g_weight =
        GetPrivateProfileIntA(
            "Font",
            "Weight",
            0,
            ini
        );

    g_hscale =
        GetPrivateProfileIntA(
            "Font",
            "HeightScale",
            100,
            ini
        );

    if (g_hscale < 10 || g_hscale > 1000) {
        warnf_("WARNING: [Font] HeightScale=%d 超出 10..1000，已改用 100。", g_hscale);
        g_hscale = 100;
    }

    /*
     * 字元集必須與「文字位元組的實際編碼」一致：
     * GDI 畫 ANSI 文字時，依字型字集決定用哪個碼頁解碼位元組。
     * 本 DLL 的文字固定為 GBK，所以只接受 134、1(DEFAULT_CHARSET，由系統碼頁 936 決定)
     * 與 0(=自動，等同 134)。其他值（例如 136 Big5、128 日文）會讓 GBK 位元組被
     * 錯誤解碼而整片亂碼，因此改用 134 並寫入警告。
     * EncodingEnabled=0 時不套用字元集，不需驗證。
     */
    if (g_encoding_enabled) {
        if (g_charset == 0) {
            g_charset = GBK_CHARSET;
        } else if (g_charset != GBK_CHARSET && g_charset != 1) {
            warnf_("WARNING: [Font] Charset=%d 與 GBK 文字不相容（應為 %d 或 1），已改用 %d。"
                   "字元集必須與文字位元組的實際編碼一致。",
                   g_charset, GBK_CHARSET, GBK_CHARSET);
            g_charset = GBK_CHARSET;
        }
    }
}

/* ---------------- 初始化 ---------------- */

/* ---------------- 錯誤回報：載入原版 version.dll ---------------- */

static void report_real_version_status(void) {
    if (g_realVerStatus.stage == RV_OK)
        return;

    char path_utf8[MAX_PATH * 4];

    if (!ansi_to_utf8(g_realVerStatus.path, path_utf8, sizeof(path_utf8)))
        lstrcpynA(path_utf8, "<ANSI-to-UTF-8 failed>", sizeof(path_utf8));

    switch (g_realVerStatus.stage) {

    case RV_NO_SYSDIR:
        warnf_("ERROR: 無法取得系統目錄，因此無法載入原版 version.dll（錯誤碼 %lu）。"
               "遊戲呼叫版本查詢函式時會失敗。",
               (unsigned long)g_realVerStatus.lastError);
        break;

    case RV_LOAD_FAILED:
        warnf_("ERROR: 無法載入原版 version.dll：%s（錯誤碼 %lu）。"
               "遊戲呼叫版本查詢函式時會失敗。",
               path_utf8,
               (unsigned long)g_realVerStatus.lastError);
        break;

    default:
        warnf_("ERROR: 原版 version.dll 缺少匯出函式：%s（%s）。"
               "對應的版本查詢函式會失敗。",
               g_realVerStatus.missing,
               path_utf8);
        break;
    }

    if (g_show_errors)
        InterlockedExchange(&g_pending_error, 1);
}

/*
 * 顯示一次錯誤訊息。刻意在 InitOnce 回呼之外、由第一個匯出函式呼叫者執行，
 * 避免在 InitOnce 內進入訊息迴圈。
 */
static void show_pending_error(void) {
    if (!g_pending_error)
        return;

    if (InterlockedCompareExchange(&g_error_shown, 1, 0) != 0)
        return;

    WCHAR text[768];

    wsprintfW(
        text,
        L"ChihanaGBK：%ls（錯誤碼 %lu）。\n\n"
        L"遊戲的版本查詢功能將無法運作，可能導致遊戲異常。\n"
        L"請確認 Windows 系統檔案完整，或暫時移除這個 version.dll。\n"
        L"詳細資訊請見遊戲資料夾內的 ChihanaGBK.log。",
        g_realVerStatus.stage == RV_MISSING_EXPORT
            ? L"原版 version.dll 缺少需要的函式"
            : L"無法載入 Windows 系統的 version.dll",
        (unsigned long)g_realVerStatus.lastError
    );

    MessageBoxW(
        NULL,
        text,
        L"ChihanaGBK",
        MB_OK | MB_ICONWARNING | MB_SETFOREGROUND
    );
}

/* ---------------- 本地字型（DLL 同資料夾） ---------------- */

/*
 * 取用順序：
 *   1. version.dll 所在資料夾（或 FontDir 指定資料夾）內的 .ttf/.ttc/.otf
 *      → 以 FR_PRIVATE 載入，並讀出字型家族名稱自動作為 Face。
 *   2. 沒有字型檔、或讀取/載入失敗 → 維持 ini [Font] Face 指定的系統字型。
 */

typedef int (WINAPI *PFN_AFRE)(LPCWSTR, DWORD, PVOID);

static BOOL wide_to_utf8(const WCHAR *w, char *out, int cap) {
    return WideCharToMultiByte(CP_UTF8, 0, w, -1, out, cap, NULL, NULL) > 0;
}

static BOOL has_font_ext(const WCHAR *name) {
    int n = lstrlenW(name);

    if (n < 5)  /* 至少 "x.ttf" */
        return FALSE;

    const WCHAR *e = name + n - 4;

    return lstrcmpiW(e, L".ttf") == 0 ||
           lstrcmpiW(e, L".ttc") == 0 ||
           lstrcmpiW(e, L".otf") == 0;
}

/* ===== sfnt 'name' 表解析：取出家族名稱（nameID 1，GDI 使用的 Face 名稱） ===== */

typedef BOOL (*FONT_READ_FN)(void *ctx, DWORD offset, void *buf, DWORD size);

static unsigned be16(const BYTE *p) {
    return ((unsigned)p[0] << 8) | (unsigned)p[1];
}

static DWORD be32(const BYTE *p) {
    return ((DWORD)p[0] << 24) | ((DWORD)p[1] << 16) |
           ((DWORD)p[2] << 8)  |  (DWORD)p[3];
}

/*
 * 以 rd 讀取字型資料（可為檔案或記憶體），支援 TrueType(0x00010000/'true')、
 * OpenType('OTTO') 與 TrueType Collection('ttcf'，取第一個字型)。
 * 所有位移與長度都經過檢查，不信任檔案內容；名稱含控制字元（含 NUL）一律拒絕。
 * 名稱選擇優先序：Windows 英文(0x0409) > Windows 其他語言 > Unicode 平台 > Mac Roman。
 * 成功回傳 TRUE，out 為 NUL 結尾的 UTF-16 字串（最多 cap-1 個字元）。
 */
static BOOL font_family_from_reader(FONT_READ_FN rd, void *ctx, WCHAR *out, int cap) {
    BYTE hdr[12];
    DWORD sfnt = 0;

    if (cap < 2 || !rd(ctx, 0, hdr, sizeof(hdr)))
        return FALSE;

    if (memcmp(hdr, "ttcf", 4) == 0) {
        BYTE first[4];
        DWORD fonts = be32(hdr + 8);

        if (fonts == 0 || fonts > 256 || !rd(ctx, 12, first, sizeof(first)))
            return FALSE;

        sfnt = be32(first);

        if (sfnt < 16 || sfnt > 0x7FFFFF00UL || !rd(ctx, sfnt, hdr, sizeof(hdr)))
            return FALSE;
    }

    if (be32(hdr) != 0x00010000UL &&
        memcmp(hdr, "true", 4) != 0 &&
        memcmp(hdr, "OTTO", 4) != 0)
        return FALSE;

    unsigned ntab = be16(hdr + 4);

    if (ntab == 0 || ntab > 64)
        return FALSE;

    BYTE dir[64 * 16];

    if (!rd(ctx, sfnt + 12, dir, ntab * 16))
        return FALSE;

    DWORD name_off = 0, name_len = 0;

    for (unsigned i = 0; i < ntab; i++) {
        const BYTE *e = dir + i * 16;

        if (memcmp(e, "name", 4) == 0) {
            name_off = be32(e + 8);
            name_len = be32(e + 12);
            break;
        }
    }

    if (name_off == 0 || name_off > 0x7FFFFF00UL || name_len < 6)
        return FALSE;

    BYTE nh[6];

    if (!rd(ctx, name_off, nh, sizeof(nh)))
        return FALSE;

    unsigned count   = be16(nh + 2);
    unsigned str_off = be16(nh + 4);

    if (count == 0 || count > 2048 || 6UL + (DWORD)count * 12 > name_len)
        return FALSE;

    BYTE recs[2048 * 12];

    if (!rd(ctx, name_off + 6, recs, count * 12))
        return FALSE;

    int      best_score = 0;
    unsigned best_plat = 0, best_len = 0, best_off = 0;

    for (unsigned i = 0; i < count; i++) {
        const BYTE *r = recs + i * 12;
        unsigned plat = be16(r + 0);
        unsigned enc  = be16(r + 2);
        unsigned lang = be16(r + 4);
        unsigned id   = be16(r + 6);
        unsigned len  = be16(r + 8);
        unsigned off  = be16(r + 10);

        if (id != 1 || len == 0 || len > 128)
            continue;

        if ((unsigned long)str_off + off + len > name_len)
            continue;

        int score = 0;

        if (plat == 3 && (enc == 1 || enc == 10))
            score = (lang == 0x0409) ? 100 : 80;
        else if (plat == 0)
            score = 60;
        else if (plat == 1 && enc == 0)
            score = 40;

        if (score > best_score) {
            best_score = score;
            best_plat  = plat;
            best_len   = len;
            best_off   = off;
        }
    }

    if (!best_score)
        return FALSE;

    BYTE str[128];

    if (!rd(ctx, name_off + str_off + best_off, str, best_len))
        return FALSE;

    unsigned n;

    if (best_plat == 1) {
        n = best_len;

        if (n > (unsigned)cap - 1)
            return FALSE;

        for (unsigned i = 0; i < n; i++) {
            /* 只接受可見的 ASCII；控制字元（含 NUL）與高位元一律拒絕 */
            if (str[i] < 0x20 || str[i] >= 0x7F)
                return FALSE;

            out[i] = (WCHAR)str[i];
        }
    } else {
        if (best_len & 1)
            return FALSE;

        n = best_len / 2;

        if (n > (unsigned)cap - 1)
            return FALSE;

        for (unsigned i = 0; i < n; i++) {
            out[i] = (WCHAR)be16(str + i * 2);

            /* 家族名稱不應含控制字元；內嵌 NUL 會讓字串被截成空白或過短 */
            if (out[i] < 0x20)
                return FALSE;
        }
    }

    out[n] = 0;

    return n > 0;
}

static BOOL file_reader(void *ctx, DWORD offset, void *buf, DWORD size) {
    HANDLE h = (HANDLE)ctx;
    DWORD got = 0;

    if (offset > 0x7FFFFFFFUL)
        return FALSE;

    if (SetFilePointer(h, (LONG)offset, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER &&
        GetLastError() != NO_ERROR)
        return FALSE;

    return ReadFile(h, buf, size, &got, NULL) && got == size;
}

static BOOL read_font_family_name(const WCHAR *path, WCHAR *out, int cap) {
    HANDLE h = CreateFileW(
        path,
        GENERIC_READ,
        FILE_SHARE_READ,
        NULL,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        NULL
    );

    if (h == INVALID_HANDLE_VALUE)
        return FALSE;

    BOOL ok = font_family_from_reader(file_reader, h, out, cap);

    CloseHandle(h);

    return ok;
}

/* UTF-16 家族名稱 → 目前 ANSI 碼頁（LOGFONTA 用）。有字元無法轉換時失敗。 */
static BOOL family_to_ansi(const WCHAR *fam, char *out, int cap) {
    BOOL used_default = FALSE;

    int n = WideCharToMultiByte(
        CP_ACP,
        0,
        fam,
        -1,
        out,
        cap,
        NULL,
        &used_default
    );

    return n > 0 && !used_default;
}

/*
 * 掃描 dir（結尾不含反斜線）內的字型檔，並以 FR_PRIVATE 載入。
 * 回傳找到的字型檔數；列舉失敗（資料夾不存在等）回傳 -1。
 * ok / fail 回報載入成功與失敗的檔案數。
 * chosen 取得「要採用的字型檔名」（只含檔名；載入成功者才會被選）：
 *   prefer 非空 → 檔名（不分大小寫）等於 prefer 者；
 *   否則        → 檔名排序第一個。
 * 沒有符合者 chosen 為空字串。
 */
static int scan_font_dir(
    const WCHAR *dir,
    PFN_AFRE add,
    const WCHAR *prefer,
    WCHAR *chosen,
    int *ok,
    int *fail
) {
    WCHAR pattern[MAX_PATH];
    WCHAR full[MAX_PATH];
    WIN32_FIND_DATAW fd;
    int files = 0;
    int dl = lstrlenW(dir);

    *ok = 0;
    *fail = 0;
    chosen[0] = 0;

    if (dl <= 0 || dl + 3 > MAX_PATH)
        return -1;

    lstrcpyW(pattern, dir);
    lstrcatW(pattern, L"\\*");

    HANDLE h = FindFirstFileW(pattern, &fd);

    if (h == INVALID_HANDLE_VALUE)
        return -1;

    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;

        if (!has_font_ext(fd.cFileName))
            continue;

        if (files >= MAX_FONT_FILES)
            break;

        files++;

        if (dl + 1 + lstrlenW(fd.cFileName) >= MAX_PATH) {
            (*fail)++;
            continue;
        }

        lstrcpyW(full, dir);
        lstrcatW(full, L"\\");
        lstrcatW(full, fd.cFileName);

        if (add(full, FR_PRIVATE, NULL) > 0) {
            (*ok)++;

            if (g_debug) {
                char u[MAX_PATH * 4];

                if (wide_to_utf8(full, u, sizeof(u)))
                    logf_("Font: loaded %s", u);
            }

            if (prefer && prefer[0]) {
                if (lstrcmpiW(fd.cFileName, prefer) == 0)
                    lstrcpyW(chosen, fd.cFileName);
            } else if (!chosen[0] || lstrcmpiW(fd.cFileName, chosen) < 0) {
                lstrcpyW(chosen, fd.cFileName);
            }
        } else {
            (*fail)++;

            char u[MAX_PATH * 4];

            if (!wide_to_utf8(full, u, sizeof(u)))
                lstrcpynA(u, "<UTF-8 failed>", sizeof(u));

            warnf_("WARNING: 無法載入字型檔：%s（錯誤碼 %lu）",
                   u, (unsigned long)GetLastError());
        }

    } while (FindNextFileW(h, &fd));

    FindClose(h);

    return files;
}

/* 取得模組所在資料夾（結尾不含反斜線）。 */
static BOOL module_folder(HMODULE m, WCHAR *out, int cap) {
    DWORD n = GetModuleFileNameW(m, out, (DWORD)cap);

    if (!n || n >= (DWORD)cap)
        return FALSE;

    WCHAR *slash = NULL;

    for (WCHAR *q = out; *q; q++)
        if (*q == L'\\')
            slash = q;

    if (!slash)
        return FALSE;

    *slash = 0;

    return TRUE;
}

/* ---------------- 字型 CP936 旗標自動補齊（僅改記憶體） ---------------- */

#define CP936_BYTE_MASK 0x04          /* ulCodePageRange1 bit 18 位於第 2 個位元組 */
#define MAX_PATCH_FONT  (64UL * 1024UL * 1024UL)

/*
 * 在單一 sfnt（位移 base）的 OS/2 表補上 CP936 旗標。
 * 回傳：1 = 已補上；0 = 本來就有；-1 = 無法處理（結構不符或 OS/2 版本 0）。
 */
static int patch_sfnt_cp936(BYTE *d, DWORD size, DWORD base) {
    if (base > size || size - base < 12)
        return -1;

    DWORD tables = be16(d + base + 4);

    for (DWORD i = 0; i < tables; i++) {
        DWORD rec = base + 12 + i * 16;

        if (rec > size || size - rec < 16)
            return -1;

        if (memcmp(d + rec, "OS/2", 4) != 0)
            continue;

        DWORD off = be32(d + rec + 8);
        DWORD len = be32(d + rec + 12);

        /* 版本 1 起才有 ulCodePageRange1（位移 78，4 bytes） */
        if (off > size || len > size - off || len < 82 || be16(d + off) < 1)
            return -1;

        if (d[off + 79] & CP936_BYTE_MASK)
            return 0;

        d[off + 79] |= CP936_BYTE_MASK;
        return 1;
    }

    return -1;
}

/* TTF／OTF／TTC。回傳值同上；TTC 只要有一個成員被補上就回 1。 */
static int patch_font_cp936(BYTE *d, DWORD size) {
    if (size < 12)
        return -1;

    if (memcmp(d, "ttcf", 4) != 0)
        return patch_sfnt_cp936(d, size, 0);

    DWORD n = be32(d + 8);
    int result = -1;

    if (n == 0 || n > 256 || size - 12 < n * 4)
        return -1;

    for (DWORD i = 0; i < n; i++) {
        int r = patch_sfnt_cp936(d, size, be32(d + 12 + i * 4));

        if (r == 1)
            result = 1;
        else if (r == 0 && result < 0)
            result = 0;
    }

    return result;
}

typedef HANDLE (WINAPI *PFN_AFMR)(PVOID, DWORD, PVOID, DWORD *);
typedef BOOL (WINAPI *PFN_RFRE)(LPCWSTR, DWORD, PVOID);

/* 採用的本地字型缺 CP936 旗標時，改以補過旗標的記憶體副本載入。原檔不變。 */
static void fix_font_charset(const WCHAR *path, const char *name_u,
                             PFN_AFRE add, BYTE *data, DWORD size) {
    int r = patch_font_cp936(data, size);

    if (r == 0) {
        logf_("Font: %s 已宣告支援 CP936，不需修正", name_u);
        return;
    }

    if (r < 0) {
        warnf_("WARNING: %s 無法自動補 CP936 旗標，畫面可能不會套用此字型", name_u);
        return;
    }

    HMODULE gdi = GetModuleHandleA("gdi32.dll");
    PFN_AFMR add_mem = (PFN_AFMR)(void *)GetProcAddress(gdi, "AddFontMemResourceEx");
    PFN_RFRE remove = (PFN_RFRE)(void *)GetProcAddress(gdi, "RemoveFontResourceExW");

    if (!add_mem || !remove) {
        warnf_("WARNING: 系統缺少字型 API，無法修正 %s", name_u);
        return;
    }

    /* 先移除檔案版本，避免同名字型並存 */
    remove(path, FR_PRIVATE, NULL);

    DWORD count = 0;

    if (add_mem(data, size, NULL, &count) && count > 0) {
        logf_("Font: %s 未宣告支援 CP936，已在記憶體中補上旗標（原檔未修改）", name_u);
        return;
    }

    add(path, FR_PRIVATE, NULL);
    warnf_("WARNING: 記憶體字型載入失敗（錯誤碼 %lu），%s 維持原狀",
           (unsigned long)GetLastError(), name_u);
}

static void check_font_charset(const WCHAR *path, const char *name_u, PFN_AFRE add) {
    if (!g_encoding_enabled || !g_charset_fix)
        return;

    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);

    if (h == INVALID_HANDLE_VALUE) {
        warnf_("WARNING: 無法開啟 %s 檢查 CP936 旗標", name_u);
        return;
    }

    DWORD size = GetFileSize(h, NULL);
    BYTE *data = NULL;
    DWORD got = 0;

    if (size != INVALID_FILE_SIZE && size > 0 && size <= MAX_PATCH_FONT)
        data = (BYTE *)HeapAlloc(GetProcessHeap(), 0, size);

    if (data && ReadFile(h, data, size, &got, NULL) && got == size)
        fix_font_charset(path, name_u, add, data, size);
    else
        warnf_("WARNING: 無法讀入 %s（過大或讀取失敗），略過 CP936 旗標檢查", name_u);

    if (data)
        HeapFree(GetProcessHeap(), 0, data);

    CloseHandle(h);
}

static void load_private_fonts(void) {
    if (!g_local_font) {
        logf_("Font: LocalFont=0，不載入本地字型，使用 Face=%s", g_face);
        return;
    }

    WCHAR base[MAX_PATH]    = {0};
    WCHAR dirw[MAX_PATH]    = {0};
    WCHAR full[MAX_PATH]    = {0};
    WCHAR preferw[MAX_PATH] = {0};
    WCHAR chosen[MAX_PATH]  = {0};

    /* 基準資料夾：version.dll 所在資料夾；取不到時退回 EXE 資料夾。 */
    HMODULE self = NULL;

    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            (LPCWSTR)(void *)load_private_fonts,
            &self))
        self = NULL;

    if (!(self && module_folder(self, base, MAX_PATH)) &&
        !module_folder(NULL, base, MAX_PATH)) {
        warnf_("WARNING: 無法取得 DLL／EXE 所在資料夾，已略過本地字型，使用 Face=%s",
               g_face);
        return;
    }

    /* FontDir：空白 = 基準資料夾；絕對路徑照用；相對路徑以基準資料夾為準。 */
    if (g_font_dir[0]) {
        if (!MultiByteToWideChar(CP_ACP, 0, g_font_dir, -1, dirw, MAX_PATH)) {
            warnf_("WARNING: [Font] FontDir 無法轉換成寬字元，已略過本地字型，使用 Face=%s",
                   g_face);
            return;
        }

        int dl = lstrlenW(dirw);

        while (dl > 0 && (dirw[dl - 1] == L'\\' || dirw[dl - 1] == L'/'))
            dirw[--dl] = 0;
    }

    if (dirw[0] == 0) {
        lstrcpyW(full, base);
    } else if (dirw[1] == L':' || (dirw[0] == L'\\' && dirw[1] == L'\\')) {
        lstrcpyW(full, dirw);
    } else {
        if (lstrlenW(base) + 1 + lstrlenW(dirw) >= MAX_PATH) {
            warnf_("WARNING: [Font] FontDir 路徑過長，已略過本地字型，使用 Face=%s", g_face);
            return;
        }

        lstrcpyW(full, base);
        lstrcatW(full, L"\\");
        lstrcatW(full, dirw);
    }

    if (g_font_file[0] &&
        !MultiByteToWideChar(CP_ACP, 0, g_font_file, -1, preferw, MAX_PATH)) {
        warnf_("WARNING: [Font] FontFile 無法轉換成寬字元，已略過本地字型，使用 Face=%s",
               g_face);
        return;
    }

    PFN_AFRE add = (PFN_AFRE)(void *)GetProcAddress(
        GetModuleHandleA("gdi32.dll"),
        "AddFontResourceExW"
    );

    if (!add) {
        warnf_("WARNING: 找不到 AddFontResourceExW，已略過本地字型，使用 Face=%s", g_face);
        return;
    }

    int ok = 0, fail = 0;
    int files = scan_font_dir(full, add, preferw, chosen, &ok, &fail);

    char dir_u[MAX_PATH * 4];

    if (!wide_to_utf8(full, dir_u, sizeof(dir_u)))
        lstrcpynA(dir_u, "<UTF-8 failed>", sizeof(dir_u));

    if (files <= 0) {
        logf_("Font: %s 內沒有字型檔（.ttf/.ttc/.otf），使用系統字型 Face=%s", dir_u, g_face);
        return;
    }

    logf_("Font: %s 找到 %d 個字型檔，成功 %d、失敗 %d", dir_u, files, ok, fail);

    if (ok == 0) {
        warnf_("WARNING: 找到 %d 個字型檔但全部載入失敗：%s；使用系統字型 Face=%s",
               files, dir_u, g_face);
        return;
    }

    if (chosen[0] == 0) {
        warnf_("WARNING: [Font] FontFile=%s 不在 %s 內或載入失敗；使用系統字型 Face=%s",
               g_font_file, dir_u, g_face);
        return;
    }

    char name_u[MAX_PATH * 4];

    if (!wide_to_utf8(chosen, name_u, sizeof(name_u)))
        lstrcpynA(name_u, "<UTF-8 failed>", sizeof(name_u));

    WCHAR path[MAX_PATH];

    if (lstrlenW(full) + 1 + lstrlenW(chosen) >= MAX_PATH) {
        warnf_("WARNING: 字型檔路徑過長：%s；使用系統字型 Face=%s", name_u, g_face);
        return;
    }

    lstrcpyW(path, full);
    lstrcatW(path, L"\\");
    lstrcatW(path, chosen);

    WCHAR family[LF_FACESIZE];
    char  face_ansi[LF_FACESIZE];

    if (!read_font_family_name(path, family, LF_FACESIZE)) {
        warnf_("WARNING: 無法讀取字型檔的家族名稱：%s；使用系統字型 Face=%s", name_u, g_face);
        return;
    }

    if (!family_to_ansi(family, face_ansi, LF_FACESIZE)) {
        warnf_("WARNING: 字型家族名稱無法轉成目前系統碼頁：%s；使用系統字型 Face=%s",
               name_u, g_face);
        return;
    }

    char face_u[LF_FACESIZE * 4];

    if (!ansi_to_utf8(face_ansi, face_u, sizeof(face_u)))
        lstrcpynA(face_u, "<ANSI-to-UTF-8 failed>", sizeof(face_u));

    logf_("Font: 採用本地字型 %s（家族名稱 %s）；ini Face=%s 僅作備援", name_u, face_u, g_face);

    lstrcpynA(g_face, face_ansi, sizeof(g_face));

    check_font_charset(path, name_u, add);
}

static void init(void) {

    read_ini();

    char face_utf8[LF_FACESIZE * 4];

    if (!ansi_to_utf8(
            g_face,
            face_utf8,
            sizeof(face_utf8)
        )) {

        lstrcpynA(
            face_utf8,
            "<ANSI-to-UTF-8 failed>",
            sizeof(face_utf8)
        );
    }

    logf_(
        "== ChihanaGBK %s (%s) init, exe base %p, encoding=%s, face=%s charset=%d weight=%d hscale=%d",

        CHIHANA_VER_STR,
        CHIHANA_BUILD_DATE,
        GetModuleHandleA(NULL),
        g_encoding_enabled ? "ON" : "OFF",
        face_utf8,
        g_charset,
        g_weight,
        g_hscale
    );

    report_real_version_status();
    load_private_fonts();

    HMODULE exe = GetModuleHandleA(NULL);

    /* 快取主 EXE 的映像範圍，供 WCTMB 呼叫位置 RVA 診斷使用。 */
    g_exe_base = (DWORD)(ULONG_PTR)exe;
    g_exe_size = 0;

    if (exe) {
        IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)exe;

        if (dos->e_magic == IMAGE_DOS_SIGNATURE) {

            IMAGE_NT_HEADERS *nt =
                (IMAGE_NT_HEADERS *)((BYTE *)exe + dos->e_lfanew);

            if (nt->Signature == IMAGE_NT_SIGNATURE)
                g_exe_size = nt->OptionalHeader.SizeOfImage;
        }
    }

    HMODULE gdi =
        GetModuleHandleA("gdi32.dll");

    HMODULE k32 =
        GetModuleHandleA("kernel32.dll");

    real_CFIA =
        (PFN_CFIA)(void *)GetProcAddress(
            gdi,
            "CreateFontIndirectA"
        );

    real_WCTMB =
        (PFN_WCTMB)(void *)GetProcAddress(
            k32,
            "WideCharToMultiByte"
        );

    real_LLA =
        (PFN_LLA)(void *)GetProcAddress(
            k32,
            "LoadLibraryA"
        );

    logf_(
        "exe IAT: CreateFontIndirectA=%d WideCharToMultiByte=%d LoadLibraryA=%d",

        real_CFIA
            ? patch_iat(
                exe,
                "GDI32.dll",
                "CreateFontIndirectA",
                My_CFIA
            )
            : 0,

        (g_encoding_enabled && real_WCTMB)
            ? patch_iat(
                exe,
                "KERNEL32.dll",
                "WideCharToMultiByte",
                My_WCTMB
            )
            : 0,

        real_LLA
            ? patch_iat(
                exe,
                "KERNEL32.dll",
                "LoadLibraryA",
                My_LLA
            )
            : 0
    );

    if (!g_encoding_enabled) {
        logf_(
            "EncodingEnabled=0: original text behavior; no encoding or text-trace hooks; font hooks remain enabled"
        );
    }

    /* ---------------- Debug 視窗標題追蹤 ---------------- */

    if (g_encoding_enabled && g_debug >= 2) {

        HMODULE u32 =
            GetModuleHandleA("user32.dll");

        real_CWEA =
            (PFN_CWEA)(void *)GetProcAddress(
                u32,
                "CreateWindowExA"
            );

        real_SWTA =
            (PFN_SWTA)(void *)GetProcAddress(
                u32,
                "SetWindowTextA"
            );

        logf_(
            "trace: CreateWindowExA=%d SetWindowTextA=%d",

            real_CWEA
                ? patch_iat(
                    exe,
                    "USER32.dll",
                    "CreateWindowExA",
                    My_CWEA
                )
                : 0,

            real_SWTA
                ? patch_iat(
                    exe,
                    "USER32.dll",
                    "SetWindowTextA",
                    My_SWTA
                )
                : 0
        );
    }

    /* ---------------- GBK 編碼模式 ---------------- */

    if (g_encoding_enabled) {

        KScan sc;

        int found = ks_scan(
            (const BYTE *)exe,
            (DWORD)exe,
            &sc
        );

        int ok = 0;
        int extra = 0;
        int br = 0;

        if (found) {

            g_realReader =
                (DWORD)exe + sc.reader;

            g_readerFls =
                FlsAlloc(reader_state_cleanup);

            if (g_readerFls != FLS_OUT_OF_INDEXES) {

                /* 保留五個自動 params 欄位。 */
                for (int i = 0; i < 5; i++) {

                    if (sc.site[i]) {

                        ok += patch_reader_site(
                            (DWORD)exe + sc.site[i]
                        );
                    }
                }

            } else {

                logf_(
                    "FLS allocation failed: ReaderWrap hook skipped; other patches remain enabled"
                );
            }

            /* 】 */
            static const BYTE e1[] = {
                0x81, 0x7A
            };

            static const BYTE r1[] = {
                0xA1, 0xBF
            };

            /* 【 */
            static const BYTE e2[] = {
                0x81, 0x79
            };

            static const BYTE r2[] = {
                0xA1, 0xBE
            };

            for (int i = 0; i < sc.n_close; i++) {

                br += patch_bytes(
                    (DWORD)exe + sc.br_close[i],
                    e1,
                    r1,
                    2
                );
            }

            for (int i = 0; i < sc.n_open; i++) {

                br += patch_bytes(
                    (DWORD)exe + sc.br_open[i],
                    e2,
                    r2,
                    2
                );
            }

            /* 全形空白 */
            static const BYTE e3[] = {
                0x81, 0x40
            };

            static const BYTE r3[] = {
                0xA1, 0xA1
            };

            /* 半形空白 + 全形空白 */
            static const BYTE e4[] = {
                0x20, 0x81, 0x40
            };

            static const BYTE r4[] = {
                0x20, 0xA1, 0xA1
            };

            for (int i = 0; i < sc.n_sp1; i++) {

                br += patch_bytes(
                    (DWORD)exe + sc.sp1[i],
                    e3,
                    r3,
                    2
                );
            }

            for (int i = 0; i < sc.n_sp2; i++) {

                br += patch_bytes(
                    (DWORD)exe + sc.sp2[i],
                    e4,
                    r4,
                    3
                );
            }

            logf_(
                "掃描成功: reader=%p (呼叫者 %d), 欄位 %d/5, ReaderWrap CP936 欄位 %d/5, FLS=%s, 】【 %d+%d, 全形空白 %d+%d",

                (void *)g_realReader,
                sc.reader_callers,
                sc.nsite,
                ok,

                g_readerFls != FLS_OUT_OF_INDEXES
                    ? "OK"
                    : "FAILED",

                sc.n_close,
                sc.n_open,
                sc.n_sp1,
                sc.n_sp2
            );

        } else {

            logf_(
                "掃描不到 params reader（可能不是此引擎版本）：略過標題/括號修補"
            );
        }

        /* ExtraSites */
        if (
            found &&
            g_readerFls != FLS_OUT_OF_INDEXES
        ) {

            char ini[MAX_PATH];
            char exep[MAX_PATH];

            GetModuleFileNameA(
                NULL,
                exep,
                MAX_PATH
            );

            char *s2 = strrchr(exep, '\\');

            if (s2)
                *s2 = 0;

            wsprintfA(
                ini,
                "%s\\ChihanaGBK.ini",
                exep
            );

            char list[256];

            GetPrivateProfileStringA(
                "Params",
                "ExtraSites",
                "",
                list,
                sizeof(list),
                ini
            );

            for (
                char *t = strtok(list, ", ");
                t;
                t = strtok(NULL, ", ")
            ) {

                extra += patch_reader_site(
                    (DWORD)strtoul(t, NULL, 0)
                );
            }
        }

        logf_(
            "params CP936 hook: 五個自動欄位=%d/5；ExtraSites=%d；標點(】【全形空白): %d 處",

            ok,
            extra,
            br
        );

    } else {

        logf_(
            "EncodingEnabled=0: skipped text conversion hook, params scan, ReaderWrap/ExtraSites and GBK byte patches; font hooks remain enabled"
        );
    }
}

/* ---------------- InitOnce ---------------- */

static INIT_ONCE g_initOnce =
    INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK initialize_once(
    PINIT_ONCE once,
    PVOID parameter,
    PVOID *context
) {
    (void)once;
    (void)parameter;
    (void)context;

    load_real_version();

    init();

    return TRUE;
}

static BOOL ensure_initialized(void) {
    BOOL ok = InitOnceExecuteOnce(
        &g_initOnce,
        initialize_once,
        NULL,
        NULL
    );

    if (ok)
        show_pending_error();

    return ok;
}

/* ---------------- DllMain ---------------- */

BOOL WINAPI DllMain(
    HINSTANCE h,
    DWORD reason,
    LPVOID reserved
) {
    (void)reserved;

    if (reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(h);

    return TRUE;
}
