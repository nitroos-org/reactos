/*
 * PROJECT:     NitroOS update engine (verification core)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Portable core: strict JSON, SHA-256, RSA-3072 PKCS#1 v1.5 verification, the metadata
 *              rules (root chain, channel, release, blobs) and release path rules.
 *              No operating system headers: the same sources build on the Linux host for fuzzing.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#ifndef NU_CORE_H
#define NU_CORE_H

#include <stddef.h>
#include <stdint.h>

/* Result codes. The names are the text printed by the reference verifiers ("FAIL:<name>"). */
enum nu_code
{
    NU_OK = 0,
    NU_E_MISSING,
    NU_E_TOO_BIG,
    NU_E_BAD_JSON,
    NU_E_ROOT_VERSION,
    NU_E_ROOT_KEYID,
    NU_E_ROOT_KEYSIZE,
    NU_E_ROOT_CHAIN_SIG,
    NU_E_ROOT_SELF_SIG,
    NU_E_ROOT_ROLLBACK,
    NU_E_ROOT_EXPIRED,
    NU_E_BAD_SIG,
    NU_E_CHANNEL_MISMATCH,
    NU_E_CHANNEL_EXPIRED,
    NU_E_CLOCK_FUTURE,
    NU_E_CLOCK_BACK,
    NU_E_STALE_CHANNEL,
    NU_E_HASH_MISMATCH,
    NU_E_SEQ_MISMATCH,
    NU_E_REVOKED,
    NU_E_BELOW_MIN,
    NU_E_RELEASE_OLDER,
    NU_E_BASE_TOO_OLD,
    NU_E_BLOB_SIZE,
    NU_E_BLOB_HASH,
    NU_E_FILE_SIZE,
    NU_E_FILE_HASH,
    NU_E_BAD_DEST,
    NU_E_BOOT_CRITICAL,
    NU_E_INSECURE_URL,
    NU_E_ROOT_CHAIN_LONG,
    NU_E_BOOT_LIST,
    NU_E_DIR_REFUSED,
    NU_E_CONFIG_CLASS,
    NU_E_HELD,
    NU_E_PENDING,
    NU_E_FS,
    NU_E_NOSPACE,
    NU_E_JOURNAL,
    NU_E_STORE,
    NU_E_RACE,
    NU_E_NOTHING,
    NU_E_NOMEM,
    NU_E_UNREACHABLE,           /* a mirror did not answer (transport failure or an unexpected status): not the same as NU_E_MISSING */
    NU_E_STALE_RECORD,          /* the installed record belongs to an earlier installation */
    NU_E_FORMAT,                /* the journal or a record is of another format than this program reads: left as it is */
    NU_E_REGISTRY_OPS,          /* a plan of a release that lists registry operations */
    NU_E_ROOT_SPEC,             /* a signed document of a format this program does not read (its spec is not 1): one code per document */
    NU_E_CHANNEL_SPEC,
    NU_E_RELEASE_SPEC,
    NU_E_COUNT
};

const char *nu_code_name(int code);

/* Size limits (bytes). Root and channel files are small; the release file lists every installed file. */
#define NU_MAX_META_SMALL   (1u << 20)      /* root.json, channel.json, signature files */
#define NU_MAX_DEST         400                     /* longest destination path (the system view builds paths of this length) */
#define NU_MAX_META_RELEASE (16u << 20)     /* release.json */
#define NU_MAX_FILE         (512u << 20)    /* largest file a release may install */
#define NU_MAX_BLOB         (NU_MAX_FILE + (1u << 20))  /* its compressed form, which can be a little larger */

/* ---- JSON (strict: no duplicate keys, no BOM, no comments, integers only, depth and node limits) ---- */
typedef struct nu_jv nu_jv;
typedef struct nu_json_doc nu_json_doc;
enum { NU_J_NULL = 1, NU_J_BOOL, NU_J_INT, NU_J_STR, NU_J_ARR, NU_J_OBJ };

struct nu_jv
{
    int         type;
    int64_t     num;        /* NU_J_INT value, NU_J_BOOL 0/1 */
    const char *str;        /* NU_J_STR: NUL terminated UTF-8 (may not contain NUL inside) */
    size_t      len;        /* NU_J_STR length */
    size_t      count;      /* NU_J_ARR / NU_J_OBJ element count */
    nu_jv      *items;      /* elements */
    const char **keys;      /* NU_J_OBJ: key of items[i] */
};

#define NU_JSON_MAX_DEPTH 24
#define NU_JSON_MAX_NODES 400000

int nu_json_parse(const uint8_t *buf, size_t len, nu_json_doc **doc);
const nu_jv *nu_json_root(const nu_json_doc *doc);
void nu_json_free(nu_json_doc *doc);
const nu_jv *nu_jget(const nu_jv *obj, const char *key);   /* NULL if absent or obj is not an object */
const char *nu_jstr(const nu_jv *v);                        /* NULL unless v is a string */

/* ---- hashes and keys ---- */
typedef struct nu_sha256 { uint32_t opaque[40]; } nu_sha256;   /* sized for mbedtls_sha256_context */
void nu_sha256_init(nu_sha256 *c);
void nu_sha256_update(nu_sha256 *c, const void *data, size_t n);
void nu_sha256_final(nu_sha256 *c, uint8_t out[32]);
void nu_sha256_buf(const void *data, size_t n, uint8_t out[32]);
void nu_hex(const uint8_t *in, size_t n, char *out);          /* lower case, NUL terminated: out needs 2n+1 */
int nu_unhex(const char *s, uint8_t *out, size_t n);          /* exactly 2n lower-case hex digits; 1 on success */

int nu_b64_decode(const char *s, size_t n, uint8_t *out, size_t cap, size_t *outlen);   /* strict, padded, no whitespace */

typedef struct nu_rsa_key nu_rsa_key;
/* PEM "PUBLIC KEY" text -> DER bytes (malloc). */
int nu_pem_to_der(const char *pem, size_t n, uint8_t **der, size_t *derlen);
/* DER SubjectPublicKeyInfo -> key. NU_E_ROOT_KEYSIZE unless rsaEncryption, modulus exactly 3072 bits, e = 65537. */
int nu_rsa_key_load(const uint8_t *der, size_t len, nu_rsa_key **key);
void nu_rsa_key_free(nu_rsa_key *key);
/* 1 if sig is a valid RSASSA-PKCS1-v1_5 SHA-256 signature over a message with this digest. */
int nu_rsa_verify_sha256(const nu_rsa_key *key, const uint8_t digest[32], const uint8_t *sig, size_t siglen);

/* "YYYY-MM-DDTHH:MM:SSZ" (exactly) -> seconds since 1970-01-01 UTC. 1 on success. */
int nu_parse_ts(const char *s, int64_t *epoch);

/* ---- root, channel, release ---- */
typedef struct nu_root nu_root;
typedef struct nu_release nu_release;

typedef struct nu_file
{
    const char *dest;           /* '/' separated, relative to the system directory, validated */
    uint8_t     sha256[32];
    uint64_t    size;
    uint8_t     blob_sha256[32];
    uint64_t    blob_size;
    int         boot_critical;  /* signed class field */
    int         is_config;      /* signed class "config": a file users edit (never executable, never boot-critical) */
    char        attrs[5];
} nu_file;

struct nu_release
{
    nu_json_doc *doc;
    char        *os_version;
    char        *build_id;
    int64_t      seq;
    int64_t      min_base_seq;
    int          requires_reinstall;
    size_t       nfiles;
    nu_file     *files;
    size_t       nregops;
    char        *engine_version;
};

/* Fetches origin-relative path (e.g. "channels/test.json" or "channels/test.json.sig"); the data is malloc'ed.
 * Returns NU_OK, NU_E_MISSING or NU_E_TOO_BIG (more than maxlen bytes). */
typedef struct nu_source
{
    int (*fetch)(void *ctx, const char *relpath, size_t maxlen, uint8_t **data, size_t *len);
    void *ctx;
} nu_source;

#define NU_STATE_MAX_CHANNELS 8

/* the rollback floor of one channel */
typedef struct nu_chan_floor
{
    char    name[33];
    int64_t seq;
    int     has_signed_at;
    int64_t signed_at;          /* epoch */
} nu_chan_floor;

typedef struct nu_state
{
    int64_t last_root_version;
    int64_t installed_seq;
    /* the floors of a state written before floors were kept per channel: they apply to a channel that has no entry of its own, and move into
     * the entry of the first channel that is saved */
    int64_t last_channel_seq;
    int     has_last_signed_at;
    int64_t last_signed_at;     /* epoch */
    unsigned nch;
    nu_chan_floor ch[NU_STATE_MAX_CHANNELS];
} nu_state;

/* the floor that applies to channel: its own entry, else the old single floor, else none (seq 0, no time) */
void nu_state_floor(const nu_state *st, const char *channel, int64_t *seq, int *has_signed_at, int64_t *signed_at);
/* raises (never lowers) the floor of channel; a channel without an entry gets one that starts from the old single floor, which is then dropped.
 * NU_E_TOO_BIG when the table is full. */
int nu_state_raise(nu_state *st, const char *channel, int64_t seq, int64_t signed_at);

int nu_state_parse(const uint8_t *buf, size_t len, nu_state *st);   /* state.json */
int nu_state_format(const nu_state *st, char *out, size_t cap);       /* the text nu_state_parse reads back; NU_E_TOO_BIG when it does not fit */

typedef struct nu_verified
{
    int64_t      root_version;      /* version of the final root of the chain */
    int64_t      channel_seq;
    int64_t      signed_at;
    int          http_allowed;      /* the verified root allows plain http mirrors (test roots only) */
    nu_release  *release;           /* parsed, structurally valid, NOT blob verified */
    uint8_t     *release_bytes;     /* exact signed bytes */
    size_t       release_len;
    nu_root     *root;              /* final root (mirror list, min_engine) */
    size_t       nroots;            /* roots after the pinned one that the chain walk accepted */
    uint8_t    **root_bytes;        /* ... and their exact bytes, in order, for the caller to persist */
    size_t      *root_len;
    int64_t      need_base;         /* with NU_E_BASE_TOO_OLD: the release whose image has to be installed first */
} nu_verified;

/* ---- the persisted root chain ---- */
/* The root files (and their signature files) that the last verified walk read below "root/", kept so that a mirror that stops serving them does not turn the
 * version floor in state.json into a refusal. It is a cache and nothing else: a walk that uses it is the same walk, from the pinned root, with the same
 * signature checks as one that reads the mirror, and the cache is asked only for a path that the mirror does not have. A file that does not walk is
 * ignored, never accepted. A build without a pinned root never reads it. */
typedef struct nu_rootcache
{
    size_t    n;
    char    **path;                 /* "root/N.root.json" and "root/N.root.json.sig" */
    uint8_t **data;
    size_t   *len;
} nu_rootcache;

void nu_rootcache_free(nu_rootcache *c);
/* rootchain.json: NU_E_BAD_JSON when it is not the text nu_rootcache_format writes (a limit on the number of files, only paths of the form above) */
int nu_rootcache_parse(const uint8_t *buf, size_t len, nu_rootcache *c);
int nu_rootcache_format(const nu_rootcache *c, uint8_t **out, size_t *outlen);      /* malloc'ed */
int nu_rootcache_equal(const nu_rootcache *a, const nu_rootcache *b);               /* same paths and bytes, in any order */

/* A source for nu_verify_metadata: asks base; what it gets below "root/" is recorded in rec; where base answers NU_E_MISSING for a path of "root/" that
 * cache has, it answers from the cache (and sets used). cache may be NULL. */
typedef struct nu_chainsrc
{
    nu_source           pub;        /* hand this to nu_verify_metadata */
    nu_source           base;
    const nu_rootcache *cache;
    nu_rootcache        rec;
    int                 used;
} nu_chainsrc;
void nu_chainsrc_init(nu_chainsrc *s, const nu_source *base, const nu_rootcache *cache);
void nu_chainsrc_free(nu_chainsrc *s);

/* Verifies, in this order: the root chain, the channel, the release and the structure of the release. Writes nothing. */
int nu_verify_metadata(const nu_source *src, const uint8_t *pinned_root, size_t pinned_len,
                       const nu_state *st, const char *channel, int64_t now, nu_verified *out);
void nu_verified_free(nu_verified *v);
/* release.json as text: NU_OK and the parsed release (nu_release_free), or what is wrong with it. The signature is not looked at. */
int nu_release_parse(const uint8_t *buf, size_t len, nu_release **out);
void nu_release_free(nu_release *rel);

/* Verify one blob in memory against its signed entry: size, SHA-256 of the compressed bytes, bounded inflate
 * (never more than f->size bytes), size and SHA-256 of the file. If sink is not NULL it receives the file bytes in order
 * (only called while everything so far is consistent; the caller must still discard the output on a failure code). */
typedef int (*nu_sink_fn)(void *ctx, const uint8_t *data, size_t n);
int nu_verify_blob(const nu_file *f, const uint8_t *blob, size_t bloblen, nu_sink_fn sink, void *ctx);

/* Path rules for a release destination (relative to the system directory). NU_OK or NU_E_BAD_DEST. */
int nu_dest_check(const char *dest);
/* Mirror URL rule: https always; http only when allow_http (a root that says so). NU_OK or NU_E_INSECURE_URL. */
int nu_url_check(const char *url, int allow_http);

/* ---- root accessors ---- */
/* the mirrors a root file names, as copies (the caller frees each string and the array). The file is parsed, not verified: it is the pinned root. */
int nu_root_file_mirrors(const uint8_t *buf, size_t len, char ***list, size_t *n);
size_t nu_root_mirrors(const nu_root *r, const char *const **list);
const char *nu_root_min_engine(const nu_root *r);
/* Does this root (the pinned root file) permit plain http mirrors? Only if it carries allow_insecure_transport AND every key id in it
 * is one of the given test key ids (an installed engine passes none, so it never allows http). 0 if the file does not parse. */
int nu_root_allows_http(const uint8_t *root, size_t len, const char *const *test_ids, size_t ntest);

/* ---- delta planning ---- */
typedef struct nu_host
{
    /* SHA-256 of the installed file dest; *exists = 0 when there is none. Returns 0 on success, 1 on an I/O failure,
     * 2 when the path leaves the system directory (a reparse point on the way, or a directory in place of the file). */
    int (*file_hash)(void *ctx, const char *dest, uint8_t out[32], int *exists);
    /* 1 if the file at dest is loaded before the update engine can run (boot-start driver image, boot loader files):
     * decided by the engine from the installed system, never from the signed class. 2 when that cannot be decided (the list of
     * boot drivers could not be read completely): the plan is refused with NU_E_BOOT_LIST. May be NULL. */
    int (*is_boot_critical)(void *ctx, const char *dest);
    /* The installed release record of dest: 0 = no record for this file or no record at all; 1 = out is the SHA-256 of what a release put there;
     * 2 = the file was left as it was (not the release's bytes), out is the SHA-256 the release has for it. May be NULL (every record unknown). */
    int (*recorded_hash)(void *ctx, const char *dest, uint8_t out[32]);
    /* 0 when dest is to be installed; else 1 + the index (nu_component_id) of a component recorded as not installed that holds dest: such a
     * file is not added while it is absent. May be NULL. */
    int (*is_left_out)(void *ctx, const char *dest);
    void *ctx;
} nu_host;

typedef struct nu_plan
{
    size_t           nchange;
    const nu_file  **change;        /* files that differ from the installed ones, or are new, in release order */
    size_t           nsame;
    size_t           nkept;
    const nu_file  **kept;          /* config files edited locally: left alone, reported as "kept, locally changed" */
    size_t           nabsent;
    size_t           nleft;         /* files of components that are not installed and are not there: not added */
    uint32_t         left_mask;     /* bit i: one of them belongs to nu_component_id(i) */
    const nu_file  **absent;        /* boot-critical files of the release that this installation does not have and does not register: left out */
    size_t           nforeign;
    const nu_file  **foreign;       /* boot-critical files that differ from the release and are left as they are (see nu_plan_delta) */
} nu_plan;

/* The directories a release may change or add files in (one table, see SPEC.md: widening it is a spec change). dest is the path relative
 * to the system directory; NU_OK or NU_E_DIR_REFUSED (the same convention as nu_dest_check). */
int nu_dest_dir_check(const char *dest);
typedef struct nu_dir_rule { const char *dir; unsigned max_below; } nu_dir_rule;   /* files at most max_below components below dir */
extern const nu_dir_rule nu_dir_allow[];                                           /* terminated by dir == NULL */

/* 1 if any extension of the name is that of a file that is run, loaded or interpreted: such a file can never be class config. */
int nu_dest_is_executable_ext(const char *dest);
/* 1 if dest is one of the exact files a release may mark class config. */
int nu_dest_config_allowed(const char *dest);

/* Which changed files this engine version must never replace: by the signed class, by the built-in list, or by the host. */
int nu_dest_is_boot_critical_builtin(const char *dest);

/* 1 when setup installs a file of the release that has the digest h under the name dest: the kernel and the HAL chosen for a machine are installed
 * under the names ntoskrnl.exe and hal.dll. */
int nu_release_has_variant(const nu_release *rel, const char *dest, const uint8_t h[32]);
/* ---- the components Setup can leave out ---- */
const char *nu_component_id(size_t i);                  /* NULL past the last */
const char *nu_component_files(size_t i);               /* patterns with '/', separated by blanks */
int nu_component_has(size_t i, const char *dest);       /* 1 when dest matches one of them (no case) */

/* Computes the files to fetch/replace. A release is made from the whole install media, so it lists boot-critical files that setup did not install
 * here (other HALs, the other kernel, drivers it did not need): those are left out (never one that every installation has), and an installed kernel or HAL that equals the
 * release's variant of it counts as unchanged. NU_E_BOOT_CRITICAL (nothing planned) if any other boot-critical file differs: none is ever replaced. */
int nu_plan_delta(const nu_release *rel, const nu_host *host, nu_plan *plan, const char **offender);
void nu_plan_free(nu_plan *plan);

#endif
