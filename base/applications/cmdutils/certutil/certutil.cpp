/*
 * PROJECT:     ReactOS certutil
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     CertUtil commandline handling
 * COPYRIGHT:   Copyright 2020 Mark Jansen (mark.jansen@reactos.org)
 *
 * Note: Only -hashfile, -asn, -addstore, -delstore and -store are implemented for now, the rest is not present!
 */

#include "precomp.h"
#include <wincrypt.h>
#include <stdlib.h>

typedef struct
{
    DWORD Location;     /* system store location: local machine unless -user is given */
    BOOL Force;         /* -f */
} Options;

typedef struct
{
    LPCWSTR Name;
    BOOL (*pfn)(int argc, WCHAR **argv, const Options *Opt);
    int MinArgs;    /* arguments after the verb */
    int MaxArgs;
} Verb;

static BOOL hash_file_verb(int argc, WCHAR **argv, const Options *Opt)
{
    UNREFERENCED_PARAMETER(Opt);
    return hash_file(argv[0], argc > 1 ? argv[1] : NULL);
}

static BOOL asn_dump_verb(int argc, WCHAR **argv, const Options *Opt)
{
    UNREFERENCED_PARAMETER(argc);
    UNREFERENCED_PARAMETER(Opt);
    return asn_dump(argv[0]);
}

static BOOL add_store_verb(int argc, WCHAR **argv, const Options *Opt)
{
    UNREFERENCED_PARAMETER(argc);
    return add_store(argv[0], argv[1], Opt->Location, Opt->Force);
}

static BOOL del_store_verb(int argc, WCHAR **argv, const Options *Opt)
{
    UNREFERENCED_PARAMETER(argc);
    return del_store(argv[0], argv[1], Opt->Location);
}

static BOOL view_store_verb(int argc, WCHAR **argv, const Options *Opt)
{
    return view_store(argc > 0 ? argv[0] : NULL, argc > 1 ? argv[1] : NULL, Opt->Location);
}

Verb verbs[] = {
    { L"hashfile", hash_file_verb, 1, 2 },
    { L"asn", asn_dump_verb, 1, 1 },
    { L"addstore", add_store_verb, 2, 2 },
    { L"delstore", del_store_verb, 2, 2 },
    { L"store", view_store_verb, 0, 2 },
};

static void print_usage()
{
    ConPuts(StdOut, L"Usage: CertUtil [options] -verb [arguments]\n");
    ConPuts(StdOut, L"Verbs:\n");
    ConPuts(StdOut, L"  -hashfile           -- Display cryptographic hash over a file\n");
    ConPuts(StdOut, L"  -asn                -- Display ASN.1 encoding of a file\n");
    ConPuts(StdOut, L"  -addstore           -- Add a certificate to a store: -addstore StoreName InFile\n");
    ConPuts(StdOut, L"  -delstore           -- Delete a certificate from a store: -delstore StoreName CertId\n");
    ConPuts(StdOut, L"  -store              -- Display a store: -store [StoreName [CertId]]\n");
    ConPuts(StdOut, L"\n");
    ConPuts(StdOut, L"Options:\n");
    ConPuts(StdOut, L"  -user               -- Use the stores of the current user instead of the local machine\n");
    ConPuts(StdOut, L"  -f                  -- Replace a certificate that is already in the store\n");
    ConPuts(StdOut, L"\n");
    ConPuts(StdOut, L"CertId is the SHA1 hash, the serial number or the subject common name of a certificate.\n");
    ConPuts(StdOut, L"-delstore deletes nothing when CertId matches more than one certificate; give the SHA1 hash then.\n");
    ConPuts(StdOut, L"\n");
    ConPuts(StdOut, L"CertUtil -?           -- Display a list of all verbs\n");
    ConPuts(StdOut, L"CertUtil -hashfile -? -- Display help text for the 'hashfile' verb\n");
}


Verb* MatchVerb(LPCWSTR arg)
{
    if (arg[0] != '-' && arg[0] != '/')
        return NULL;

    for (size_t n = 0; n < RTL_NUMBER_OF(verbs); ++n)
    {
        if (!_wcsicmp(verbs[n].Name, arg + 1))
        {
            return verbs + n;
        }
    }

    return NULL;
}

static BOOL MatchOption(LPCWSTR arg, Options *Opt)
{
    if (arg[0] != '-' && arg[0] != '/')
        return FALSE;

    if (!_wcsicmp(arg + 1, L"user"))
    {
        Opt->Location = CERT_SYSTEM_STORE_CURRENT_USER;
        return TRUE;
    }
    if (!_wcsicmp(arg + 1, L"f"))
    {
        Opt->Force = TRUE;
        return TRUE;
    }
    return FALSE;
}

int wmain(int argc, WCHAR *argv[])
{
    int n;
    Options Opt = { CERT_SYSTEM_STORE_LOCAL_MACHINE, FALSE };

    /* Initialize the Console Standard Streams */
    ConInitStdStreams();

    if (argc == 1) /* i.e. no commandline arguments given */
    {
        print_usage();
        return EXIT_SUCCESS;
    }

    for (n = 1; n < argc; ++n)
    {
        if (!_wcsicmp(argv[n], L"-?"))
        {
            print_usage();
            return EXIT_SUCCESS;
        }

        if (MatchOption(argv[n], &Opt))
            continue;

        Verb* verb = MatchVerb(argv[n]);

        if (verb)
        {
            int nargs = argc - n - 1;

            if (nargs > 0 && !_wcsicmp(argv[n+1], L"-?"))
            {
                print_usage();
                return EXIT_SUCCESS;
            }

            if (nargs < verb->MinArgs || nargs > verb->MaxArgs)
            {
                ConPrintf(StdOut, L"CertUtil: -%s expected %d to %d argument(s), got %d\n",
                          verb->Name, verb->MinArgs, verb->MaxArgs, nargs);
                return EXIT_FAILURE;
            }

            if (!verb->pfn(nargs, argv + n + 1, &Opt))
            {
                /* The verb prints the failure */
                return EXIT_FAILURE;
            }

            ConPrintf(StdOut, L"CertUtil: -%s command completed successfully\n", verb->Name);
            return EXIT_SUCCESS;
        }
        else
        {
            ConPrintf(StdOut, L"CertUtil: Unknown verb: %s\n", argv[n]);
            return EXIT_FAILURE;
        }
    }

    print_usage();
    return EXIT_SUCCESS;
}
