/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     appx_apitest: run-time package writer (zip, block map, manifest, signature) and test certificates
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Own code only: SHA-256, base64, a stored zip writer, the block map and manifest text. The signature part
 * comes from mssign32!SignerSignEx2 (the appx SIP of the system), called with a certificate that the test
 * created; the key container and the certificate are removed again by AppxCleanup.
 */

#include "appxlib.h"

/* ---------------------------------------------------------------------------------------------- SHA-256 */

static const DWORD K256[64]={0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};

typedef struct { DWORD s[8]; ULONGLONG len; BYTE buf[64]; DWORD n; } SHA;

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_block(SHA *c, const BYTE *p)
{
    DWORD w[64], a, b, d, e, f, g, h, cc, t1, t2, i;
    for (i = 0; i < 16; i++)
        w[i] = ((DWORD)p[4 * i] << 24) | ((DWORD)p[4 * i + 1] << 16) | ((DWORD)p[4 * i + 2] << 8) | p[4 * i + 3];
    for (; i < 64; i++)
    {
        DWORD s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        DWORD s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = c->s[0]; b = c->s[1]; cc = c->s[2]; d = c->s[3]; e = c->s[4]; f = c->s[5]; g = c->s[6]; h = c->s[7];
    for (i = 0; i < 64; i++)
    {
        t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K256[i] + w[i];
        t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & cc) ^ (b & cc));
        h = g; g = f; f = e; e = d + t1; d = cc; cc = b; b = a; a = t1 + t2;
    }
    c->s[0] += a; c->s[1] += b; c->s[2] += cc; c->s[3] += d; c->s[4] += e; c->s[5] += f; c->s[6] += g; c->s[7] += h;
}

static void sha_init(SHA *c)
{
    static const DWORD H0[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    memcpy(c->s, H0, sizeof(H0));
    c->len = 0;
    c->n = 0;
}

static void sha_update(SHA *c, const BYTE *p, DWORD n)
{
    c->len += n;
    while (n)
    {
        DWORD k = 64 - c->n;
        if (k > n) k = n;
        memcpy(c->buf + c->n, p, k);
        c->n += k; p += k; n -= k;
        if (c->n == 64) { sha_block(c, c->buf); c->n = 0; }
    }
}

static void sha_final(SHA *c, BYTE out[32])
{
    ULONGLONG bits = c->len * 8;
    BYTE pad = 0x80, zero = 0, lenb[8];
    int i;
    sha_update(c, &pad, 1);
    while (c->n != 56) sha_update(c, &zero, 1);
    for (i = 0; i < 8; i++) lenb[i] = (BYTE)(bits >> (56 - 8 * i));
    sha_update(c, lenb, 8);
    for (i = 0; i < 8; i++)
    {
        out[4 * i] = (BYTE)(c->s[i] >> 24); out[4 * i + 1] = (BYTE)(c->s[i] >> 16);
        out[4 * i + 2] = (BYTE)(c->s[i] >> 8); out[4 * i + 3] = (BYTE)c->s[i];
    }
}

static void sha256(const BYTE *d, DWORD n, BYTE out[32])
{
    SHA c;
    sha_init(&c);
    sha_update(&c, d, n);
    sha_final(&c, out);
}

static void b64(const BYTE *d, DWORD n, char *out)
{
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    DWORD i;
    for (i = 0; i + 2 < n; i += 3)
    {
        *out++ = T[d[i] >> 2]; *out++ = T[((d[i] & 3) << 4) | (d[i + 1] >> 4)];
        *out++ = T[((d[i + 1] & 15) << 2) | (d[i + 2] >> 6)]; *out++ = T[d[i + 2] & 63];
    }
    if (n - i == 2)
    {
        *out++ = T[d[i] >> 2]; *out++ = T[((d[i] & 3) << 4) | (d[i + 1] >> 4)];
        *out++ = T[(d[i + 1] & 15) << 2]; *out++ = '=';
    }
    else if (n - i == 1)
    {
        *out++ = T[d[i] >> 2]; *out++ = T[(d[i] & 3) << 4]; *out++ = '='; *out++ = '=';
    }
    *out = 0;
}

static void sha256_b64(const BYTE *d, DWORD n, char *out)
{
    BYTE h[32];
    sha256(d, n, h);
    b64(h, 32, out);
}

/* The publisher id of a package family: base 32 of the first 8 bytes of SHA-256 over the UTF-16 publisher
 * string, alphabet without a, e, i, o... as measured: PackageFamilyNameFromId rows of P23 (ten vectors
 * reproduce). The input is taken as UTF-8. */
void AppxPublisherId(const char *publisher, char *out14)
{
    static const char A[] = "0123456789abcdefghjkmnpqrstvwxyz";
    WCHAR w[600];
    BYTE h[32];
    ULONGLONG v;
    int n, i;
    n = MultiByteToWideChar(CP_UTF8, 0, publisher, -1, w, 600);
    if (n <= 0) n = 1;
    sha256((const BYTE *)w, (DWORD)((n - 1) * sizeof(WCHAR)), h);
    v = 0;
    for (i = 0; i < 8; i++) v = (v << 8) | h[i];
    /* 64 bits as 13 groups of 5 bits, the last group padded with a zero bit */
    for (i = 0; i < 13; i++)
    {
        int shift = 64 - 5 * (i + 1);
        DWORD g = shift >= 0 ? (DWORD)((v >> shift) & 31) : (DWORD)((v << (-shift)) & 31);
        out14[i] = A[g];
    }
    out14[13] = 0;
}

/* ---------------------------------------------------------------------------------------------- zip */

static DWORD crc_t[256];
static BOOL crc_ready;

static void crc_init(void)
{
    DWORD i, k, c;
    if (crc_ready) return;
    for (i = 0; i < 256; i++)
    {
        c = i;
        for (k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320 ^ (c >> 1) : c >> 1;
        crc_t[i] = c;
    }
    crc_ready = TRUE;
}

static DWORD crc32b(const BYTE *p, DWORD n)
{
    DWORD c = 0xFFFFFFFF, i;
    for (i = 0; i < n; i++) c = crc_t[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return ~c;
}

static void w16(BYTE **p, WORD v) { memcpy(*p, &v, 2); *p += 2; }
static void w32(BYTE **p, DWORD v) { memcpy(*p, &v, 4); *p += 4; }
static void w64(BYTE **p, ULONGLONG v) { memcpy(*p, &v, 8); *p += 8; }

typedef struct
{
    char name[600];        /* zip name */
    char bm[600];          /* block map name, "" = not in the block map */
    const BYTE *data;      /* NULL: fill pattern */
    char fill;
    DWORD size;
    DWORD crc, off, dataoff;
} ENT;

#define MAXENT 12

static const BYTE png1[] = {0x89,0x50,0x4E,0x47,0x0D,0x0A,0x1A,0x0A,0,0,0,0x0D,0x49,0x48,0x44,0x52,0,0,0,1,0,0,0,1,8,6,0,0,0,0x1F,0x15,0xC4,0x89,0,0,0,0x0D,0x49,0x44,0x41,0x54,0x78,0x9C,0x63,0xF8,0xFF,0xFF,0x3F,0,5,0xFE,2,0xFE,0xDC,0xCC,0x59,0xE7,0,0,0,0,0x49,0x45,0x4E,0x44,0xAE,0x42,0x60,0x82};

const char T1_EXT[] =
    "<uap:Extension Category=\"windows.protocol\"><uap:Protocol Name=\"orm5probe\"/></uap:Extension>"
    "<uap3:Extension Category=\"windows.appExecutionAlias\" Executable=\"app.exe\" EntryPoint=\"Windows.FullTrustApplication\">"
    "<uap3:AppExecutionAlias><desktop:ExecutionAlias Alias=\"orm5probe.exe\"/></uap3:AppExecutionAlias></uap3:Extension>"
    "<uap:Extension Category=\"windows.fileTypeAssociation\"><uap:FileTypeAssociation Name=\"orm5type\">"
    "<uap:SupportedFileTypes><uap:FileType>.orm5</uap:FileType></uap:SupportedFileTypes></uap:FileTypeAssociation></uap:Extension>";

/* ---------------------------------------------------------------------------------------------- state */

static WCHAR g_work[MAX_PATH];
static HRESULT g_lastSign = S_OK;
static PCCERT_CONTEXT g_cert[3];
static HCRYPTPROV g_certProv[3];
static WCHAR g_container[3][64];
static BYTE g_thumb[3][20];
static char g_subject[3][64];
static BOOL g_trusted[3][2];     /* [cert][0 = Root, 1 = TrustedPeople] */
static BYTE *g_self;
static DWORD g_selfn;

void AppxBuildSetWork(const WCHAR *dir) { lstrcpynW(g_work, dir, MAX_PATH); }

HRESULT AppxLastSignResult(void) { return g_lastSign; }

const char *AppxCertSubject(int idx) { return g_subject[idx]; }

/* ---------------------------------------------------------------------------------------------- manifest */

static char *build_manifest(const PKGSPEC *s)
{
    char *x = malloc(1 << 16);
    int n;
    const char *entry = s->entry == (const char *)1 ? NULL : (s->entry ? s->entry : "Windows.FullTrustApplication");
    n = sprintf(x,
        "<?xml version=\"1.0\" encoding=\"utf-8\"?><Package xmlns=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\""
        " xmlns:uap=\"http://schemas.microsoft.com/appx/manifest/uap/windows10\""
        " xmlns:uap3=\"http://schemas.microsoft.com/appx/manifest/uap/windows10/3\""
        " xmlns:uap10=\"http://schemas.microsoft.com/appx/manifest/uap/windows10/10\""
        " xmlns:desktop=\"http://schemas.microsoft.com/appx/manifest/desktop/windows10\""
        " xmlns:desktop2=\"http://schemas.microsoft.com/appx/manifest/desktop/windows10/2\""
        " xmlns:desktop6=\"http://schemas.microsoft.com/appx/manifest/desktop/windows10/6\""
        " xmlns:rescap=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities\""
        " IgnorableNamespaces=\"uap uap3 uap10 desktop desktop2 desktop6 rescap\">");
    n += sprintf(x + n,
        "<Identity Name=\"%s\" Publisher=\"%s\" Version=\"%s\" ProcessorArchitecture=\"%s\"/>"
        "<Properties><DisplayName>orm5</DisplayName><PublisherDisplayName>orm5</PublisherDisplayName><Logo>logo.png</Logo></Properties>",
        s->name ? s->name : "Orm5.Probe", s->publisher ? s->publisher : g_subject[0],
        s->version ? s->version : "1.0.0.0", s->arch ? s->arch : APPX_BUILD_ARCH);
    n += sprintf(x + n, "<Dependencies>%s</Dependencies><Resources><Resource Language=\"en-us\"/></Resources>",
        s->deps ? s->deps : "<TargetDeviceFamily Name=\"Windows.Desktop\" MinVersion=\"10.0.17763.0\" MaxVersionTested=\"10.0.19041.0\"/>");
    n += sprintf(x + n, "<Applications><Application Id=\"App0\" Executable=\"app.exe\"%s%s%s%s>",
        entry ? " EntryPoint=\"" : "", entry ? entry : "", entry ? "\"" : "", s->appAttr ? s->appAttr : "");
    n += sprintf(x + n,
        "<uap:VisualElements DisplayName=\"%s\" Description=\"orm5\" BackgroundColor=\"transparent\""
        " Square150x150Logo=\"logo.png\" Square44x44Logo=\"logo.png\"%s/>",
        s->appName ? s->appName : "orm5", s->visualAttr ? s->visualAttr : "");
    if (s->ext) n += sprintf(x + n, "<Extensions>%s</Extensions>", s->ext);
    n += sprintf(x + n, "</Application></Applications><Capabilities>%s</Capabilities>",
        s->caps ? s->caps : "<rescap:Capability Name=\"runFullTrust\"/>");
    if (s->pkgext) n += sprintf(x + n, "<Extensions>%s</Extensions>", s->pkgext);
    strcat(x, "</Package>");
    return x;
}

/* ---------------------------------------------------------------------------------------------- build */

static void pattern_fill(BYTE *p, DWORD n, char c)
{
    memset(p, c, n);
}

/* hash of one entry's data from the laid-out buffer, appended as <Block> lines */
static int bm_file(char *x, const ENT *e, const BYTE *zip)
{
    int n = sprintf(x, "<File Name=\"%s\" Size=\"%lu\" LfhSize=\"%d\">", e->bm, e->size, 30 + (int)strlen(e->name));
    DWORD o;
    const BYTE *d = zip + e->dataoff;
    for (o = 0; o < e->size || o == 0; o += 65536)
    {
        DWORD l = e->size - o > 65536 ? 65536 : e->size - o;
        char h[64];
        BYTE empty[1] = {0};
        sha256_b64(l ? d + o : empty, l, h);
        n += sprintf(x + n, "<Block Hash=\"%s\"/>", h);
        if (!e->size) break;
    }
    n += sprintf(x + n, "</File>");
    return n;
}

static BOOL write_file(const WCHAR *path, const BYTE *d, DWORD n)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD done = 0, w;
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    while (done < n)
    {
        DWORD chunk = n - done > (1 << 24) ? (1 << 24) : n - done;
        if (!WriteFile(h, d + done, chunk, &w, NULL) || !w) { CloseHandle(h); return FALSE; }
        done += w;
    }
    CloseHandle(h);
    return TRUE;
}

static BYTE *read_file(const WCHAR *path, DWORD *n)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    BYTE *b;
    DWORD got;
    if (h == INVALID_HANDLE_VALUE) return NULL;
    *n = GetFileSize(h, NULL);
    b = malloc(*n + 1);
    if (!b || !ReadFile(h, b, *n, &got, NULL) || got != *n) { free(b); CloseHandle(h); return NULL; }
    CloseHandle(h);
    return b;
}

typedef struct { DWORD cbSize; LPCWSTR pwszFileName; HANDLE hFile; } SFI;
typedef struct { DWORD cbSize; DWORD *pdwIndex; DWORD dwSubjectChoice; SFI *pFile; } SSI;
typedef struct { DWORD cbSize; PCCERT_CONTEXT pSigningCert; DWORD dwCertPolicy; HCERTSTORE hCertStore; } SCSI;
typedef struct { DWORD cbSize; DWORD dwCertChoice; SCSI *pCertStoreInfo; HWND hwnd; } SCERT;
typedef struct { DWORD cbSize; ALG_ID algidHash; DWORD dwAttrChoice; void *pAttr; PCRYPT_ATTRIBUTES psAuthenticated; PCRYPT_ATTRIBUTES psUnauthenticated; } SSIG;
typedef struct { DWORD dwFlags; SSI *pSubjectInfo; SCERT *pSigningCert; SSIG *pSignatureInfo; PVOID pProviderInfo; DWORD dwTimestampFlags; PCSTR pszAlgorithmOid; PCWSTR pwszTimestampURL; PCRYPT_ATTRIBUTES pCryptAttrs; PVOID pSipData; PVOID *pSignerContext; PVOID pCryptoPolicy; PVOID pReserved; } SEX2;
typedef struct { SEX2 *pSignerParams; void *pAppxSipState; } ACD;
typedef HRESULT (WINAPI *PSignerSignEx2)(DWORD, SSI *, SCERT *, SSIG *, PVOID, DWORD, PCSTR, PCWSTR, PCRYPT_ATTRIBUTES, PVOID, PVOID *, PVOID, PVOID);

static HRESULT sign_file(const WCHAR *path, PCCERT_CONTEXT c)
{
    HMODULE m = LoadLibraryW(L"mssign32.dll");
    PSignerSignEx2 f = m ? (PSignerSignEx2)GetProcAddress(m, "SignerSignEx2") : NULL;
    DWORD idx = 0;
    SFI fi = {sizeof(fi), path, NULL};
    SSI si = {sizeof(si), &idx, 1, &fi};
    SCSI cs = {sizeof(cs), c, 0, NULL};
    SCERT sc = {sizeof(sc), 2, &cs, NULL};
    SSIG sg = {sizeof(sg), CALG_SHA_256, 0, NULL, NULL, NULL};
    SEX2 p;
    ACD cd;
    PVOID ctx = NULL;
    if (!f) return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    memset(&p, 0, sizeof(p));
    p.pSubjectInfo = &si; p.pSigningCert = &sc; p.pSignatureInfo = &sg; p.pszAlgorithmOid = "2.16.840.1.101.3.4.2.1";
    cd.pSignerParams = &p; cd.pAppxSipState = NULL;
    return f(0, &si, &sc, &sg, NULL, 0, "2.16.840.1.101.3.4.2.1", NULL, NULL, &cd, &ctx, NULL, NULL);
}

static void get_self(void)
{
    WCHAR me[MAX_PATH];
    if (g_self) return;
    GetModuleFileNameW(NULL, me, MAX_PATH);
    g_self = read_file(me, &g_selfn);
}

BOOL AppxBuild(const PKGSPEC *s, WCHAR *outPath, WCHAR *fullName, WCHAR *family)
{
    static const char ct0[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"png\" ContentType=\"image/png\"/><Default Extension=\"exe\" ContentType=\"application/x-msdownload\"/>"
        "<Default Extension=\"txt\" ContentType=\"text/plain\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Default Extension=\"*\" ContentType=\"application/octet-stream\"/>"
        "<Override PartName=\"/AppxManifest.xml\" ContentType=\"application/vnd.ms-appx.manifest+xml\"/>"
        "<Override PartName=\"/AppxBlockMap.xml\" ContentType=\"application/vnd.ms-appx.blockmap+xml\"/>"
        "<Override PartName=\"/AppxSignature.p7x\" ContentType=\"application/vnd.ms-appx.signature\"/></Types>";
    static const char star[] = "<Default Extension=\"*\" ContentType=\"application/octet-stream\"/>";
    ENT e[MAXENT];
    int ne = 0, i;
    char *mf, *ct, *bm;
    BYTE *z, *p;
    DWORD cap, cdo, cds, z64, outn, tamperOff = 0;
    ULONGLONG total = 0;
    char pubid[16], nm[200];
    PKGSPEC d = *s;
    WCHAR path[MAX_PATH], wname[100];
    BOOL good = FALSE;

    crc_init();
    get_self();
    if (!d.name) d.name = "Orm5.Probe";
    if (!d.version) d.version = "1.0.0.0";
    if (!d.arch) d.arch = APPX_BUILD_ARCH;
    if (!d.publisher) d.publisher = g_subject[0];
    AppxPublisherId(d.publisher, pubid);
    /* full name: Name_Version_Arch__PublisherId (resource id empty) */
    sprintf(nm, "%s_%s_%s__%s", d.name, d.version, d.arch, pubid);
    if (fullName) MultiByteToWideChar(CP_UTF8, 0, nm, -1, fullName, 200);
    if (family)
    {
        sprintf(nm, "%s_%s", d.name, pubid);
        MultiByteToWideChar(CP_UTF8, 0, nm, -1, family, 200);
    }
    if (fullName && family) AppxNote(fullName, family);

    mf = build_manifest(&d);
    ct = malloc(1 << 14);
    strcpy(ct, ct0);
    if (d.noStarDefault)
    {
        char *w = strstr(ct, star);
        if (w) memmove(w, w + strlen(star), strlen(w + strlen(star)) + 1);
    }
    memset(e, 0, sizeof(e));
    /* order: content types, manifest, app.exe, logo, data\a.txt, extras, block map */
    strcpy(e[ne].name, "[Content_Types].xml"); e[ne].data = (BYTE *)ct; e[ne].size = (DWORD)strlen(ct); ne++;
    strcpy(e[ne].name, "AppxManifest.xml"); strcpy(e[ne].bm, "AppxManifest.xml"); e[ne].data = (BYTE *)mf; e[ne].size = (DWORD)strlen(mf); ne++;
    strcpy(e[ne].name, "app.exe"); strcpy(e[ne].bm, "app.exe"); e[ne].data = g_self; e[ne].size = g_selfn; ne++;
    strcpy(e[ne].name, "logo.png"); strcpy(e[ne].bm, "logo.png"); e[ne].data = png1; e[ne].size = sizeof(png1); ne++;
    strcpy(e[ne].name, "data/a.txt"); strcpy(e[ne].bm, "data\\a.txt"); e[ne].fill = d.payload ? d.payload[0] : 'x'; e[ne].size = 10; ne++;
    if (d.extraName)
    {
        strcpy(e[ne].name, d.extraName);
        strcpy(e[ne].bm, d.extraBlock ? d.extraBlock : d.extraName);
        e[ne].fill = 'e'; e[ne].size = d.extraSize ? d.extraSize : 10; ne++;
    }
    if (d.bigSize)
    {
        strcpy(e[ne].name, "big.txt"); strcpy(e[ne].bm, "big.txt"); e[ne].fill = 'q'; e[ne].size = d.bigSize; ne++;
    }
    cap = 1 << 20;
    for (i = 0; i < ne; i++) { total += e[i].size + 400; }
    total += (ULONGLONG)(1 << 20) + (ULONGLONG)(d.bigSize / 65536 + 16) * 200;
    if (total > 0x7FFFFFF0) { free(mf); free(ct); return FALSE; }
    cap = (DWORD)total;
    z = malloc(cap);
    if (!z) { free(mf); free(ct); return FALSE; }
    p = z;
    for (i = 0; i < ne; i++)
    {
        int nl = (int)strlen(e[i].name);
        e[i].off = (DWORD)(p - z);
        w32(&p, 0x04034b50); w16(&p, 20); w16(&p, 0); w16(&p, 0); w16(&p, 0); w16(&p, 0x21);
        w32(&p, 0); w32(&p, e[i].size); w32(&p, e[i].size); w16(&p, (WORD)nl); w16(&p, 0);
        memcpy(p, e[i].name, nl); p += nl;
        e[i].dataoff = (DWORD)(p - z);
        if (e[i].data) memcpy(p, e[i].data, e[i].size); else pattern_fill(p, e[i].size, e[i].fill);
        e[i].crc = crc32b(p, e[i].size);
        memcpy(z + e[i].off + 14, &e[i].crc, 4);
        p += e[i].size;
    }
    /* block map over the entries that carry a bm name */
    bm = malloc((size_t)(d.bigSize / 65536 + 64) * 120 + (1 << 16));
    {
        int n = sprintf(bm, "<?xml version=\"1.0\" encoding=\"UTF-8\"?><BlockMap xmlns=\"http://schemas.microsoft.com/appx/2010/blockmap\" HashMethod=\"http://www.w3.org/2001/04/xmlenc#sha256\">");
        for (i = 0; i < ne; i++) if (e[i].bm[0]) n += bm_file(bm + n, &e[i], z);
        strcpy(bm + n, "</BlockMap>");
    }
    if (d.corruptBlock)
    {
        char *q = strstr(bm, "Name=\"data\\a.txt\"");
        if (q) { q = strstr(q, "Hash=\""); if (q) { q += 6; *q = (*q == 'A') ? 'B' : 'A'; } }
    }
    {
        ENT *b = &e[ne];
        int nl;
        strcpy(b->name, "AppxBlockMap.xml"); b->data = (BYTE *)bm; b->size = (DWORD)strlen(bm); nl = (int)strlen(b->name);
        b->off = (DWORD)(p - z);
        w32(&p, 0x04034b50); w16(&p, 20); w16(&p, 0); w16(&p, 0); w16(&p, 0); w16(&p, 0x21);
        b->crc = crc32b(b->data, b->size);
        w32(&p, b->crc); w32(&p, b->size); w32(&p, b->size); w16(&p, (WORD)nl); w16(&p, 0);
        memcpy(p, b->name, nl); p += nl;
        b->dataoff = (DWORD)(p - z);
        memcpy(p, b->data, b->size); p += b->size;
        ne++;
    }
    cdo = (DWORD)(p - z);
    for (i = 0; i < ne; i++)
    {
        int nl = (int)strlen(e[i].name);
        w32(&p, 0x02014b50); w16(&p, 45); w16(&p, 20); w16(&p, 0); w16(&p, 0); w16(&p, 0); w16(&p, 0x21);
        w32(&p, e[i].crc); w32(&p, e[i].size); w32(&p, e[i].size); w16(&p, (WORD)nl); w16(&p, 0); w16(&p, 0);
        w16(&p, 0); w16(&p, 0); w32(&p, 0); w32(&p, e[i].off);
        memcpy(p, e[i].name, nl); p += nl;
    }
    cds = (DWORD)(p - z) - cdo;
    z64 = (DWORD)(p - z);
    w32(&p, 0x06064b50); w64(&p, 44); w16(&p, 45); w16(&p, 45); w32(&p, 0); w32(&p, 0);
    w64(&p, (ULONGLONG)ne); w64(&p, (ULONGLONG)ne); w64(&p, cds); w64(&p, cdo);
    w32(&p, 0x07064b50); w32(&p, 0); w64(&p, z64); w32(&p, 1);
    w32(&p, 0x06054b50); w16(&p, 0); w16(&p, 0); w16(&p, 0xFFFF); w16(&p, 0xFFFF); w32(&p, 0xFFFFFFFF); w32(&p, 0xFFFFFFFF); w16(&p, 0);
    outn = (DWORD)(p - z);
    /* P08c: the measured change was made by searching the finished file for the first "data/a.txt" and changing the byte 10
     * after it; the first occurrence is the string inside the payload program (app.exe), so a byte of app.exe changes */
    {
        const char needle[] = "data/a.txt";
        DWORD k;
        for (k = 0; k + sizeof(needle) + 10 < outn; k++)
            if (!memcmp(z + k, needle, sizeof(needle) - 1)) { tamperOff = k + 10; break; }
    }

    _snwprintf(wname, 100, L"pkg%lu_%d.msix", GetCurrentProcessId(), d.tag);
    _snwprintf(path, MAX_PATH, L"%ls\\%ls", g_work, wname);
    good = write_file(path, z, outn);
    if (good && d.sign)
    {
        PCCERT_CONTEXT c = g_cert[d.sign == 3 ? 2 : d.sign == 2 ? 1 : 0];
        g_lastSign = c ? sign_file(path, c) : E_FAIL;
        if (good && d.tamper && tamperOff && SUCCEEDED(g_lastSign))
        {
            HANDLE h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
            if (h != INVALID_HANDLE_VALUE)
            {
                BYTE b;
                DWORD got;
                SetFilePointer(h, (LONG)tamperOff, NULL, FILE_BEGIN);
                ReadFile(h, &b, 1, &got, NULL);
                b = 'z';
                SetFilePointer(h, (LONG)tamperOff, NULL, FILE_BEGIN);
                WriteFile(h, &b, 1, &got, NULL);
                CloseHandle(h);
            }
        }
    }
    if (outPath) lstrcpyW(outPath, path);
    free(z); free(bm); free(mf); free(ct);
    return good;
}

/* ---------------------------------------------------------------------------------------------- certificates */

BOOL AppxCreateCert(int idx)
{
    static const char *eku[3] = {"1.3.6.1.5.5.7.3.3", "1.3.6.1.5.5.7.3.2", "1.3.6.1.5.5.7.3.3"};   /* code signing / client authentication */
    HCRYPTPROV prov = 0;
    HCRYPTKEY key = 0;
    CERT_NAME_BLOB nameBlob = {0};
    CRYPT_KEY_PROV_INFO kpi;
    CRYPT_ALGORITHM_IDENTIFIER alg;
    CERT_ENHKEY_USAGE usage;
    CRYPT_DATA_BLOB ekuBlob = {0}, kuBlob = {0};
    CERT_EXTENSION ext[2];
    CERT_EXTENSIONS exts;
    CRYPT_BIT_BLOB ku;
    BYTE kub = 0x80;   /* digitalSignature */
    SYSTEMTIME st, en;
    FILETIME ft;
    ULARGE_INTEGER u;
    WCHAR subj[80];
    DWORD cb = 0;
    BOOL good = FALSE;

    if (g_cert[idx]) return TRUE;
    _snwprintf(g_container[idx], 64, L"AppxApitest%lu_%d", GetCurrentProcessId(), idx);
    sprintf(g_subject[idx], "CN=AppxApitest%lu%s", GetCurrentProcessId(), idx == 2 ? "Short" : idx ? "Other" : "");
    MultiByteToWideChar(CP_UTF8, 0, g_subject[idx], -1, subj, 80);
    CryptAcquireContextW(&prov, g_container[idx], MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET | CRYPT_MACHINE_KEYSET);
    prov = 0;
    if (!CryptAcquireContextW(&prov, g_container[idx], MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_NEWKEYSET | CRYPT_MACHINE_KEYSET)) { trace("cert: CryptAcquireContext(NEWKEYSET) failed: 0x%08lx\n", GetLastError()); return FALSE; }
    g_certProv[idx] = prov;
    if (!CryptGenKey(prov, AT_SIGNATURE, (2048 << 16) | CRYPT_EXPORTABLE, &key)) { trace("cert: CryptGenKey failed: 0x%08lx\n", GetLastError()); return FALSE; }
    CryptDestroyKey(key);
    CertStrToNameW(X509_ASN_ENCODING, subj, CERT_X500_NAME_STR, NULL, NULL, &cb, NULL);
    nameBlob.pbData = malloc(cb);
    nameBlob.cbData = cb;
    if (!CertStrToNameW(X509_ASN_ENCODING, subj, CERT_X500_NAME_STR, NULL, nameBlob.pbData, &cb, NULL)) goto out;
    memset(&kpi, 0, sizeof(kpi));
    kpi.pwszContainerName = g_container[idx];
    kpi.pwszProvName = (LPWSTR)MS_ENH_RSA_AES_PROV_W;
    kpi.dwProvType = PROV_RSA_AES;
    kpi.dwKeySpec = AT_SIGNATURE;
    kpi.dwFlags = CRYPT_MACHINE_KEYSET;
    memset(&alg, 0, sizeof(alg));
    alg.pszObjId = (LPSTR)szOID_RSA_SHA256RSA;
    GetSystemTime(&st);
    SystemTimeToFileTime(&st, &ft);
    u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
    u.QuadPart -= 2ULL * 3600 * 10000000;                      /* NotBefore two hours ago (clock skew) */
    ft.dwLowDateTime = u.LowPart; ft.dwHighDateTime = u.HighPart;
    FileTimeToSystemTime(&ft, &st);
    u.QuadPart += (2ULL * 3600 + (idx == 2 ? (ULONGLONG)APPX_EXPIRED_SIGNER_SECONDS : 8760ULL * 3600)) * 10000000;   /* one year; certificate 2: a few seconds (the expired signer row) */
    ft.dwLowDateTime = u.LowPart; ft.dwHighDateTime = u.HighPart;
    FileTimeToSystemTime(&ft, &en);
    usage.cUsageIdentifier = 1;
    usage.rgpszUsageIdentifier = (LPSTR *)&eku[idx];
    if (!CryptEncodeObjectEx(X509_ASN_ENCODING, X509_ENHANCED_KEY_USAGE, &usage, CRYPT_ENCODE_ALLOC_FLAG, NULL, &ekuBlob.pbData, &ekuBlob.cbData)) { trace("cert: encode EKU failed: 0x%08lx\n", GetLastError()); goto out; }
    ku.cbData = 1; ku.pbData = &kub; ku.cUnusedBits = 7;
    if (!CryptEncodeObjectEx(X509_ASN_ENCODING, X509_KEY_USAGE, &ku, CRYPT_ENCODE_ALLOC_FLAG, NULL, &kuBlob.pbData, &kuBlob.cbData)) goto out;
    ext[0].pszObjId = (LPSTR)szOID_ENHANCED_KEY_USAGE; ext[0].fCritical = FALSE; ext[0].Value = ekuBlob;
    ext[1].pszObjId = (LPSTR)szOID_KEY_USAGE; ext[1].fCritical = TRUE; ext[1].Value = kuBlob;
    exts.cExtension = 2; exts.rgExtension = ext;
    g_cert[idx] = CertCreateSelfSignCertificate(prov, &nameBlob, 0, &kpi, &alg, &st, &en, &exts);
    if (!g_cert[idx]) trace("cert: CertCreateSelfSignCertificate failed: 0x%08lx\n", GetLastError());
    if (g_cert[idx])
    {
        DWORD n = 20;
        CertGetCertificateContextProperty(g_cert[idx], CERT_HASH_PROP_ID, g_thumb[idx], &n);
        good = TRUE;
    }
out:
    if (ekuBlob.pbData) LocalFree(ekuBlob.pbData);
    if (kuBlob.pbData) LocalFree(kuBlob.pbData);
    free(nameBlob.pbData);
    return good;
}

BOOL AppxTrust(int idx, const WCHAR *store)
{
    int which = !lstrcmpW(store, L"Root") ? 0 : 1;
    HCERTSTORE s;
    BOOL good;
    if (!g_cert[idx]) return FALSE;
    s = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_LOCAL_MACHINE, store);
    if (!s) return FALSE;
    good = CertAddCertificateContextToStore(s, g_cert[idx], CERT_STORE_ADD_REPLACE_EXISTING, NULL);
    CertCloseStore(s, 0);
    if (good) g_trusted[idx][which] = TRUE;
    return good;
}

static void untrust_store(int idx, const WCHAR *store, int which)
{
    HCERTSTORE s;
    PCCERT_CONTEXT c;
    CRYPT_HASH_BLOB hb;
    if (!g_trusted[idx][which]) return;
    s = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_LOCAL_MACHINE, store);
    if (!s) return;
    hb.cbData = 20; hb.pbData = g_thumb[idx];
    while ((c = CertFindCertificateInStore(s, X509_ASN_ENCODING, 0, CERT_FIND_HASH, &hb, NULL)) != NULL)
        CertDeleteCertificateFromStore(c);
    CertCloseStore(s, 0);
    g_trusted[idx][which] = FALSE;
}

void AppxUntrust(int idx)
{
    untrust_store(idx, L"Root", 0);
    untrust_store(idx, L"TrustedPeople", 1);
}

void AppxCertCleanup(void)
{
    int i;
    for (i = 0; i < 3; i++)
    {
        AppxUntrust(i);
        if (g_cert[i]) { CertFreeCertificateContext(g_cert[i]); g_cert[i] = NULL; }
        if (g_certProv[i])
        {
            HCRYPTPROV p = 0;
            CryptReleaseContext(g_certProv[i], 0);
            g_certProv[i] = 0;
            CryptAcquireContextW(&p, g_container[i], MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET | CRYPT_MACHINE_KEYSET);
        }
    }
}
