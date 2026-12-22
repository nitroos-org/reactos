#pragma once

/* INCLUDES ******************************************************************/

#include <stdarg.h>

#include <windef.h>
#include <winbase.h>
#include <strsafe.h>

#include <conutils.h>


BOOL hash_file(LPCWSTR Filename, LPCWSTR Algorithm);
BOOL asn_dump(LPCWSTR Filename);
BOOL add_store(LPCWSTR StoreName, LPCWSTR Filename, DWORD Location, BOOL Force);
BOOL del_store(LPCWSTR StoreName, LPCWSTR CertId, DWORD Location);
BOOL view_store(LPCWSTR StoreName, LPCWSTR CertId, DWORD Location);
