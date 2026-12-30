/* Runs the test again in a child of this executable under page heap (GlobalFlag 0x02000000 in the image file
 * execution options of the executable): the receive buffers of rpcrt4 then end at a guard page, so a read past the data
 * faults. The flag is read when a process starts, so the options are as before again as soon as the child runs: a test
 * that is ended later leaves nothing behind. TRUE: the child ran, the caller returns. FALSE: this is that child, or no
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
    DWORD Flag = 0x02000000, Disposition, ExitCode = 1, OldType, OldSize;
    BYTE OldValue[256];
    LONG OldStatus;
    BOOL KeyCreated;
    SECURITY_ATTRIBUTES Inherit = { sizeof(Inherit), NULL, TRUE };
    HANDLE Wait[2];
    char Started[32];

    if (GetEnvironmentVariableA(PAGE_HEAP_ENV, Started, sizeof(Started)))
    {
        /* the child: say that it runs, once. A process that it starts finds no event here */
        Wait[0] = (HANDLE)(ULONG_PTR)strtoul(Started, NULL, 10);
        if (Wait[0])
        {
            SetEvent(Wait[0]);
            CloseHandle(Wait[0]);
            SetEnvironmentVariableA(PAGE_HEAP_ENV, "0");
        }
        return FALSE;
    }

    GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path));
    Base = wcsrchr(Path, L'\\');
    Base = Base ? Base + 1 : Path;
    wcscpy(KeyName, IFEO_ROOT);
    wcscat(KeyName, Base);
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, KeyName, 0, NULL, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &Key, &Disposition) != ERROR_SUCCESS)
    {
        skip("no page heap: the image file execution options cannot be written\n");
        return FALSE;
    }
    KeyCreated = (Disposition == REG_CREATED_NEW_KEY);
    OldSize = sizeof(OldValue);
    OldStatus = RegQueryValueExW(Key, L"GlobalFlag", NULL, &OldType, OldValue, &OldSize);
    Wait[0] = CreateEventW(&Inherit, TRUE, FALSE, NULL);
    if ((OldStatus != ERROR_SUCCESS && OldStatus != ERROR_FILE_NOT_FOUND) || !Wait[0] ||
        RegSetValueExW(Key, L"GlobalFlag", 0, REG_DWORD, (PBYTE)&Flag, sizeof(Flag)) != ERROR_SUCCESS)
    {
        if (Wait[0])
            CloseHandle(Wait[0]);
        RegCloseKey(Key);
        if (KeyCreated)
            RegDeleteKeyW(HKEY_LOCAL_MACHINE, KeyName);
        skip("no page heap: GlobalFlag cannot be set\n");
        return FALSE;
    }

    sprintf(Started, "%lu", (ULONG)(ULONG_PTR)Wait[0]);
    SetEnvironmentVariableA(PAGE_HEAP_ENV, Started);
    sprintf(CommandLine, "\"%ls\" %s", Path, TestName);
    Pi.hProcess = NULL;
    if (CreateProcessA(NULL, CommandLine, NULL, NULL, TRUE, 0, NULL, NULL, &Si, &Pi))
    {
        Wait[1] = Pi.hProcess;
        WaitForMultipleObjects(2, Wait, FALSE, 30000);
    }
    SetEnvironmentVariableA(PAGE_HEAP_ENV, NULL);

    if (OldStatus == ERROR_SUCCESS)
        RegSetValueExW(Key, L"GlobalFlag", 0, OldType, OldValue, OldSize);
    else
        RegDeleteValueW(Key, L"GlobalFlag");
    RegCloseKey(Key);
    if (KeyCreated)
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, KeyName);

    if (Pi.hProcess)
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
    CloseHandle(Wait[0]);

    ok(ExitCode == 0, "%s under page heap: exit code %lx\n", TestName, ExitCode);
    return TRUE;
}
