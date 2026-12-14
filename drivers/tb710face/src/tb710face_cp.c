/*
 * tb710face_cp.c - Native ARM64 Windows Credential Provider COM DLL for TB710FU Face Unlock
 *   - CLSID: {E071A7CF-5D7F-4063-9A10-AE39AEC64EE8}
 *   - Talks to LocalSystem service via \\.\pipe\TB710Face (AUTH <sid> -> OK <user>)
 *   - Retrieves password from LSA Private Data (L$TB710Face_<user>) & packs KERB_INTERACTIVE_UNLOCK_LOGON
 */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <credentialprovider.h>
#include <ntsecapi.h>
#include <sddl.h>
#include <lmcons.h>
#include <shlwapi.h>
#include <stdint.h>

#define PIPE_NAME L"\\\\.\\pipe\\TB710Face"

/* {E071A7CF-5D7F-4063-9A10-AE39AEC64EE8} */
DEFINE_GUID(CLSID_TB710FaceProvider,
    0xE071A7CF, 0x5D7F, 0x4063, 0x9A, 0x10, 0xAE, 0x39, 0xAE, 0xC6, 0x4E, 0xE8);

static HINSTANCE g_hInst = NULL;
static LONG      g_cDllRef = 0;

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
int __cdecl memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *p = (const unsigned char *)a;
    const unsigned char *q = (const unsigned char *)b;
    while (n--) {
        if (*p != *q) return (int)*p - (int)*q;
        p++; q++;
    }
    return 0;
}

static void *zalloc(size_t n) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }
static void  zfree(void *p)   { if (p) HeapFree(GetProcessHeap(), 0, p); }

static HRESULT dup_cotask_str(const WCHAR *s, PWSTR *ppOut) {
    if (!ppOut) return E_INVALIDARG;
    size_t len = s ? (size_t)lstrlenW(s) : 0;
    PWSTR p = (PWSTR)CoTaskMemAlloc((len + 1) * sizeof(WCHAR));
    if (!p) return E_OUTOFMEMORY;
    if (len) CopyMemory(p, s, len * sizeof(WCHAR));
    p[len] = 0;
    *ppOut = p;
    return S_OK;
}

/* ---- LSA Password Retrieval & Kerberos Serialization ---- */
static BOOL lsa_get_password(const WCHAR *user, WCHAR *outPwd, DWORD cap) {
    LSA_OBJECT_ATTRIBUTES oa; ZeroMemory(&oa, sizeof(oa));
    LSA_HANDLE hp = NULL;
    if (LsaOpenPolicy(NULL, &oa, POLICY_GET_PRIVATE_INFORMATION, &hp) != 0) return FALSE;
    WCHAR keyBuf[128]; wsprintfW(keyBuf, L"L$TB710Face_%s", user);
    LSA_UNICODE_STRING key;
    key.Buffer = keyBuf;
    key.Length = (USHORT)(lstrlenW(keyBuf) * sizeof(WCHAR));
    key.MaximumLength = (USHORT)(key.Length + sizeof(WCHAR));
    PLSA_UNICODE_STRING pData = NULL;
    NTSTATUS st = LsaRetrievePrivateData(hp, &key, &pData);
    BOOL ok = FALSE;
    if (st == 0 && pData && pData->Buffer && pData->Length > 0) {
        DWORD nch = pData->Length / sizeof(WCHAR);
        if (nch >= cap) nch = cap - 1;
        CopyMemory(outPwd, pData->Buffer, nch * sizeof(WCHAR));
        outPwd[nch] = 0;
        ok = TRUE;
    }
    if (pData) {
        if (pData->Buffer) SecureZeroMemory(pData->Buffer, pData->Length);
        LsaFreeMemory(pData);
    }
    LsaClose(hp);
    return ok;
}

static HRESULT get_negotiate_pkg(ULONG *pkgOut) {
    HANDLE hLsa = NULL;
    if (LsaConnectUntrusted(&hLsa) != 0) return E_FAIL;
    LSA_STRING name = { 9, 10, (PCHAR)"Negotiate" };
    NTSTATUS st = LsaLookupAuthenticationPackage(hLsa, &name, pkgOut);
    LsaDeregisterLogonProcess(hLsa);
    return (st == 0) ? S_OK : E_FAIL;
}

static HRESULT pack_kerb_logon(const WCHAR *domain, const WCHAR *user, const WCHAR *pwd,
                               CREDENTIAL_PROVIDER_USAGE_SCENARIO cpus, BYTE **ppBuf, DWORD *pCb) {
    USHORT dLen = (USHORT)(lstrlenW(domain) * sizeof(WCHAR));
    USHORT uLen = (USHORT)(lstrlenW(user)   * sizeof(WCHAR));
    USHORT pLen = (USHORT)(lstrlenW(pwd)    * sizeof(WCHAR));
    DWORD cb = (DWORD)(sizeof(KERB_INTERACTIVE_UNLOCK_LOGON) + dLen + uLen + pLen);
    KERB_INTERACTIVE_UNLOCK_LOGON *p = (KERB_INTERACTIVE_UNLOCK_LOGON *)CoTaskMemAlloc(cb);
    if (!p) return E_OUTOFMEMORY;
    ZeroMemory(p, cb);
    p->Logon.MessageType = (cpus == CPUS_UNLOCK_WORKSTATION) ? KerbWorkstationUnlockLogon : KerbInteractiveLogon;
    BYTE *base = (BYTE *)p;
    BYTE *cur  = base + sizeof(*p);

    p->Logon.LogonDomainName.Length = p->Logon.LogonDomainName.MaximumLength = dLen;
    if (dLen) { CopyMemory(cur, domain, dLen); p->Logon.LogonDomainName.Buffer = (PWSTR)(cur - base); cur += dLen; }
    p->Logon.UserName.Length = p->Logon.UserName.MaximumLength = uLen;
    if (uLen) { CopyMemory(cur, user, uLen); p->Logon.UserName.Buffer = (PWSTR)(cur - base); cur += uLen; }
    p->Logon.Password.Length = p->Logon.Password.MaximumLength = pLen;
    if (pLen) { CopyMemory(cur, pwd, pLen); p->Logon.Password.Buffer = (PWSTR)(cur - base); cur += pLen; }

    *ppBuf = base;
    *pCb = cb;
    return S_OK;
}

/* ---- Credential Object (ICredentialProviderCredential2) ---- */
enum { FID_LABEL = 0, FID_STATUS = 1, FID_SUBMIT = 2, FID_COUNT = 3 };

typedef struct _TB_CRED {
    ICredentialProviderCredential2 iface;
    LONG                           cRef;
    CREDENTIAL_PROVIDER_USAGE_SCENARIO cpus;
    WCHAR                          sid[96];
    WCHAR                          user[64];
    WCHAR                          domain[64];
    WCHAR                          statusText[128];
    ICredentialProviderCredentialEvents *pEvents;
    ICredentialProviderEvents     *pProvEvents;
    UINT_PTR                       adviseCtx;
    volatile LONG                  authOk;
    volatile LONG                  scanning;
} TB_CRED;

static DWORD WINAPI AuthWorkerThread(PVOID ctx) {
    TB_CRED *c = (TB_CRED *)ctx;
    char req[160], resp[256];
    ZeroMemory(req, sizeof(req)); ZeroMemory(resp, sizeof(resp));
    char sidUtf8[112]; ZeroMemory(sidUtf8, sizeof(sidUtf8));
    WideCharToMultiByte(CP_UTF8, 0, c->sid, -1, sidUtf8, 111, NULL, NULL);
    wsprintfA(req, "AUTH %s", sidUtf8);

    DWORD rd = 0;
    if (CallNamedPipeW(PIPE_NAME, req, (DWORD)lstrlenA(req), resp, sizeof(resp) - 1, &rd, 8000) && rd >= 3) {
        if (resp[0] == 'O' && resp[1] == 'K' && resp[2] == ' ') {
            InterlockedExchange(&c->authOk, 1);
            lstrcpynW(c->statusText, L"Face matched - unlocking...", 128);
            if (c->pEvents) ICredentialProviderCredentialEvents_SetFieldString(c->pEvents, (ICredentialProviderCredential *)c, FID_STATUS, c->statusText);
            if (c->pProvEvents) ICredentialProviderEvents_CredentialsChanged(c->pProvEvents, c->adviseCtx);
        } else {
            lstrcpynW(c->statusText, L"Face not recognized - click Submit to retry", 128);
            if (c->pEvents) ICredentialProviderCredentialEvents_SetFieldString(c->pEvents, (ICredentialProviderCredential *)c, FID_STATUS, c->statusText);
        }
    } else {
        lstrcpynW(c->statusText, L"Face service unavailable - use Password", 128);
        if (c->pEvents) ICredentialProviderCredentialEvents_SetFieldString(c->pEvents, (ICredentialProviderCredential *)c, FID_STATUS, c->statusText);
    }
    InterlockedExchange(&c->scanning, 0);
    ICredentialProviderCredential2_Release(&c->iface);
    return 0;
}

static HRESULT STDMETHODCALLTYPE Cred_QueryInterface(ICredentialProviderCredential2 *This, REFIID riid, void **ppv) {
    if (!ppv) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ICredentialProviderCredential) ||
        IsEqualIID(riid, &IID_ICredentialProviderCredential2)) {
        *ppv = This;
        ICredentialProviderCredential2_AddRef(This);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE Cred_AddRef(ICredentialProviderCredential2 *This) {
    return (ULONG)InterlockedIncrement(&((TB_CRED *)This)->cRef);
}
static ULONG STDMETHODCALLTYPE Cred_Release(ICredentialProviderCredential2 *This) {
    TB_CRED *c = (TB_CRED *)This;
    LONG r = InterlockedDecrement(&c->cRef);
    if (r == 0) {
        if (c->pEvents) ICredentialProviderCredentialEvents_Release(c->pEvents);
        if (c->pProvEvents) ICredentialProviderEvents_Release(c->pProvEvents);
        zfree(c);
        InterlockedDecrement(&g_cDllRef);
    }
    return (ULONG)r;
}
static HRESULT STDMETHODCALLTYPE Cred_Advise(ICredentialProviderCredential2 *This, ICredentialProviderCredentialEvents *pcpce) {
    TB_CRED *c = (TB_CRED *)This;
    if (c->pEvents) { ICredentialProviderCredentialEvents_Release(c->pEvents); c->pEvents = NULL; }
    if (pcpce) { c->pEvents = pcpce; ICredentialProviderCredentialEvents_AddRef(pcpce); }
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE Cred_UnAdvise(ICredentialProviderCredential2 *This) {
    TB_CRED *c = (TB_CRED *)This;
    if (c->pEvents) { ICredentialProviderCredentialEvents_Release(c->pEvents); c->pEvents = NULL; }
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE Cred_SetSelected(ICredentialProviderCredential2 *This, BOOL *pbAutoLogon) {
    TB_CRED *c = (TB_CRED *)This;
    if (pbAutoLogon) *pbAutoLogon = (c->authOk != 0);
    if (!c->authOk && InterlockedCompareExchange(&c->scanning, 1, 0) == 0) {
        lstrcpynW(c->statusText, L"Scanning face...", 128);
        ICredentialProviderCredential2_AddRef(This);
        HANDLE h = CreateThread(NULL, 0, AuthWorkerThread, c, 0, NULL);
        if (h) CloseHandle(h);
        else { InterlockedExchange(&c->scanning, 0); ICredentialProviderCredential2_Release(This); }
    }
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE Cred_SetDeselected(ICredentialProviderCredential2 *This) {
    (void)This; return S_OK;
}
static HRESULT STDMETHODCALLTYPE Cred_GetFieldState(ICredentialProviderCredential2 *This, DWORD dwFieldID,
    CREDENTIAL_PROVIDER_FIELD_STATE *pcpfs, CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE *pcpfis) {
    (void)This;
    if (dwFieldID >= FID_COUNT) return E_INVALIDARG;
    *pcpfs  = (dwFieldID == FID_LABEL) ? CPFS_DISPLAY_IN_BOTH : CPFS_DISPLAY_IN_SELECTED_TILE;
    *pcpfis = CPFIS_NONE;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE Cred_GetStringValue(ICredentialProviderCredential2 *This, DWORD dwFieldID, PWSTR *ppsz) {
    TB_CRED *c = (TB_CRED *)This;
    if (dwFieldID == FID_LABEL)  return dup_cotask_str(L"TB710FU Face Unlock", ppsz);
    if (dwFieldID == FID_STATUS) return dup_cotask_str(c->statusText, ppsz);
    return E_INVALIDARG;
}
static HRESULT STDMETHODCALLTYPE Cred_GetBitmapValue(ICredentialProviderCredential2 *This, DWORD dwFieldID, HBITMAP *phbmp) { (void)This;(void)dwFieldID;(void)phbmp; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Cred_GetCheckboxValue(ICredentialProviderCredential2 *This, DWORD dwFieldID, BOOL *pb, PWSTR *pl) { (void)This;(void)dwFieldID;(void)pb;(void)pl; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Cred_GetSubmitButtonValue(ICredentialProviderCredential2 *This, DWORD dwFieldID, DWORD *pdwAdj) {
    (void)This;
    if (dwFieldID == FID_SUBMIT && pdwAdj) { *pdwAdj = FID_STATUS; return S_OK; }
    return E_INVALIDARG;
}
static HRESULT STDMETHODCALLTYPE Cred_GetComboBoxValueCount(ICredentialProviderCredential2 *This, DWORD a, DWORD *b, DWORD *c) { (void)This;(void)a;(void)b;(void)c; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Cred_GetComboBoxValueAt(ICredentialProviderCredential2 *This, DWORD a, DWORD b, PWSTR *c) { (void)This;(void)a;(void)b;(void)c; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Cred_SetStringValue(ICredentialProviderCredential2 *This, DWORD a, PCWSTR b) { (void)This;(void)a;(void)b; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Cred_SetCheckboxValue(ICredentialProviderCredential2 *This, DWORD a, BOOL b) { (void)This;(void)a;(void)b; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Cred_SetComboBoxSelectedValue(ICredentialProviderCredential2 *This, DWORD a, DWORD b) { (void)This;(void)a;(void)b; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Cred_CommandLinkClicked(ICredentialProviderCredential2 *This, DWORD a) { (void)This;(void)a; return S_OK; }
static HRESULT STDMETHODCALLTYPE Cred_GetSerialization(ICredentialProviderCredential2 *This,
    CREDENTIAL_PROVIDER_GET_SERIALIZATION_RESPONSE *pcpgsr,
    CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION *pcpcs,
    PWSTR *ppwszOptionalStatusText, CREDENTIAL_PROVIDER_STATUS_ICON *pcpsiOptionalStatusIcon) {
    TB_CRED *c = (TB_CRED *)This;
    ZeroMemory(pcpcs, sizeof(*pcpcs));
    *pcpgsr = CPGSR_NO_CREDENTIAL_NOT_FINISHED;
    if (ppwszOptionalStatusText) *ppwszOptionalStatusText = NULL;
    if (pcpsiOptionalStatusIcon) *pcpsiOptionalStatusIcon = CPSI_NONE;

    if (!InterlockedCompareExchange(&c->authOk, 0, 1)) {
        if (InterlockedCompareExchange(&c->scanning, 1, 0) == 0) {
            ICredentialProviderCredential2_AddRef(This);
            HANDLE h = CreateThread(NULL, 0, AuthWorkerThread, c, 0, NULL);
            if (h) CloseHandle(h); else { InterlockedExchange(&c->scanning, 0); ICredentialProviderCredential2_Release(This); }
        }
        return S_OK;
    }

    WCHAR pwd[128]; ZeroMemory(pwd, sizeof(pwd));
    if (!lsa_get_password(c->user, pwd, 128)) {
        if (ppwszOptionalStatusText) dup_cotask_str(L"No stored password in LSA vault", ppwszOptionalStatusText);
        if (pcpsiOptionalStatusIcon) *pcpsiOptionalStatusIcon = CPSI_ERROR;
        return S_OK;
    }
    ULONG pkg = 0; BYTE *rgb = NULL; DWORD cb = 0;
    HRESULT hr = get_negotiate_pkg(&pkg);
    if (SUCCEEDED(hr)) hr = pack_kerb_logon(c->domain, c->user, pwd, c->cpus, &rgb, &cb);
    SecureZeroMemory(pwd, sizeof(pwd));
    if (SUCCEEDED(hr)) {
        pcpcs->ulAuthenticationPackage = pkg;
        pcpcs->clsidCredentialProvider = CLSID_TB710FaceProvider;
        pcpcs->rgbSerialization = rgb;
        pcpcs->cbSerialization  = cb;
        *pcpgsr = CPGSR_RETURN_CREDENTIAL_FINISHED;
    }
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE Cred_ReportResult(ICredentialProviderCredential2 *This, NTSTATUS a, NTSTATUS b, PWSTR *c, CREDENTIAL_PROVIDER_STATUS_ICON *d) {
    (void)This;(void)a;(void)b;
    if (c) *c = NULL; if (d) *d = CPSI_NONE;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE Cred_GetUserSid(ICredentialProviderCredential2 *This, PWSTR *pSid) {
    return dup_cotask_str(((TB_CRED *)This)->sid, pSid);
}

static ICredentialProviderCredential2Vtbl g_CredVtbl = {
    Cred_QueryInterface, Cred_AddRef, Cred_Release, Cred_Advise, Cred_UnAdvise,
    Cred_SetSelected, Cred_SetDeselected, Cred_GetFieldState, Cred_GetStringValue,
    Cred_GetBitmapValue, Cred_GetCheckboxValue, Cred_GetSubmitButtonValue,
    Cred_GetComboBoxValueCount, Cred_GetComboBoxValueAt, Cred_SetStringValue,
    Cred_SetCheckboxValue, Cred_SetComboBoxSelectedValue, Cred_CommandLinkClicked,
    Cred_GetSerialization, Cred_ReportResult, Cred_GetUserSid
};

/* ---- Provider Object (ICredentialProvider + ICredentialProviderSetUserArray) ---- */
typedef struct _TB_PROV {
    ICredentialProvider             iface;
    ICredentialProviderSetUserArray setUserIface;
    LONG                            cRef;
    CREDENTIAL_PROVIDER_USAGE_SCENARIO cpus;
    ICredentialProviderEvents      *pEvents;
    UINT_PTR                        adviseCtx;
    TB_CRED                        *creds[8];
    DWORD                           credCount;
} TB_PROV;

static TB_PROV *prov_from_setuser(ICredentialProviderSetUserArray *This) {
    return (TB_PROV *)((BYTE *)This - offsetof(TB_PROV, setUserIface));
}

static HRESULT STDMETHODCALLTYPE Prov_QueryInterface(ICredentialProvider *This, REFIID riid, void **ppv) {
    TB_PROV *p = (TB_PROV *)This;
    if (!ppv) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ICredentialProvider)) {
        *ppv = &p->iface; ICredentialProvider_AddRef(&p->iface); return S_OK;
    }
    if (IsEqualIID(riid, &IID_ICredentialProviderSetUserArray)) {
        *ppv = &p->setUserIface; ICredentialProvider_AddRef(&p->iface); return S_OK;
    }
    *ppv = NULL; return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE Prov_AddRef(ICredentialProvider *This) {
    return (ULONG)InterlockedIncrement(&((TB_PROV *)This)->cRef);
}
static ULONG STDMETHODCALLTYPE Prov_Release(ICredentialProvider *This) {
    TB_PROV *p = (TB_PROV *)This;
    LONG r = InterlockedDecrement(&p->cRef);
    if (r == 0) {
        for (DWORD i = 0; i < p->credCount; i++) if (p->creds[i]) ICredentialProviderCredential2_Release(&p->creds[i]->iface);
        if (p->pEvents) ICredentialProviderEvents_Release(p->pEvents);
        zfree(p);
        InterlockedDecrement(&g_cDllRef);
    }
    return (ULONG)r;
}
static HRESULT STDMETHODCALLTYPE Prov_SetUsageScenario(ICredentialProvider *This, CREDENTIAL_PROVIDER_USAGE_SCENARIO cpus, DWORD dwFlags) {
    (void)dwFlags;
    TB_PROV *p = (TB_PROV *)This;
    if (cpus == CPUS_LOGON || cpus == CPUS_UNLOCK_WORKSTATION) { p->cpus = cpus; return S_OK; }
    return E_NOTIMPL;
}
static HRESULT STDMETHODCALLTYPE Prov_SetSerialization(ICredentialProvider *This, const CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION *s) { (void)This;(void)s; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE Prov_Advise(ICredentialProvider *This, ICredentialProviderEvents *pcpe, UINT_PTR upAdviseContext) {
    TB_PROV *p = (TB_PROV *)This;
    if (p->pEvents) { ICredentialProviderEvents_Release(p->pEvents); p->pEvents = NULL; }
    if (pcpe) { p->pEvents = pcpe; ICredentialProviderEvents_AddRef(pcpe); p->adviseCtx = upAdviseContext; }
    for (DWORD i = 0; i < p->credCount; i++) {
        TB_CRED *c = p->creds[i];
        if (!c) continue;
        if (c->pProvEvents) { ICredentialProviderEvents_Release(c->pProvEvents); c->pProvEvents = NULL; }
        if (pcpe) { c->pProvEvents = pcpe; ICredentialProviderEvents_AddRef(pcpe); c->adviseCtx = upAdviseContext; }
    }
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE Prov_UnAdvise(ICredentialProvider *This) {
    TB_PROV *p = (TB_PROV *)This;
    if (p->pEvents) { ICredentialProviderEvents_Release(p->pEvents); p->pEvents = NULL; }
    for (DWORD i = 0; i < p->credCount; i++) {
        TB_CRED *c = p->creds[i];
        if (c && c->pProvEvents) { ICredentialProviderEvents_Release(c->pProvEvents); c->pProvEvents = NULL; }
    }
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE Prov_GetFieldDescriptorCount(ICredentialProvider *This, DWORD *pdwCount) {
    (void)This; *pdwCount = FID_COUNT; return S_OK;
}
static HRESULT STDMETHODCALLTYPE Prov_GetFieldDescriptorAt(ICredentialProvider *This, DWORD dwIndex, CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR **ppcpfd) {
    (void)This;
    if (dwIndex >= FID_COUNT || !ppcpfd) return E_INVALIDARG;
    CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR *d = (CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR *)CoTaskMemAlloc(sizeof(*d));
    if (!d) return E_OUTOFMEMORY;
    ZeroMemory(d, sizeof(*d));
    d->dwFieldID = dwIndex;
    if (dwIndex == FID_LABEL)       { d->cpft = CPFT_LARGE_TEXT;    dup_cotask_str(L"Face Unlock", &d->pszLabel); }
    else if (dwIndex == FID_STATUS) { d->cpft = CPFT_SMALL_TEXT;    dup_cotask_str(L"Status", &d->pszLabel); }
    else                            { d->cpft = CPFT_SUBMIT_BUTTON; dup_cotask_str(L"Scan Face", &d->pszLabel); }
    *ppcpfd = d;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE Prov_GetCredentialCount(ICredentialProvider *This, DWORD *pdwCount, DWORD *pdwDefault, BOOL *pbAutoLogonWithDefault) {
    TB_PROV *p = (TB_PROV *)This;
    *pdwCount = p->credCount;
    *pdwDefault = CREDENTIAL_PROVIDER_NO_DEFAULT;
    *pbAutoLogonWithDefault = FALSE;
    for (DWORD i = 0; i < p->credCount; i++) {
        if (p->creds[i]->authOk) { *pdwDefault = i; *pbAutoLogonWithDefault = TRUE; break; }
    }
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE Prov_GetCredentialAt(ICredentialProvider *This, DWORD dwIndex, ICredentialProviderCredential **ppcpc) {
    TB_PROV *p = (TB_PROV *)This;
    if (dwIndex >= p->credCount || !ppcpc) return E_INVALIDARG;
    return ICredentialProviderCredential2_QueryInterface(&p->creds[dwIndex]->iface, &IID_ICredentialProviderCredential, (void **)ppcpc);
}

static HRESULT STDMETHODCALLTYPE SetUser_QueryInterface(ICredentialProviderSetUserArray *This, REFIID riid, void **ppv) {
    return Prov_QueryInterface(&prov_from_setuser(This)->iface, riid, ppv);
}
static ULONG STDMETHODCALLTYPE SetUser_AddRef(ICredentialProviderSetUserArray *This) {
    return Prov_AddRef(&prov_from_setuser(This)->iface);
}
static ULONG STDMETHODCALLTYPE SetUser_Release(ICredentialProviderSetUserArray *This) {
    return Prov_Release(&prov_from_setuser(This)->iface);
}
static HRESULT STDMETHODCALLTYPE SetUser_SetUserArray(ICredentialProviderSetUserArray *This, ICredentialProviderUserArray *users) {
    TB_PROV *p = prov_from_setuser(This);
    for (DWORD i = 0; i < p->credCount; i++) { ICredentialProviderCredential2_Release(&p->creds[i]->iface); p->creds[i] = NULL; }
    p->credCount = 0;
    if (!users) return S_OK;
    DWORD cnt = 0; ICredentialProviderUserArray_GetCount(users, &cnt);
    WCHAR comp[64]; DWORD csz = 64; GetComputerNameW(comp, &csz);
    for (DWORD i = 0; i < cnt && p->credCount < 8; i++) {
        ICredentialProviderUser *u = NULL;
        if (FAILED(ICredentialProviderUserArray_GetAt(users, i, &u)) || !u) continue;
        PWSTR sidStr = NULL;
        if (SUCCEEDED(ICredentialProviderUser_GetSid(u, &sidStr)) && sidStr) {
            PSID psid = NULL;
            if (ConvertStringSidToSidW(sidStr, &psid)) {
                WCHAR uname[64] = {0}, dom[64] = {0}; DWORD un = 64, dn = 64; SID_NAME_USE use = 0;
                if (LookupAccountSidW(NULL, psid, uname, &un, dom, &dn, &use) && use == SidTypeUser) {
                    TB_CRED *c = (TB_CRED *)zalloc(sizeof(TB_CRED));
                    if (c) {
                        c->iface.lpVtbl = &g_CredVtbl;
                        c->cRef = 1;
                        c->cpus = p->cpus;
                        lstrcpynW(c->sid, sidStr, 96);
                        lstrcpynW(c->user, uname, 64);
                        lstrcpynW(c->domain, comp, 64);
                        lstrcpynW(c->statusText, L"Ready for Face Unlock", 128);
                        if (p->pEvents) { c->pProvEvents = p->pEvents; ICredentialProviderEvents_AddRef(p->pEvents); c->adviseCtx = p->adviseCtx; }
                        InterlockedIncrement(&g_cDllRef);
                        p->creds[p->credCount++] = c;
                    }
                }
                LocalFree(psid);
            }
            CoTaskMemFree(sidStr);
        }
        ICredentialProviderUser_Release(u);
    }
    return S_OK;
}

static ICredentialProviderVtbl g_ProvVtbl = {
    Prov_QueryInterface, Prov_AddRef, Prov_Release, Prov_SetUsageScenario, Prov_SetSerialization,
    Prov_Advise, Prov_UnAdvise, Prov_GetFieldDescriptorCount, Prov_GetFieldDescriptorAt,
    Prov_GetCredentialCount, Prov_GetCredentialAt
};
static ICredentialProviderSetUserArrayVtbl g_SetUserVtbl = {
    SetUser_QueryInterface, SetUser_AddRef, SetUser_Release, SetUser_SetUserArray
};

/* ---- ClassFactory & DLL Exports ---- */
typedef struct _TB_CF { IClassFactory iface; LONG cRef; } TB_CF;
static HRESULT STDMETHODCALLTYPE CF_QI(IClassFactory *This, REFIID riid, void **ppv) {
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IClassFactory)) { *ppv = This; IClassFactory_AddRef(This); return S_OK; }
    *ppv = NULL; return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE CF_AddRef(IClassFactory *This) { return (ULONG)InterlockedIncrement(&((TB_CF *)This)->cRef); }
static ULONG STDMETHODCALLTYPE CF_Release(IClassFactory *This) {
    LONG r = InterlockedDecrement(&((TB_CF *)This)->cRef);
    if (r == 0) { zfree(This); InterlockedDecrement(&g_cDllRef); }
    return (ULONG)r;
}
static HRESULT STDMETHODCALLTYPE CF_CreateInstance(IClassFactory *This, IUnknown *pOuter, REFIID riid, void **ppv) {
    (void)This;
    if (pOuter) return CLASS_E_NOAGGREGATION;
    TB_PROV *p = (TB_PROV *)zalloc(sizeof(TB_PROV));
    if (!p) return E_OUTOFMEMORY;
    p->iface.lpVtbl = &g_ProvVtbl;
    p->setUserIface.lpVtbl = &g_SetUserVtbl;
    p->cRef = 1;
    InterlockedIncrement(&g_cDllRef);
    HRESULT hr = Prov_QueryInterface(&p->iface, riid, ppv);
    Prov_Release(&p->iface);
    return hr;
}
static HRESULT STDMETHODCALLTYPE CF_LockServer(IClassFactory *This, BOOL fLock) {
    (void)This;
    if (fLock) InterlockedIncrement(&g_cDllRef); else InterlockedDecrement(&g_cDllRef);
    return S_OK;
}
static IClassFactoryVtbl g_CfVtbl = { CF_QI, CF_AddRef, CF_Release, CF_CreateInstance, CF_LockServer };

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void **ppv) {
    if (!IsEqualCLSID(rclsid, &CLSID_TB710FaceProvider)) return CLASS_E_CLASSNOTAVAILABLE;
    TB_CF *cf = (TB_CF *)zalloc(sizeof(TB_CF));
    if (!cf) return E_OUTOFMEMORY;
    cf->iface.lpVtbl = &g_CfVtbl; cf->cRef = 1;
    InterlockedIncrement(&g_cDllRef);
    HRESULT hr = CF_QI(&cf->iface, riid, ppv);
    CF_Release(&cf->iface);
    return hr;
}
STDAPI DllCanUnloadNow(void) { return (g_cDllRef == 0) ? S_OK : S_FALSE; }

static HRESULT set_reg_sz(HKEY hk, const WCHAR *name, const WCHAR *val) {
    return HRESULT_FROM_WIN32(RegSetValueExW(hk, name, 0, REG_SZ, (const BYTE *)val, (DWORD)((lstrlenW(val) + 1) * sizeof(WCHAR))));
}
STDAPI DllRegisterServer(void) {
    WCHAR clsid[64], mod[MAX_PATH], key[256];
    StringFromGUID2(&CLSID_TB710FaceProvider, clsid, 64);
    if (!GetModuleFileNameW(g_hInst, mod, MAX_PATH)) return E_FAIL;
    HKEY hk = NULL, hIn = NULL;
    wsprintfW(key, L"CLSID\\%s", clsid);
    if (RegCreateKeyExW(HKEY_CLASSES_ROOT, key, 0, NULL, 0, KEY_WRITE, NULL, &hk, NULL) != 0) return E_FAIL;
    set_reg_sz(hk, NULL, L"TB710FU Face Unlock");
    if (RegCreateKeyExW(hk, L"InprocServer32", 0, NULL, 0, KEY_WRITE, NULL, &hIn, NULL) == 0) {
        set_reg_sz(hIn, NULL, mod);
        set_reg_sz(hIn, L"ThreadingModel", L"Apartment");
        RegCloseKey(hIn);
    }
    RegCloseKey(hk);
    wsprintfW(key, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Authentication\\Credential Providers\\%s", clsid);
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, key, 0, NULL, 0, KEY_WRITE, NULL, &hk, NULL) != 0) return E_FAIL;
    set_reg_sz(hk, NULL, L"TB710FU Face Unlock");
    RegCloseKey(hk);
    return S_OK;
}
STDAPI DllUnregisterServer(void) {
    WCHAR clsid[64], key[256];
    StringFromGUID2(&CLSID_TB710FaceProvider, clsid, 64);
    wsprintfW(key, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Authentication\\Credential Providers\\%s", clsid);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, key);
    wsprintfW(key, L"CLSID\\%s", clsid);
    RegDeleteTreeW(HKEY_CLASSES_ROOT, key);
    return S_OK;
}
BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID res) {
    (void)res;
    if (reason == DLL_PROCESS_ATTACH) { g_hInst = h; DisableThreadLibraryCalls(h); }
    return TRUE;
}
