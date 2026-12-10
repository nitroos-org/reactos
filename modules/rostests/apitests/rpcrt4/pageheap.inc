/* Runs the test again in a child of this executable under page heap (GlobalFlag 0x02000000 in the image file
 * execution options of the executable, removed again afterwards): the receive buffers of rpcrt4 then end at a guard
 * page, so a read past the data faults. TRUE: the child ran, the caller returns. FALSE: this is that child, or no
 * option could be set, and the rows run here. */
#define PAGE_HEAP_ENV "RPCRT4_APITEST_PAGEHEAP"
#define IFEO_ROOT L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options\\"

static BOOL RunUnderPageHeap(const char *TestName)
{
    WCHAR Path[MAX_PATH], KeyName[MAX_PATH + 100], *Base;
    char CommandLine[MAX_PATH + 100];
    STARTUPINFOA Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    HKEY Key;
    DWORD Flag = 0x02000000, Disposition, ExitCode = 1;
    BOOL KeyCreated;

    if (GetEnvironmentVariableA(PAGE_HEAP_ENV, NULL, 0))
        return FALSE;

    GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path));
    Base = wcsrchr(Path, L'\\');
    Base = Base ? Base + 1 : Path;
    wcscpy(KeyName, IFEO_ROOT);
    wcscat(KeyName, Base);
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, KeyName, 0, NULL, 0, KEY_SET_VALUE, NULL, &Key, &Disposition) != ERROR_SUCCESS)
    {
        skip("no page heap: the image file execution options cannot be written\n");
        return FALSE;
    }
    KeyCreated = (Disposition == REG_CREATED_NEW_KEY);
    if (RegSetValueExW(Key, L"GlobalFlag", 0, REG_DWORD, (PBYTE)&Flag, sizeof(Flag)) != ERROR_SUCCESS)
    {
        RegCloseKey(Key);
        if (KeyCreated)
            RegDeleteKeyW(HKEY_LOCAL_MACHINE, KeyName);
        skip("no page heap: GlobalFlag cannot be set\n");
        return FALSE;
    }

    SetEnvironmentVariableA(PAGE_HEAP_ENV, "1");
    sprintf(CommandLine, "\"%ls\" %s", Path, TestName);
    if (CreateProcessA(NULL, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi))
    {
        if (WaitForSingleObject(Pi.hProcess, 180000) != WAIT_OBJECT_0)
        {
            TerminateProcess(Pi.hProcess, 99);
            WaitForSingleObject(Pi.hProcess, 10000);
        }
        GetExitCodeProcess(Pi.hProcess, &ExitCode);
        CloseHandle(Pi.hProcess);
        CloseHandle(Pi.hThread);
    }
    SetEnvironmentVariableA(PAGE_HEAP_ENV, NULL);

    RegDeleteValueW(Key, L"GlobalFlag");
    RegCloseKey(Key);
    if (KeyCreated)
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, KeyName);

    ok(ExitCode == 0, "%s under page heap: exit code %lx\n", TestName, ExitCode);
    return TRUE;
}
