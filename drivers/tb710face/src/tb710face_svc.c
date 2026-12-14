/*
 * tb710face_svc.c - Native ARM64 Windows Face Unlock Service & CLI for TB710FU
 *   - Media Foundation capture from TB710FU Front Camera (GC13A2 1280x720 NV12)
 *   - Inbox onnxruntime_arm64.dll (v1.17.1) running YuNet + SFace ONNX models
 *   - LSA Private Data password vault (L$TB710Face_<user>) + gallery.bin
 *   - Named Pipe IPC (\\.\pipe\TB710Face) for tb710face_cp.dll Credential Provider
 */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <ntsecapi.h>
#include <sddl.h>
#include <math.h>
#include <stdint.h>
#include "onnxruntime_c_api.h"

#define PIPE_NAME        L"\\\\.\\pipe\\TB710Face"
#define DATA_DIR         L"C:\\ProgramData\\TB710Face"
#define GALLERY_PATH     L"C:\\ProgramData\\TB710Face\\gallery.bin"
#define YUNET_PATH       L"C:\\ProgramData\\TB710Face\\models\\face_detection_yunet_2023mar.onnx"
#define SFACE_PATH       L"C:\\ProgramData\\TB710Face\\models\\face_recognition_sface_2021dec.onnx"
#define LOG_PATH         L"C:\\ProgramData\\TB710Face\\tb710face_svc.log"
#define SVC_NAME         L"TB710FaceSvc"

#define GALLERY_MAGIC    0x54424631U /* 'TBF1' */
#define MAX_GALLERY      32
#define EMB_DIM          128
#define YUNET_SZ         640
#define SFACE_SZ         112
#define MATCH_THRESH     0.38f

typedef struct _GALLERY_ENTRY {
    WCHAR user[64];
    WCHAR sid[96];
    float emb[EMB_DIM];
} GALLERY_ENTRY;

typedef struct _GALLERY_FILE {
    uint32_t      magic;
    uint32_t      count;
    GALLERY_ENTRY entries[MAX_GALLERY];
} GALLERY_FILE;

typedef struct _FACE_DET {
    float x1, y1, x2, y2;
    float score;
    float kps[10]; /* 5 * (x,y) in 640x640 coords */
} FACE_DET;

void * __cdecl memcpy(void *dst, const void *src, size_t n) {
    volatile unsigned char *d = (volatile unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    while (n--) *d++ = *s++;
    return dst;
}
void * __cdecl memset(void *dst, int c, size_t n) {
    volatile unsigned char *d = (volatile unsigned char *)dst;
    unsigned char v = (unsigned char)c;
    while (n--) *d++ = v;
    return dst;
}
static int wcs_contains(const WCHAR *hay, const WCHAR *needle) {
    if (!hay || !needle || !*needle) return 0;
    for (; *hay; hay++) {
        const WCHAR *h = hay, *n = needle;
        while (*h && *n && *h == *n) { h++; n++; }
        if (!*n) return 1;
    }
    return 0;
}

static void *zalloc(size_t n) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }
static void  zfree(void *p)   { if (p) HeapFree(GetProcessHeap(), 0, p); }

static void log_line(const char *msg) {
    DWORD wr = 0;
    HANDLE hStd = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hStd && hStd != INVALID_HANDLE_VALUE) {
        WriteFile(hStd, msg, (DWORD)lstrlenA(msg), &wr, NULL);
        WriteFile(hStd, "\r\n", 2, &wr, NULL);
    }
    CreateDirectoryW(DATA_DIR, NULL);
    HANDLE hf = CreateFileW(LOG_PATH, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf != INVALID_HANDLE_VALUE) {
        SYSTEMTIME st; GetLocalTime(&st);
        char ts[64];
        int n = wsprintfA(ts, "[%04u-%02u-%02u %02u:%02u:%02u] ",
                          st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        WriteFile(hf, ts, (DWORD)n, &wr, NULL);
        WriteFile(hf, msg, (DWORD)lstrlenA(msg), &wr, NULL);
        WriteFile(hf, "\r\n", 2, &wr, NULL);
        CloseHandle(hf);
    }
}

static int str_eq_ci_w(const WCHAR *a, const WCHAR *b) {
    return CompareStringOrdinal(a, -1, b, -1, TRUE) == CSTR_EQUAL;
}

/* ---- LSA Private Data (L$TB710Face_<user>) ---- */
static BOOL lsa_store_password(const WCHAR *user, const WCHAR *password) {
    LSA_OBJECT_ATTRIBUTES oa; ZeroMemory(&oa, sizeof(oa));
    LSA_HANDLE hp = NULL;
    if (LsaOpenPolicy(NULL, &oa, POLICY_CREATE_SECRET, &hp) != 0) return FALSE;
    WCHAR keyBuf[128];
    wsprintfW(keyBuf, L"L$TB710Face_%s", user);
    LSA_UNICODE_STRING key, val;
    key.Buffer = keyBuf;
    key.Length = (USHORT)(lstrlenW(keyBuf) * sizeof(WCHAR));
    key.MaximumLength = (USHORT)(key.Length + sizeof(WCHAR));
    val.Buffer = (PWSTR)password;
    val.Length = (USHORT)(lstrlenW(password) * sizeof(WCHAR));
    val.MaximumLength = (USHORT)(val.Length + sizeof(WCHAR));
    NTSTATUS st = LsaStorePrivateData(hp, &key, &val);
    LsaClose(hp);
    return st == 0;
}

static BOOL lookup_user_sid(const WCHAR *user, WCHAR *sidOut, DWORD sidCap) {
    BYTE sidBuf[256]; DWORD sidSz = sizeof(sidBuf);
    WCHAR dom[128]; DWORD domSz = 128; SID_NAME_USE use = 0;
    if (!LookupAccountNameW(NULL, user, (PSID)sidBuf, &sidSz, dom, &domSz, &use)) return FALSE;
    LPWSTR str = NULL;
    if (!ConvertSidToStringSidW((PSID)sidBuf, &str)) return FALSE;
    lstrcpynW(sidOut, str, (int)sidCap);
    LocalFree(str);
    return TRUE;
}

/* ---- Gallery persistence ---- */
static BOOL gallery_load(GALLERY_FILE *g) {
    ZeroMemory(g, sizeof(*g));
    g->magic = GALLERY_MAGIC;
    HANDLE hf = CreateFileW(GALLERY_PATH, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (hf == INVALID_HANDLE_VALUE) return FALSE;
    DWORD rd = 0;
    BOOL ok = ReadFile(hf, g, sizeof(*g), &rd, NULL);
    CloseHandle(hf);
    if (!ok || rd < 8 || g->magic != GALLERY_MAGIC || g->count > MAX_GALLERY) {
        ZeroMemory(g, sizeof(*g));
        g->magic = GALLERY_MAGIC;
        return FALSE;
    }
    return TRUE;
}

static BOOL gallery_save(const GALLERY_FILE *g) {
    CreateDirectoryW(DATA_DIR, NULL);
    HANDLE hf = CreateFileW(GALLERY_PATH, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) return FALSE;
    DWORD wr = 0;
    BOOL ok = WriteFile(hf, g, sizeof(*g), &wr, NULL) && wr == sizeof(*g);
    CloseHandle(hf);
    return ok;
}

/* ---- ONNX Runtime (YuNet + SFace) ---- */
typedef const OrtApiBase *(ORT_API_CALL *PFN_OrtGetApiBase)(void);
static const OrtApi *g_Ort = NULL;
static OrtEnv       *g_Env = NULL;
static OrtSession   *g_YuNet = NULL;
static OrtSession   *g_SFace = NULL;
static OrtMemoryInfo *g_MemInfo = NULL;

static BOOL ort_init(void) {
    if (g_YuNet && g_SFace) return TRUE;
    HMODULE hMod = LoadLibraryW(L"C:\\Windows\\System32\\onnxruntime_arm64.dll");
    if (!hMod) hMod = LoadLibraryW(L"onnxruntime.dll");
    if (!hMod) { log_line("ERR: LoadLibrary onnxruntime_arm64.dll failed"); return FALSE; }
    PFN_OrtGetApiBase pfn = (PFN_OrtGetApiBase)GetProcAddress(hMod, "OrtGetApiBase");
    if (!pfn) { log_line("ERR: OrtGetApiBase not found"); return FALSE; }
    g_Ort = pfn()->GetApi(ORT_API_VERSION);
    if (!g_Ort) { log_line("ERR: GetApi(17) failed"); return FALSE; }

    OrtStatus *st = g_Ort->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "tb710face", &g_Env);
    if (st) { g_Ort->ReleaseStatus(st); return FALSE; }
    OrtSessionOptions *opts = NULL;
    st = g_Ort->CreateSessionOptions(&opts);
    if (st) { g_Ort->ReleaseStatus(st); return FALSE; }
    g_Ort->SetIntraOpNumThreads(opts, 4);
    g_Ort->SetSessionGraphOptimizationLevel(opts, ORT_ENABLE_BASIC);

    st = g_Ort->CreateSession(g_Env, YUNET_PATH, opts, &g_YuNet);
    if (st) { log_line("ERR: CreateSession YuNet failed"); g_Ort->ReleaseStatus(st); g_Ort->ReleaseSessionOptions(opts); return FALSE; }
    st = g_Ort->CreateSession(g_Env, SFACE_PATH, opts, &g_SFace);
    if (st) { log_line("ERR: CreateSession SFace failed"); g_Ort->ReleaseStatus(st); g_Ort->ReleaseSessionOptions(opts); return FALSE; }
    g_Ort->ReleaseSessionOptions(opts);

    st = g_Ort->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &g_MemInfo);
    if (st) { g_Ort->ReleaseStatus(st); return FALSE; }
    log_line("ORT initialized: YuNet + SFace loaded");
    return TRUE;
}

static __inline uint8_t clamp_u8(int v) { return (v < 0) ? 0 : ((v > 255) ? 255 : (uint8_t)v); }

/* Convert 1280x720 NV12 -> BGR 640x640 (letterboxed with black bars top/bottom, scale=0.5, y_pad=140) */
static void nv12_to_bgr640(const uint8_t *nv12, int srcW, int srcH, uint8_t *bgr640) {
    ZeroMemory(bgr640, (size_t)YUNET_SZ * YUNET_SZ * 3U);
    const uint8_t *yPlane  = nv12;
    const uint8_t *uvPlane = nv12 + (size_t)srcW * srcH;
    int dstW = YUNET_SZ;
    int dstH = (srcH * dstW) / srcW; /* 360 for 1280x720 */
    int yPad = (YUNET_SZ - dstH) / 2; /* 140 */
    for (int dy = 0; dy < dstH; dy++) {
        int sy = (dy * srcH) / dstH;
        const uint8_t *yr  = yPlane + (size_t)sy * srcW;
        const uint8_t *uvr = uvPlane + (size_t)(sy >> 1) * srcW;
        uint8_t *out = bgr640 + (size_t)(dy + yPad) * YUNET_SZ * 3U;
        for (int dx = 0; dx < dstW; dx++) {
            int sx = (dx * srcW) / dstW;
            int Y = (int)yr[sx] - 16;
            int U = (int)uvr[sx & ~1] - 128;
            int V = (int)uvr[(sx & ~1) + 1] - 128;
            int C = 298 * Y + 128;
            out[dx * 3 + 0] = clamp_u8((C + 516 * U) >> 8);           /* B */
            out[dx * 3 + 1] = clamp_u8((C - 100 * U - 208 * V) >> 8); /* G */
            out[dx * 3 + 2] = clamp_u8((C + 409 * V) >> 8);           /* R */
        }
    }
}

static BOOL run_yunet(const uint8_t *bgr640, FACE_DET *bestOut) {
    static float *inBuf = NULL;
    if (!inBuf) inBuf = (float *)zalloc((size_t)3 * YUNET_SZ * YUNET_SZ * sizeof(float));
    if (!inBuf) return FALSE;

    const int HW = YUNET_SZ * YUNET_SZ;
    for (int i = 0; i < HW; i++) {
        inBuf[0 * HW + i] = (float)bgr640[i * 3 + 0]; /* B */
        inBuf[1 * HW + i] = (float)bgr640[i * 3 + 1]; /* G */
        inBuf[2 * HW + i] = (float)bgr640[i * 3 + 2]; /* R */
    }

    int64_t inShape[4] = { 1, 3, YUNET_SZ, YUNET_SZ };
    OrtValue *inTensor = NULL;
    OrtStatus *st = g_Ort->CreateTensorWithDataAsOrtValue(
        g_MemInfo, inBuf, (size_t)3 * HW * sizeof(float), inShape, 4,
        ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &inTensor);
    if (st) { g_Ort->ReleaseStatus(st); return FALSE; }

    const char *inNames[1] = { "input" };
    const char *outNames[12] = {
        "cls_8", "cls_16", "cls_32",
        "obj_8", "obj_16", "obj_32",
        "bbox_8", "bbox_16", "bbox_32",
        "kps_8", "kps_16", "kps_32"
    };
    OrtValue *outs[12]; ZeroMemory(outs, sizeof(outs));
    st = g_Ort->Run(g_YuNet, NULL, inNames, (const OrtValue *const *)&inTensor, 1, outNames, 12, outs);
    g_Ort->ReleaseValue(inTensor);
    if (st) { g_Ort->ReleaseStatus(st); return FALSE; }

    const int strides[3] = { 8, 16, 32 };
    FACE_DET best; ZeroMemory(&best, sizeof(best));
    best.score = 0.0f;

    for (int si = 0; si < 3; si++) {
        int stride = strides[si];
        int grid = YUNET_SZ / stride;
        float *cls = NULL, *obj = NULL, *bbox = NULL, *kps = NULL;
        g_Ort->GetTensorMutableData(outs[0 + si], (void **)&cls);
        g_Ort->GetTensorMutableData(outs[3 + si], (void **)&obj);
        g_Ort->GetTensorMutableData(outs[6 + si], (void **)&bbox);
        g_Ort->GetTensorMutableData(outs[9 + si], (void **)&kps);
        if (!cls || !obj || !bbox || !kps) continue;
        int idx = 0;
        for (int r = 0; r < grid; r++) {
            for (int c = 0; c < grid; c++, idx++) {
                float cs = cls[idx]; if (cs < 0.0f) cs = 0.0f; else if (cs > 1.0f) cs = 1.0f;
                float os = obj[idx]; if (os < 0.0f) os = 0.0f; else if (os > 1.0f) os = 1.0f;
                float sc = sqrtf(cs * os);
                if (sc > best.score) {
                    float cx = ((float)c + bbox[idx * 4 + 0]) * (float)stride;
                    float cy = ((float)r + bbox[idx * 4 + 1]) * (float)stride;
                    float bw = expf(bbox[idx * 4 + 2]) * (float)stride;
                    float bh = expf(bbox[idx * 4 + 3]) * (float)stride;
                    best.score = sc;
                    best.x1 = cx - bw * 0.5f; best.y1 = cy - bh * 0.5f;
                    best.x2 = cx + bw * 0.5f; best.y2 = cy + bh * 0.5f;
                    for (int k = 0; k < 5; k++) {
                        best.kps[k * 2 + 0] = ((float)c + kps[idx * 10 + k * 2 + 0]) * (float)stride;
                        best.kps[k * 2 + 1] = ((float)r + kps[idx * 10 + k * 2 + 1]) * (float)stride;
                    }
                }
            }
        }
    }
    for (int i = 0; i < 12; i++) if (outs[i]) g_Ort->ReleaseValue(outs[i]);

    *bestOut = best;
    return (best.score >= 0.60f && (best.x2 - best.x1) >= 40.0f);
}

/* 2D similarity transform (dst 112x112 -> src 640x640) via least squares on 5 landmarks */
static void align_face_112(const uint8_t *bgr640, const float *kps, float *outCHW) {
    static const float ref[5][2] = {
        { 38.2946f, 51.6963f }, { 73.5318f, 51.5014f }, { 56.0252f, 71.7366f },
        { 41.5493f, 92.3655f }, { 70.7299f, 92.2041f }
    };
    /* Solve src = [a -b tx; b a ty] * dst */
    float mx = 0, my = 0, sx = 0, sy = 0;
    for (int i = 0; i < 5; i++) {
        mx += ref[i][0]; my += ref[i][1];
        sx += kps[i * 2 + 0]; sy += kps[i * 2 + 1];
    }
    mx *= 0.2f; my *= 0.2f; sx *= 0.2f; sy *= 0.2f;
    float numA = 0, numB = 0, den = 0;
    for (int i = 0; i < 5; i++) {
        float dx = ref[i][0] - mx, dy = ref[i][1] - my;
        float ex = kps[i * 2 + 0] - sx, ey = kps[i * 2 + 1] - sy;
        numA += dx * ex + dy * ey;
        numB += dx * ey - dy * ex;
        den  += dx * dx + dy * dy;
    }
    float a = (den > 1e-6f) ? (numA / den) : 1.0f;
    float b = (den > 1e-6f) ? (numB / den) : 0.0f;
    float tx = sx - (a * mx - b * my);
    float ty = sy - (b * mx + a * my);

    const int HW = SFACE_SZ * SFACE_SZ;
    for (int y = 0; y < SFACE_SZ; y++) {
        for (int x = 0; x < SFACE_SZ; x++) {
            float fx = a * (float)x - b * (float)y + tx;
            float fy = b * (float)x + a * (float)y + ty;
            int ix = (int)floorf(fx), iy = (int)floorf(fy);
            float wx = fx - (float)ix, wy = fy - (float)iy;
            float cval[3] = { 0, 0, 0 };
            for (int dy = 0; dy <= 1; dy++) {
                int yy = iy + dy;
                if (yy < 0) yy = 0; else if (yy >= YUNET_SZ) yy = YUNET_SZ - 1;
                float wvy = dy ? wy : (1.0f - wy);
                for (int dx = 0; dx <= 1; dx++) {
                    int xx = ix + dx;
                    if (xx < 0) xx = 0; else if (xx >= YUNET_SZ) xx = YUNET_SZ - 1;
                    float w = wvy * (dx ? wx : (1.0f - wx));
                    const uint8_t *p = bgr640 + ((size_t)yy * YUNET_SZ + xx) * 3U;
                    cval[0] += w * (float)p[0];
                    cval[1] += w * (float)p[1];
                    cval[2] += w * (float)p[2];
                }
            }
            int oi = y * SFACE_SZ + x;
            outCHW[0 * HW + oi] = cval[0];
            outCHW[1 * HW + oi] = cval[1];
            outCHW[2 * HW + oi] = cval[2];
        }
    }
}

static BOOL run_sface(const uint8_t *bgr640, const FACE_DET *det, float *embOut) {
    static float inBuf[3 * SFACE_SZ * SFACE_SZ];
    align_face_112(bgr640, det->kps, inBuf);

    int64_t inShape[4] = { 1, 3, SFACE_SZ, SFACE_SZ };
    OrtValue *inTensor = NULL;
    OrtStatus *st = g_Ort->CreateTensorWithDataAsOrtValue(
        g_MemInfo, inBuf, sizeof(inBuf), inShape, 4,
        ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &inTensor);
    if (st) { g_Ort->ReleaseStatus(st); return FALSE; }

    const char *inNames[1]  = { "data" };
    const char *outNames[1] = { "fc1" };
    OrtValue *outTensor = NULL;
    st = g_Ort->Run(g_SFace, NULL, inNames, (const OrtValue *const *)&inTensor, 1, outNames, 1, &outTensor);
    g_Ort->ReleaseValue(inTensor);
    if (st) { g_Ort->ReleaseStatus(st); return FALSE; }

    float *raw = NULL;
    g_Ort->GetTensorMutableData(outTensor, (void **)&raw);
    float norm = 0.0f;
    for (int i = 0; i < EMB_DIM; i++) { embOut[i] = raw[i]; norm += raw[i] * raw[i]; }
    g_Ort->ReleaseValue(outTensor);
    norm = sqrtf(norm);
    if (norm < 1e-6f) return FALSE;
    for (int i = 0; i < EMB_DIM; i++) embOut[i] /= norm;
    return TRUE;
}

static float cosine_sim(const float *a, const float *b) {
    float d = 0.0f;
    for (int i = 0; i < EMB_DIM; i++) d += a[i] * b[i];
    return d;
}

/* ---- Media Foundation Front Camera Capture ---- */
static BOOL open_front_reader(IMFSourceReader **ppReader) {
    *ppReader = NULL;
    IMFAttributes *attr = NULL;
    if (FAILED(MFCreateAttributes(&attr, 1))) return FALSE;
    IMFAttributes_SetGUID(attr, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFActivate **devs = NULL; UINT32 cnt = 0;
    HRESULT hr = MFEnumDeviceSources(attr, &devs, &cnt);
    IMFAttributes_Release(attr);
    if (FAILED(hr) || cnt == 0) return FALSE;

    UINT32 pick = 0;
    for (UINT32 i = 0; i < cnt; i++) {
        WCHAR *name = NULL; UINT32 nlen = 0;
        if (SUCCEEDED(IMFActivate_GetAllocatedString(devs[i], &MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &nlen))) {
            if (wcs_contains(name, L"Front") || wcs_contains(name, L"GC13A2")) { pick = i; CoTaskMemFree(name); break; }
            CoTaskMemFree(name);
        }
    }
    IMFMediaSource *src = NULL;
    hr = IMFActivate_ActivateObject(devs[pick], &IID_IMFMediaSource, (void **)&src);
    for (UINT32 i = 0; i < cnt; i++) IMFActivate_Release(devs[i]);
    CoTaskMemFree(devs);
    if (FAILED(hr) || !src) return FALSE;

    hr = MFCreateSourceReaderFromMediaSource(src, NULL, ppReader);
    IMFMediaSource_Release(src);
    if (FAILED(hr) || !*ppReader) return FALSE;

    IMFMediaType *mt = NULL;
    if (SUCCEEDED(MFCreateMediaType(&mt))) {
        IMFMediaType_SetGUID(mt, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
        IMFMediaType_SetGUID(mt, &MF_MT_SUBTYPE, &MFVideoFormat_NV12);
        IMFSourceReader_SetCurrentMediaType(*ppReader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, mt);
        IMFMediaType_Release(mt);
    }
    return TRUE;
}

static BOOL capture_and_extract(int maxFrames, FACE_DET *detOut, float *embOut, int *framesReadOut) {
    if (!ort_init()) return FALSE;
    IMFSourceReader *rd = NULL;
    if (!open_front_reader(&rd)) { log_line("ERR: open_front_reader failed"); return FALSE; }

    uint8_t *bgr640 = (uint8_t *)zalloc((size_t)YUNET_SZ * YUNET_SZ * 3U);
    BOOL found = FALSE;
    int frames = 0;
    for (int f = 0; f < maxFrames && !found; f++) {
        DWORD idx = 0, flags = 0; LONGLONG ts = 0; IMFSample *samp = NULL;
        HRESULT hr = IMFSourceReader_ReadSample(rd, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &idx, &flags, &ts, &samp);
        if (FAILED(hr)) break;
        if (!samp) continue;
        IMFMediaBuffer *buf = NULL;
        if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(samp, &buf))) {
            BYTE *ptr = NULL; DWORD maxLen = 0, curLen = 0;
            if (SUCCEEDED(IMFMediaBuffer_Lock(buf, &ptr, &maxLen, &curLen)) && curLen >= 1280U * 720U * 3U / 2U) {
                frames++;
                nv12_to_bgr640(ptr, 1280, 720, bgr640);
                IMFMediaBuffer_Unlock(buf);
                if (f >= 2 && run_yunet(bgr640, detOut)) {
                    if (run_sface(bgr640, detOut, embOut)) found = TRUE;
                }
            } else {
                IMFMediaBuffer_Unlock(buf);
            }
            IMFMediaBuffer_Release(buf);
        }
        IMFSample_Release(samp);
    }
    zfree(bgr640);
    IMFSourceReader_Release(rd);
    if (framesReadOut) *framesReadOut = frames;
    return found;
}

/* ---- Named Pipe Request Handler ---- */
static void handle_pipe_request(const char *req, char *resp, int respCap) {
    GALLERY_FILE *g = (GALLERY_FILE *)zalloc(sizeof(GALLERY_FILE));
    if (!g) { lstrcpynA(resp, "FAIL OOM", respCap); return; }
    gallery_load(g);
    if (lstrcmpA(req, "PING") == 0) {
        wsprintfA(resp, "OK PONG enrolled=%u", g->count);
        zfree(g);
        return;
    }
    if (req[0] == 'A' && req[1] == 'U' && req[2] == 'T' && req[3] == 'H' && req[4] == ' ') {
        WCHAR targetSid[96]; ZeroMemory(targetSid, sizeof(targetSid));
        MultiByteToWideChar(CP_UTF8, 0, req + 5, -1, targetSid, 95);
        if (g->count == 0) { lstrcpynA(resp, "FAIL NO_ENROLLED_FACES", respCap); zfree(g); return; }

        FACE_DET det; float emb[EMB_DIM]; int fcnt = 0;
        if (!capture_and_extract(18, &det, emb, &fcnt)) {
            wsprintfA(resp, "FAIL NO_FACE frames=%d", fcnt);
            zfree(g);
            return;
        }
        float bestSim = -1.0f; int bestIdx = -1;
        for (uint32_t i = 0; i < g->count; i++) {
            if (targetSid[0] && !str_eq_ci_w(g->entries[i].sid, targetSid)) continue;
            float sim = cosine_sim(emb, g->entries[i].emb);
            if (sim > bestSim) { bestSim = sim; bestIdx = (int)i; }
        }
        if (bestIdx >= 0 && bestSim >= MATCH_THRESH) {
            char u8[128]; ZeroMemory(u8, sizeof(u8));
            WideCharToMultiByte(CP_UTF8, 0, g->entries[bestIdx].user, -1, u8, 127, NULL, NULL);
            wsprintfA(resp, "OK %s %d", u8, (int)(bestSim * 1000.0f));
        } else {
            wsprintfA(resp, "FAIL NO_MATCH score=%d", (int)(bestSim * 1000.0f));
        }
        zfree(g);
        return;
    }
    zfree(g);
    lstrcpynA(resp, "FAIL UNKNOWN_CMD", respCap);
}

static volatile LONG g_StopSvc = 0;
static SERVICE_STATUS_HANDLE g_SvcHandle = NULL;

static void run_pipe_server(void) {
    char msg[128];
    log_line("SVC: run_pipe_server enter");
    HRESULT hrCo = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    wsprintfA(msg, "SVC: CoInitializeEx hr=0x%08X", (unsigned)hrCo);
    log_line(msg);
    HRESULT hrMf = MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
    wsprintfA(msg, "SVC: MFStartup hr=0x%08X", (unsigned)hrMf);
    log_line(msg);
    ort_init();
    log_line("SVC: ort_init done");

    /* DACL: SYSTEM + Administrators full access */
    PSECURITY_DESCRIPTOR pSd = NULL;
    ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"D:(A;;GA;;;SY)(A;;GA;;;BA)", SDDL_REVISION_1, &pSd, NULL);
    SECURITY_ATTRIBUTES sa = { sizeof(sa), pSd, FALSE };

    log_line("Pipe server listening on \\\\.\\pipe\\TB710Face");
    while (!g_StopSvc) {
        HANDLE hPipe = CreateNamedPipeW(
            PIPE_NAME, PIPE_ACCESS_DUPLEX,
            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
            4, 1024, 1024, 5000, pSd ? &sa : NULL);
        if (hPipe == INVALID_HANDLE_VALUE) { Sleep(500); continue; }
        BOOL connected = ConnectNamedPipe(hPipe, NULL) ? TRUE : (GetLastError() == ERROR_PIPE_CONNECTED);
        if (connected && !g_StopSvc) {
            char req[256], resp[256];
            ZeroMemory(req, sizeof(req)); ZeroMemory(resp, sizeof(resp));
            DWORD rd = 0, wr = 0;
            if (ReadFile(hPipe, req, sizeof(req) - 1, &rd, NULL) && rd > 0) {
                while (rd > 0 && (req[rd - 1] == '\r' || req[rd - 1] == '\n')) req[--rd] = 0;
                handle_pipe_request(req, resp, sizeof(resp));
                WriteFile(hPipe, resp, (DWORD)lstrlenA(resp), &wr, NULL);
                FlushFileBuffers(hPipe);
            }
        }
        DisconnectNamedPipe(hPipe);
        CloseHandle(hPipe);
    }
    if (pSd) LocalFree(pSd);
    MFShutdown();
    CoUninitialize();
}

static void WINAPI svc_ctrl_handler(DWORD ctrl) {
    if (ctrl == SERVICE_CONTROL_STOP || ctrl == SERVICE_CONTROL_SHUTDOWN) {
        InterlockedExchange(&g_StopSvc, 1);
        HANDLE hp = CreateFileW(PIPE_NAME, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (hp != INVALID_HANDLE_VALUE) CloseHandle(hp);
        if (g_SvcHandle) {
            SERVICE_STATUS ss = { SERVICE_WIN32_OWN_PROCESS, SERVICE_STOPPED, 0, 0, 0, 0, 0 };
            SetServiceStatus(g_SvcHandle, &ss);
        }
    }
}

static void WINAPI svc_main(DWORD argc, LPWSTR *argv) {
    (void)argc; (void)argv;
    log_line("SVC: svc_main enter");
    g_SvcHandle = RegisterServiceCtrlHandlerW(SVC_NAME, svc_ctrl_handler);
    if (!g_SvcHandle) { log_line("SVC: RegisterServiceCtrlHandlerW failed"); return; }
    SERVICE_STATUS ss = { SERVICE_WIN32_OWN_PROCESS, SERVICE_RUNNING, SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN, 0, 0, 0, 0 };
    SetServiceStatus(g_SvcHandle, &ss);
    run_pipe_server();
    ss.dwCurrentState = SERVICE_STOPPED;
    SetServiceStatus(g_SvcHandle, &ss);
}

static int parse_args_and_run(void) {
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 1;

    if (argc >= 2 && str_eq_ci_w(argv[1], L"--service")) {
        SERVICE_TABLE_ENTRYW tbl[2] = { { (LPWSTR)SVC_NAME, svc_main }, { NULL, NULL } };
        StartServiceCtrlDispatcherW(tbl);
        LocalFree(argv);
        return 0;
    }
    if (argc >= 2 && str_eq_ci_w(argv[1], L"--daemon")) {
        run_pipe_server();
        LocalFree(argv);
        return 0;
    }

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
    int rc = 0;

    if (argc >= 2 && str_eq_ci_w(argv[1], L"--test-cam")) {
        FACE_DET det; float emb[EMB_DIM]; int frames = 0;
        DWORD t0 = GetTickCount();
        BOOL ok = capture_and_extract(8, &det, emb, &frames);
        DWORD dt = GetTickCount() - t0;
        char msg[256];
        wsprintfA(msg, "TEST_CAM: frames=%d face_found=%d det_score_milli=%d time_ms=%u",
                  frames, ok ? 1 : 0, (int)(det.score * 1000.0f), dt);
        log_line(msg);
        rc = (frames > 0) ? 0 : 2;
    } else if (argc >= 4 && str_eq_ci_w(argv[1], L"--set-cred")) {
        BOOL ok = lsa_store_password(argv[2], argv[3]);
        log_line(ok ? "SET_CRED: OK" : "SET_CRED: FAIL");
        rc = ok ? 0 : 3;
    } else if (argc >= 4 && str_eq_ci_w(argv[1], L"--enroll")) {
        WCHAR sid[96]; ZeroMemory(sid, sizeof(sid));
        if (!lookup_user_sid(argv[2], sid, 96)) { log_line("ENROLL: lookup_user_sid failed"); rc = 4; }
        else {
            FACE_DET det; float emb[EMB_DIM]; int frames = 0;
            if (!capture_and_extract(30, &det, emb, &frames)) {
                char msg[128]; wsprintfA(msg, "ENROLL: NO_FACE frames=%d", frames); log_line(msg); rc = 5;
            } else {
                GALLERY_FILE *g = (GALLERY_FILE *)zalloc(sizeof(GALLERY_FILE));
                uint32_t gcnt = 0;
                if (g) {
                    gallery_load(g);
                    if (g->count < MAX_GALLERY) {
                        GALLERY_ENTRY *e = &g->entries[g->count++];
                        lstrcpynW(e->user, argv[2], 64);
                        lstrcpynW(e->sid, sid, 96);
                        CopyMemory(e->emb, emb, sizeof(emb));
                        gallery_save(g);
                    }
                    gcnt = g->count;
                    zfree(g);
                }
                BOOL crOk = lsa_store_password(argv[2], argv[3]);
                char msg[160];
                wsprintfA(msg, "ENROLL: OK det_score_milli=%d gallery_count=%u cred_ok=%d",
                          (int)(det.score * 1000.0f), gcnt, crOk ? 1 : 0);
                log_line(msg);
            }
        }
    } else if (argc >= 2 && str_eq_ci_w(argv[1], L"--ping")) {
        char resp[256]; ZeroMemory(resp, sizeof(resp)); DWORD rd = 0;
        if (CallNamedPipeW(PIPE_NAME, "PING", 4, resp, sizeof(resp) - 1, &rd, 3000)) {
            log_line(resp);
        } else {
            log_line("PING: FAIL"); rc = 6;
        }
    } else {
        log_line("Usage: tb710face_svc.exe [--service|--daemon|--test-cam|--ping|--set-cred <user> <pwd>|--enroll <user> <pwd>]");
    }

    MFShutdown();
    CoUninitialize();
    LocalFree(argv);
    return rc;
}

void mainCRTStartup(void) {
    ExitProcess((UINT)parse_args_and_run());
}
