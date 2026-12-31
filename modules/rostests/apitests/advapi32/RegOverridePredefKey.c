/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     RegOverridePredefKey keeps working after the caller closes the key it passed
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* not declared by our winreg.h */
LONG WINAPI RegOverridePredefKey(HKEY hKey, HKEY hNewHKey);

#define BASE_KEY L"Software\\RegOverridePredefKeyTest"
#define CLASSES_NAME L"RegOverridePredefKeyTest"
#define CLASSES_KEY L"Software\\Classes\\" CLASSES_NAME

static void CheckOpen(HKEY parent, const WCHAR *name, const char *what)
{
    HKEY key;
    LONG error = RegOpenKeyExW(parent, name, 0, KEY_READ, &key);

    ok(error == ERROR_SUCCESS, "%s, %S: got %ld\n", what, name, error);
    if (error == ERROR_SUCCESS)
        RegCloseKey(key);
}

/* A key opened through HKEY_CLASSES_ROOT shows the classes of the user and of the machine together */
static void Test_MergedClasses(void)
{
    HKEY key, merged;
    LONG error;

    error = RegCreateKeyExW(HKEY_CURRENT_USER, CLASSES_KEY L"\\User", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL);
    ok(error == ERROR_SUCCESS, "got %ld\n", error);
    if (error == ERROR_SUCCESS)
        RegCloseKey(key);
    error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, CLASSES_KEY L"\\Machine", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key,
                            NULL);
    ok(error == ERROR_SUCCESS, "got %ld\n", error);
    if (error == ERROR_SUCCESS)
        RegCloseKey(key);

    error = RegOpenKeyExW(HKEY_CLASSES_ROOT, CLASSES_NAME, 0, KEY_READ, &merged);
    ok(error == ERROR_SUCCESS, "got %ld\n", error);
    if (error == ERROR_SUCCESS)
    {
        CheckOpen(merged, L"User", "the key itself");
        CheckOpen(merged, L"Machine", "the key itself");

        error = RegOverridePredefKey(HKEY_CLASSES_ROOT, merged);
        ok(error == ERROR_SUCCESS, "got %ld\n", error);
        CheckOpen(HKEY_CLASSES_ROOT, L"User", "through the override");
        CheckOpen(HKEY_CLASSES_ROOT, L"Machine", "through the override");

        error = RegOverridePredefKey(HKEY_CLASSES_ROOT, NULL);
        ok(error == ERROR_SUCCESS, "got %ld\n", error);
        CheckOpen(HKEY_CLASSES_ROOT, CLASSES_NAME, "after the override");
        error = RegCloseKey(merged);
        ok(error == ERROR_SUCCESS, "got %ld\n", error);
    }

    RegDeleteKeyW(HKEY_CURRENT_USER, CLASSES_KEY L"\\User");
    error = RegDeleteKeyW(HKEY_CURRENT_USER, CLASSES_KEY);
    ok(error == ERROR_SUCCESS, "got %ld\n", error);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, CLASSES_KEY L"\\Machine");
    error = RegDeleteKeyW(HKEY_LOCAL_MACHINE, CLASSES_KEY);
    ok(error == ERROR_SUCCESS, "got %ld\n", error);
}

/* HKEY_USERS is overridden: nothing else in this process uses it while the test runs */
START_TEST(RegOverridePredefKey)
{
    HKEY base, target, other, key;
    DWORD value = 0x1234, data, size, type;
    LONG error;

    error = RegCreateKeyExW(HKEY_CURRENT_USER, BASE_KEY L"\\Target\\Marker", 0, NULL, 0, KEY_ALL_ACCESS, NULL,
                            &key, NULL);
    ok(error == ERROR_SUCCESS, "got %ld\n", error);
    if (error != ERROR_SUCCESS)
        return;
    error = RegSetValueExW(key, L"Value", 0, REG_DWORD, (const BYTE *)&value, sizeof(value));
    ok(error == ERROR_SUCCESS, "got %ld\n", error);
    RegCloseKey(key);

    error = RegCreateKeyExW(HKEY_CURRENT_USER, BASE_KEY, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &base, NULL);
    ok(error == ERROR_SUCCESS, "got %ld\n", error);
    error = RegOpenKeyExW(base, L"Target", 0, KEY_ALL_ACCESS, &target);
    ok(error == ERROR_SUCCESS, "got %ld\n", error);

    error = RegOverridePredefKey(HKEY_USERS, target);
    ok(error == ERROR_SUCCESS, "got %ld\n", error);
    error = RegCloseKey(target);
    ok(error == ERROR_SUCCESS, "got %ld\n", error);

    /* take the closed handle value again for another key */
    error = RegOpenKeyExW(HKEY_CURRENT_USER, L"Software", 0, KEY_READ, &other);
    ok(error == ERROR_SUCCESS, "got %ld\n", error);

    error = RegOpenKeyExW(HKEY_USERS, L"Marker", 0, KEY_READ, &key);
    ok(error == ERROR_SUCCESS, "got %ld\n", error);
    if (error == ERROR_SUCCESS)
    {
        size = sizeof(data);
        data = 0;
        error = RegQueryValueExW(key, L"Value", NULL, &type, (BYTE *)&data, &size);
        ok(error == ERROR_SUCCESS && data == value, "got %ld, %#lx\n", error, data);
        RegCloseKey(key);
    }

    /* replacing and removing the override leaves the caller's handles alone */
    error = RegOverridePredefKey(HKEY_USERS, base);
    ok(error == ERROR_SUCCESS, "got %ld\n", error);
    error = RegOverridePredefKey(HKEY_USERS, NULL);
    ok(error == ERROR_SUCCESS, "got %ld\n", error);

    size = sizeof(data);
    error = RegQueryValueExW(other, L"NoSuchValue", NULL, NULL, (BYTE *)&data, &size);
    ok(error == ERROR_FILE_NOT_FOUND, "got %ld\n", error);
    error = RegOpenKeyExW(base, L"Target\\Marker", 0, KEY_READ, &key);
    ok(error == ERROR_SUCCESS, "got %ld\n", error);
    if (error == ERROR_SUCCESS)
        RegCloseKey(key);

    error = RegOpenKeyExW(HKEY_USERS, L".DEFAULT", 0, KEY_READ, &key);
    ok(error == ERROR_SUCCESS, "got %ld\n", error);
    if (error == ERROR_SUCCESS)
        RegCloseKey(key);

    RegCloseKey(other);
    RegCloseKey(base);
    RegDeleteKeyW(HKEY_CURRENT_USER, BASE_KEY L"\\Target\\Marker");
    RegDeleteKeyW(HKEY_CURRENT_USER, BASE_KEY L"\\Target");
    error = RegDeleteKeyW(HKEY_CURRENT_USER, BASE_KEY);
    ok(error == ERROR_SUCCESS, "got %ld\n", error);

    Test_MergedClasses();
}
