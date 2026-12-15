/*
 * PROJECT:     NitroOS
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Reader of app packages (.appx, .msix): the zip container and the block map
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef APPXPKG_H
#define APPXPKG_H

/* limits on what is read into memory */
#define MAX_DIRECTORY_SIZE  (64 * 1024 * 1024)
#define MAX_ENTRIES         (1024 * 1024)
#define MAX_SIGNATURE_SIZE  (4 * 1024 * 1024)
#define MAX_PART_SIZE       ((ULONGLONG)256 * 1024 * 1024)
#define MAX_END_EXTRA       65536
#define MAX_HASH            64
#define CHUNK               (64 * 1024)

#define LOCAL_HEADER_SIZE   30
#define DIR_HEADER_SIZE     46
#define END_SIZE            22
#define END64_SIZE          56
#define LOCATOR_SIZE        20

static const char signature_name[] = "AppxSignature.p7x";
static const char content_types_name[] = "[Content_Types].xml";
static const char block_map_name[] = "AppxBlockMap.xml";
static const char code_integrity_name[] = "AppxMetadata/CodeIntegrity.cat";
static const char bundle_manifest_name[] = "AppxMetadata/AppxBundleManifest.xml";
static const char manifest_name[] = "AppxManifest.xml";

/* What reading one package may take into memory. Each value bounds what the library holds of the structure it names,
 * at every moment: the file table counts an array that grows at its old and its new size together (the copy of a
 * growth), so its peak stays within max_table_size. A value above the library's own ceiling (the default below) is
 * taken as that ceiling, 0 as the default.
 * Besides these structures a reader holds working memory whose size is fixed or follows from them, never more than:
 * per part read two 64 KB buffers and zlib's inflate state; the bytes of AppxBlockMap.xml or of [Content_Types].xml
 * while one of them is walked (each within max_block_map_size, one at a time) and the content-type list made from the
 * latter (a small multiple of its size: every entry is at least the XML that names it); one pointer per entry for the
 * name checks; while the table is bound to the entries one byte and one pointer per file and 128 KB, and a copy of
 * the table's names for the duplicate check; while the manifest is read its bytes and its text (twice
 * max_manifest_size). */
struct appxpkg_limits
{
    DWORD max_directory_size;   /* central directory bytes held (default and ceiling MAX_DIRECTORY_SIZE) */
    DWORD max_entries;          /* zip entries (default and ceiling MAX_ENTRIES) */
    DWORD max_block_map_size;   /* AppxBlockMap.xml bytes held (default and ceiling 16 MB) */
    DWORD max_manifest_size;    /* AppxManifest.xml bytes held (default and ceiling APPXPKG_MAX_MANIFEST_SIZE) */
    ULONGLONG max_table_size;   /* bytes of one file table: files, names and block hashes (default and ceiling 1 GB) */
};

#define APPXPKG_MAX_TABLE_SIZE  ((ULONGLONG)1024 * 1024 * 1024)

struct source
{
    HANDLE file;
    const BYTE *mem;
    ULONGLONG size;
};

struct entry
{
    const char *name;   /* inside the directory copy, not terminated */
    DWORD name_len;
    WORD flags;
    WORD method;
    DWORD crc;
    ULONGLONG csize;
    ULONGLONG usize;
    ULONGLONG offset;   /* of the local header */
    ULONGLONG data;     /* of the data, after the layout check */
    DWORD dir_pos;      /* of the directory entry */
};

struct package
{
    struct source src;
    BYTE *dir;
    DWORD dir_size;
    ULONGLONG dir_offset;
    struct entry *entries;
    DWORD count;
    /* end records */
    BOOL zip64;
    WORD end64_made, end64_needed;
    BYTE *end64_extra;
    DWORD end64_extra_len;
    DWORD locator_disk, locator_disks;
    BOOL count_marker, size_marker, offset_marker;
    BYTE *comment;
    WORD comment_len;
    BOOL trailing;      /* bytes follow the end record */
    /* parts */
    int signature, content_types, block_map, code_integrity, bundle_manifest, manifest;
    /* the block map's hash method: the digest algorithm of the package */
    ALG_ID map_alg;
    DWORD map_hash_len;
    /* what the open function was given (appxpkg_open_package_ex), with the defaults filled in */
    struct appxpkg_limits limits;
};

struct hasher
{
    HCRYPTPROV prov;
    HCRYPTHASH hash;
};

typedef BOOL (*part_sink)(void *context, const BYTE *data, DWORD len);

/* sets ERROR_BAD_FORMAT and returns FALSE */
BOOL appxpkg_bad_format(void);
/* ASCII lower case */
int appxpkg_fold(BYTE c);
BOOL appxpkg_read_at(const struct source *src, ULONGLONG offset, void *buffer, DWORD len);
/* reads the container of SRC and checks it and the block map's entry of the manifest */
BOOL appxpkg_open_package(struct package *pkg, const struct source *src);
/* appxpkg_open_package with the caller's LIMITS (NULL: the defaults); the package keeps them for appxpkg_read_table and
 * appxpkg_read_manifest. A package over a limit is refused as a bad format (ERROR_BAD_FORMAT), as one over the library's
 * own ceilings always was. */
BOOL appxpkg_open_package_ex(struct package *pkg, const struct source *src, const struct appxpkg_limits *limits);
void appxpkg_free_package(struct package *pkg);
BOOL appxpkg_read_part(const struct package *pkg, const struct entry *e, ULONGLONG limit, part_sink sink,
                       void *context);
BOOL appxpkg_hasher_start(struct hasher *h, ALG_ID alg);
BOOL appxpkg_hasher_add(struct hasher *h, const BYTE *data, DWORD len);
BOOL appxpkg_hasher_finish(struct hasher *h, BYTE *out, DWORD len);
void appxpkg_hasher_abort(struct hasher *h);

/* ---- what the deployment reads ----
 * The functions below answer APPXPKG_OK or the class of the refusal: one code per class, so that a caller (and a
 * test) knows which rule refused a package. */
#define APPXPKG_OK                      0
#define APPXPKG_E_NO_MEMORY             1
/* zip names of payload parts */
#define APPXPKG_E_NAME_ESCAPE           2   /* '%' not followed by two hexadecimal digits: not a part name (ignored if not listed) */
#define APPXPKG_E_NAME_ENCODING         3   /* an escape that decodes to bytes that are not UTF-8: refused */
#define APPXPKG_E_NAME_SEPARATOR        4   /* a literal '\', or '/' or '\' escaped (%2F, %5C): not a part name */
#define APPXPKG_E_NAME_CHARACTER        5   /* a literal byte or an escape that a part name does not have (space, control, unreserved
                                             * escaped, NUL escaped, ...): not a part name */
#define APPXPKG_E_NAME_RESERVED         6   /* a literal ! $ & ' ( ) * + , ; = : @ : refused, listed or not */
#define APPXPKG_E_NAME_RAW_ENCODING     7   /* the zip name itself is not UTF-8: the package is refused (0x80073CF0) */
/* file names (relative paths, '\'-separated) */
#define APPXPKG_E_PATH_LENGTH           10  /* more than APPXPKG_MAX_PATH units */
#define APPXPKG_E_PATH_ABSOLUTE         11  /* starts with '\' (also \\?\, \\.\ and UNC forms) */
#define APPXPKG_E_PATH_DRIVE            12  /* starts with a drive, "X:" */
#define APPXPKG_E_PATH_CONTROL          13  /* a character below U+0020 */
#define APPXPKG_E_PATH_STREAM           14  /* a ':' (a stream name) */
#define APPXPKG_E_PATH_RESERVED_CHAR    15  /* one of < > " | ? * or '/' */
#define APPXPKG_E_PATH_ENCODING         16  /* a surrogate that is not part of a pair */
#define APPXPKG_E_PATH_EMPTY_SEGMENT    17  /* an empty name, or two separators in a row, or one at the end */
#define APPXPKG_E_PATH_SEGMENT_LENGTH   18  /* a segment of more than APPXPKG_MAX_SEGMENT units */
#define APPXPKG_E_PATH_DOT_SEGMENT      19  /* a segment "." or ".." */
#define APPXPKG_E_PATH_TRAILING         20  /* a segment that ends with '.' or ' ' */
#define APPXPKG_E_PATH_DEVICE           21  /* a segment that names a DOS device (CON, NUL, COM1, LPT1.txt, ...) */

/* sets of file names */
#define APPXPKG_E_DUPLICATE_NAME        30  /* two names equal without case */
#define APPXPKG_E_FILE_IS_DIRECTORY     31  /* a name is also a directory of another ("a" and "a\b") */

/* the file table: the block map against the zip entries */
#define APPXPKG_E_CONTAINER             40  /* not a package the signature check would take (appxpkg_open_package) */
#define APPXPKG_E_BUNDLE                41  /* a bundle, not a package */
#define APPXPKG_E_BLOCK_MAP             42  /* the block map cannot be read */
#define APPXPKG_E_TABLE_ATTRIBUTE       43  /* a File without a Name, Size or LfhSize, or one that is not a number */
#define APPXPKG_E_TABLE_FOOTPRINT       44  /* a File named like a footprint part (signature, block map, ...) */
#define APPXPKG_E_TABLE_BLOCKS          45  /* the Blocks of a File do not cover its Size, or a Hash is wrong */
#define APPXPKG_E_TABLE_FILE_TOO_LARGE  46  /* a File larger than the caller allows */
#define APPXPKG_E_TABLE_NO_FILE         47  /* a zip entry (not a footprint part) without a File */
#define APPXPKG_E_TABLE_NO_ENTRY        48  /* a File without a zip entry */
#define APPXPKG_E_TABLE_SIZE            49  /* Size differs from the zip entry's size */
#define APPXPKG_E_TABLE_LFH_SIZE        50  /* LfhSize differs from the size of the entry's local header */
#define APPXPKG_E_TABLE_LIMIT           51  /* the file table would take more than the caller's max_table_size */
#define APPXPKG_E_NAME_OVERRIDE         52  /* a content-type Override names a zip entry whose name is not a part name */

/* the manifest (what stage 1 of the deployment installs: full-trust desktop applications) */
#define APPXPKG_E_MANIFEST_XML          60  /* not a document the reader takes, or larger than 16 MB */
#define APPXPKG_E_MANIFEST_ROOT         61  /* the root is not the Package of the Windows 10 manifest namespace */
#define APPXPKG_E_MANIFEST_IDENTITY     62  /* no Identity, two, or a Name, Publisher, Version, ResourceId or
                                             * ProcessorArchitecture that is not valid */
#define APPXPKG_E_MANIFEST_ARCHITECTURE 63  /* arm, arm64 or x86a64: nothing here runs them */
#define APPXPKG_E_MANIFEST_FRAMEWORK    64  /* a framework package */
#define APPXPKG_E_MANIFEST_RESOURCE_PACKAGE 65 /* a resource package */
#define APPXPKG_E_MANIFEST_PROPERTIES   66  /* no Properties, or no DisplayName, PublisherDisplayName or Logo */
#define APPXPKG_E_MANIFEST_DEVICE_FAMILY 67 /* no TargetDeviceFamily Windows.Desktop or Windows.Universal */
#define APPXPKG_E_MANIFEST_MIN_VERSION  68  /* the family's MinVersion is above the system's version */
#define APPXPKG_E_MANIFEST_DEPENDENCY   69  /* a PackageDependency or another dependency this system cannot meet */
#define APPXPKG_E_MANIFEST_APPLICATION  70  /* an Application without a valid Id or Executable, or a repeated Id */
#define APPXPKG_E_MANIFEST_UWP          71  /* an application that is not a full-trust desktop application */
#define APPXPKG_E_MANIFEST_APPCONTAINER 72  /* an application that runs in an app container */
#define APPXPKG_E_MANIFEST_EXECUTABLE   73  /* an Executable that fails the path rules or is not an .exe */
#define APPXPKG_E_MANIFEST_EXECUTABLE_MISSING 74 /* an Executable that is not a file of the package */
#define APPXPKG_E_MANIFEST_FULL_TRUST   75  /* a full-trust application without the runFullTrust capability */
#define APPXPKG_E_MANIFEST_PROTOCOL     76  /* a protocol name that is not a URI scheme */
#define APPXPKG_E_MANIFEST_PROTOCOL_RESERVED 77 /* a protocol of the system (http, file, ms-settings, ...) */
#define APPXPKG_E_MANIFEST_LIMIT        78  /* more applications, extensions, capabilities or characters than taken */
#define APPXPKG_E_MANIFEST_LOGO         79  /* a logo whose name fails the path rules */
#define APPXPKG_E_MANIFEST_EXTENSION    80  /* an extension without what its category needs (an alias name, ...) */
#define APPXPKG_E_MANIFEST_CAPABILITY   81  /* a capability not on the list this system handles (APPXPKG_CAP_*) */
#define APPXPKG_E_MANIFEST_EXTENSION_UNKNOWN 82 /* an extension category not on the list this system handles */
#define APPXPKG_E_MANIFEST_SERVICE      83  /* windows.service without a valid Name, StartupType, StartAccount or
                                             * Executable (a file of the package, an .exe) */
#define APPXPKG_E_MANIFEST_FIREWALL     84  /* windows.firewallRules: an Executable, Direction, IPProtocol, Profile or
                                             * port that is not valid */
#define APPXPKG_E_MANIFEST_SERVICE_CAPABILITY 85 /* windows.service in a package without the packagedServices
                                             * capability */
#define APPXPKG_E_MANIFEST_PUBLISHER_KEY 86 /* a key name of the Publisher string that is not a canonical one, an unquoted = in a value, a component without a key */

#define APPXPKG_MAX_PATH                2048
#define APPXPKG_MAX_SEGMENT             255

/* Decodes the zip name NAME (LEN bytes, an OPC part name without its leading '/') into the file name it stands for:
 * every %XX replaced by its byte, the bytes read as UTF-8 (no NUL), '/' made '\'. OUT receives the UTF-16 name and
 * a terminating NUL; it must hold LEN + 1 units. *OUT_LEN: the length without the NUL. The name is not checked
 * against the path rules here (appxpkg_check_path does that). */
DWORD appxpkg_part_to_path(const char *name, DWORD len, WCHAR *out, DWORD *out_len);

/* The rule for every file name of a package and every file a manifest names (PATH, LEN UTF-16 units, relative to
 * the package directory): a refusal refuses the whole package. Reads only the string: the service checks the
 * worker's names again with this function. */
DWORD appxpkg_check_path(const WCHAR *path, DWORD len);
/* TRUE for a scheme the system owns (the manifest reader's reserved list) or one that is not a scheme of 2 to 39 characters */
BOOL appxpkg_scheme_reserved(const WCHAR *scheme);

struct appxpkg_path
{
    const WCHAR *path;
    DWORD len;
};

/* The names of one package directory must stay apart on the file system: no two equal without case and no name
 * that is also a directory of another. Case is folded as the file system does: RtlUpcaseUnicodeChar on every
 * UTF-16 unit. *FIRST and *SECOND (optional) receive the indexes of a refused pair. Reads only the strings. */
DWORD appxpkg_check_unique(const struct appxpkg_path *paths, DWORD count, DWORD *first, DWORD *second);

/* A payload file: its name (NUL-terminated, '\'-separated), the sizes the block map gives and the zip entry it is */
struct appxpkg_file
{
    struct appxpkg_path name;
    ULONGLONG size;
    DWORD lfh_size;
    DWORD entry;            /* index in package.entries */
    DWORD first_block;      /* its block hashes: table.hashes + first_block * table.hash_len */
    DWORD blocks;           /* (size + 65535) / 65536 */
};

struct appxpkg_table
{
    struct appxpkg_file *files;
    DWORD count;
    ALG_ID alg;             /* the block map's hash method */
    DWORD hash_len;
    BYTE *hashes;
    WCHAR *names;
};

/* The largest file a table takes, whatever its caller allows: 2^40 bytes (2^24 blocks; sizes and block counts can
 * not overflow) */
#define APPXPKG_MAX_FILE_SIZE           ((ULONGLONG)1 << 40)

/* The file table of an open package (appxpkg_open_package): every File of the block map with its name, sizes and
 * block hashes, read by the same reader in the same pass that gives the signature check its answer. Every name passes
 * appxpkg_check_path and appxpkg_check_unique; every zip entry other than the footprint parts ([Content_Types].xml,
 * AppxBlockMap.xml, AppxSignature.p7x, AppxMetadata/CodeIntegrity.cat) is one File under its decoded name
 * (appxpkg_part_to_path) and every File one entry, with the same size and the size of the entry's local header.
 * MAX_FILE_SIZE: the largest Size taken (at most APPXPKG_MAX_FILE_SIZE). On success the caller frees the table with
 * appxpkg_free_table. */
DWORD appxpkg_read_table(const struct package *pkg, ULONGLONG max_file_size, struct appxpkg_table *table);
void appxpkg_free_table(struct appxpkg_table *table);
/* the file named PATH, compared as the file system does (appxpkg_check_unique), or NULL */
const struct appxpkg_file *appxpkg_find_file(const struct appxpkg_table *table, const WCHAR *path, DWORD len);

/* ---- the manifest ---- */
#define APPXPKG_MAX_MANIFEST_SIZE       (16 * 1024 * 1024)
#define APPXPKG_MAX_APPLICATIONS        100
#define APPXPKG_MAX_EXTENSIONS          1000
#define APPXPKG_MAX_CAPABILITIES        1000

/* UTF-8, not terminated, inside the manifest's buffer */
struct appxpkg_string
{
    const char *text;
    DWORD len;
};

#define APPXPKG_ARCH_NEUTRAL            0
#define APPXPKG_ARCH_X86                1
#define APPXPKG_ARCH_X64                2

/* application kinds (struct appxpkg_application.kind) */
#define APPXPKG_APP_FULL_TRUST          0   /* EntryPoint Windows.FullTrustApplication */
#define APPXPKG_APP_UWP                 2   /* any other EntryPoint: taken, never launchable, no link and no protocol */
#define APPXPKG_APP_WIN32               1   /* no EntryPoint: uap10:RuntimeBehavior win32App (TrustLevel mediumIL) */

struct appxpkg_application
{
    struct appxpkg_string id, executable, display_name;
    const struct appxpkg_file *file;    /* the Executable in the file table */
    DWORD kind;                         /* APPXPKG_APP_* */
    BOOL app_list_entry;                /* FALSE: VisualElements AppListEntry="none" */
};

#define APPXPKG_EXTENSION_OTHER         0   /* not used any more: an unknown category is refused */
#define APPXPKG_EXTENSION_PROTOCOL      1   /* name: the scheme, in lower case */
#define APPXPKG_EXTENSION_ALIAS         2   /* name: the alias, a file name ending in .exe; value: the extension's Executable (a
                                             * payload file of the package, empty when it is not usable: no alias file then) */
#define APPXPKG_EXTENSION_FILE_TYPES    3   /* name: the association's name */
#define APPXPKG_EXTENSION_FILE_TYPE     4   /* name: one file type of the association before it */
#define APPXPKG_EXTENSION_STARTUP_TASK  5   /* name: TaskId; flags: APPXPKG_EXT_ENABLED (recorded, never run) */
#define APPXPKG_EXTENSION_SERVICE       6   /* name: the service Name; value: its Executable; flags: APPXPKG_SVC_* */
#define APPXPKG_EXTENSION_FIREWALL_RULE 7   /* one per Rule, application = APPXPKG_PACKAGE_LEVEL; name: the rules'
                                             * Executable; flags: APPXPKG_FW_*; port_min/port_max: LocalPortMin/Max,
                                             * remote_min/remote_max: RemotePortMin/Max (0 and 65535 when absent) */

#define APPXPKG_PACKAGE_LEVEL           0xffffffff

#define APPXPKG_EXT_ENABLED             0x00000001
#define APPXPKG_SVC_START_AUTO          0x00000010
#define APPXPKG_SVC_START_MANUAL        0x00000020
#define APPXPKG_SVC_START_DISABLED      0x00000040
#define APPXPKG_SVC_LOCAL_SYSTEM        0x00000100
#define APPXPKG_SVC_LOCAL_SERVICE       0x00000200
#define APPXPKG_SVC_NETWORK_SERVICE     0x00000400
#define APPXPKG_FW_IN                   0x00001000
#define APPXPKG_FW_OUT                  0x00002000
#define APPXPKG_FW_TCP                  0x00004000
#define APPXPKG_FW_UDP                  0x00008000
#define APPXPKG_FW_DOMAIN               0x00010000
#define APPXPKG_FW_PRIVATE              0x00020000
#define APPXPKG_FW_PUBLIC               0x00040000

/* The service name rule, in one place: the manifest reader and the deployment service both use it. OUR RULE (what
 * Windows accepts is not measured: VERIFY ON ORACLE, row W37-05): 1 to 80 characters of [A-Za-z0-9._-], not
 * starting or ending with '.'. Give either the UTF-8 text A or the UTF-16 text W. */
#define APPXPKG_MAX_SERVICE_NAME        80
static __inline BOOL appxpkg_service_name_valid(const char *a, const WCHAR *w, DWORD len)
{
    DWORD i;

    if (!len || len > APPXPKG_MAX_SERVICE_NAME) return FALSE;
    if ((a ? (BYTE)a[len - 1] : w[len - 1]) == '.') return FALSE;       /* no trailing dot either (file system and registry treat it unevenly) */
    for (i = 0; i < len; i++)
    {
        DWORD c = a ? (BYTE)a[i] : w[i];

        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
              (c == '.' && i)))
            return FALSE;
    }
    return TRUE;
}

struct appxpkg_extension
{
    DWORD application;                  /* index in applications, or APPXPKG_PACKAGE_LEVEL */
    DWORD kind;
    struct appxpkg_string category, name;
    struct appxpkg_string value;        /* see the kinds */
    DWORD flags;                        /* see the kinds */
    WORD port_min, port_max;            /* APPXPKG_EXTENSION_FIREWALL_RULE: the local ports */
    WORD remote_min, remote_max;        /* APPXPKG_EXTENSION_FIREWALL_RULE: the remote ports */
};

/* capabilities (struct appxpkg_manifest.capability_set): the list this system handles; any other is refused */
#define APPXPKG_CAP_RUN_FULL_TRUST              0x0001  /* rescap */
#define APPXPKG_CAP_INTERNET_CLIENT             0x0002  /* foundation */
#define APPXPKG_CAP_INTERNET_CLIENT_SERVER      0x0004  /* foundation */
#define APPXPKG_CAP_PRIVATE_NETWORK             0x0008  /* foundation privateNetworkClientServer */
#define APPXPKG_CAP_UNVIRTUALIZED_RESOURCES     0x0010  /* rescap */
#define APPXPKG_CAP_LOCAL_SYSTEM_SERVICES       0x0020  /* rescap: only an elevated administrator installs it */
#define APPXPKG_CAP_PACKAGED_SERVICES           0x0040  /* rescap: only an elevated administrator installs it */
#define APPXPKG_CAP_ALL                         0x007f

struct appxpkg_manifest
{
    struct appxpkg_string name, publisher, resource_id;
    WORD version[4];
    DWORD architecture;
    struct appxpkg_string display_name, publisher_display_name, logo;
    WORD min_version[4];                /* of the target device family taken */
    BOOL full_trust_capability;         /* rescap:runFullTrust */
    DWORD capabilities;
    struct appxpkg_application *applications;
    DWORD application_count;
    struct appxpkg_extension *extensions;
    DWORD extension_count;
    char *data, *text;                  /* what the strings point into */
    DWORD capability_set;               /* APPXPKG_CAP_* */
    BOOL needs_elevation;               /* a service, firewall rules, or the localSystemServices / packagedServices
                                         * capability: only an elevated administrator installs the package */
};

/* Reads the manifest of an open package whose file table TABLE has been read: the elements stage 1 of the deployment
 * needs, and a refusal for what it cannot install (APPXPKG_E_MANIFEST_*). SYSTEM_VERSION: the version this system
 * reports to TargetDeviceFamily MinVersion. On success the caller frees it with appxpkg_free_manifest. */
DWORD appxpkg_read_manifest(const struct package *pkg, const struct appxpkg_table *table, const WORD system_version[4],
                            struct appxpkg_manifest *manifest);
/* the same on the manifest's bytes DATA (LEN bytes, changed in place and kept by MANIFEST until it is freed; the
 * caller frees DATA after appxpkg_free_manifest). Without TABLE, Executable is not looked up. */
DWORD appxpkg_parse_manifest(char *data, DWORD len, const struct appxpkg_table *table, const WORD system_version[4],
                             struct appxpkg_manifest *manifest);
void appxpkg_free_manifest(struct appxpkg_manifest *manifest);

/* The deployment's answer to a refusal STATUS of this library where Windows' answer is MEASURED, for an ELEVATED caller
 * or not: APPXPKG_E_MANIFEST_MIN_VERSION 0x80080204 (rows P08i, P08v), APPXPKG_E_MANIFEST_ARCHITECTURE 0x80073D19 /
 * elevated 0x80073D10 (P08e), APPXPKG_E_MANIFEST_DEPENDENCY 0x80073D19 / elevated 0x80073CF3 (P08j),
 * APPXPKG_E_MANIFEST_SERVICE_CAPABILITY 0x80080204 (M36-42 S2). S_OK for every other status: not measured, the caller
 * chooses (VERIFY ON ORACLE). */
HRESULT appxpkg_refusal_hresult(DWORD status, BOOL elevated);

#endif /* APPXPKG_H */
