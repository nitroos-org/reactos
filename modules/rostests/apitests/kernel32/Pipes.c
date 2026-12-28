/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for pipe (CORE-17376)
 * COPYRIGHT:   Copyright 2024 Simone Mario Lombardo <me@simonelombardo.com>
 *              Copyright 2024 Julen Urizar Compains <julenuri@hotmail.com>
 */

#include "precomp.h"

static PCWSTR g_PipeName = L"\\\\.\\pipe\\rostest_pipe";

#define MINBUFFERSIZE 1
#define MAXBUFFERSIZE 255
#define TEST_MESSAGE "Test"
#define TEST_MESSAGE_SIZE (sizeof(TEST_MESSAGE) - sizeof(ANSI_NULL))

static DWORD g_dwReadBufferSize;

DWORD WINAPI PipeWriter(_In_ PVOID Param)
{
    HANDLE hPipe = (HANDLE)Param;
    DWORD cbWritten = 0;
    BOOL Success = WriteFile(hPipe, TEST_MESSAGE, TEST_MESSAGE_SIZE, &cbWritten, NULL);

    ok(Success, "WriteFile() failed, last error = 0x%lx\n", GetLastError());
    ok_int(cbWritten, TEST_MESSAGE_SIZE);

    return 0;
}

DWORD WINAPI PipeReader(_In_ PVOID Param)
{
    HANDLE hPipe = (HANDLE)Param;
    CHAR outMsg[MAXBUFFERSIZE];

    DWORD cbRead = 0;
    BOOL Success = ReadFile(hPipe, outMsg, g_dwReadBufferSize, &cbRead, NULL);

    if (g_dwReadBufferSize == MINBUFFERSIZE)
        ok(!Success, "ReadFile() succeeded unexpectedly\n");
    else
        ok(Success, "ReadFile() failed, last error = 0x%lx\n", GetLastError());

    ok(cbRead != 0, "cbRead == 0\n");

    if (g_dwReadBufferSize == MINBUFFERSIZE)
        ok_hex(GetLastError(), ERROR_MORE_DATA);

    return 0;
}

VOID StartTestCORE17376(_In_ DWORD adReadBufferSize)
{
    HANDLE hPipeReader, hPipeWriter, hThreadReader, hThreadWriter;
    trace("adReadBufferSize = %lu - START\n", adReadBufferSize);

    g_dwReadBufferSize = adReadBufferSize;

    hPipeReader = CreateNamedPipeW(
        g_PipeName,
        PIPE_ACCESS_DUPLEX,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE,
        1,
        MAXBUFFERSIZE,
        MAXBUFFERSIZE,
        0,
        NULL);
    ok(hPipeReader != INVALID_HANDLE_VALUE, "CreateNamedPipeW failed\n");

    if (hPipeReader == INVALID_HANDLE_VALUE)
        return;

    hPipeWriter = CreateFileW(
        g_PipeName,
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        NULL);
    ok(hPipeWriter != INVALID_HANDLE_VALUE, "CreateFileW failed\n");

    /* Connect before the reader starts: reading a server end that is still listening
       fails with ERROR_PIPE_LISTENING, so the reader would race with the CreateFileW above */
    hThreadReader = INVALID_HANDLE_VALUE;
    if (hPipeWriter != INVALID_HANDLE_VALUE)
    {
        hThreadReader = CreateThread(NULL, 0, PipeReader, hPipeReader, 0, NULL);
        ok(hThreadReader != NULL, "CreateThread failed\n");
        if (hThreadReader == NULL)
            hThreadReader = INVALID_HANDLE_VALUE;

        hThreadWriter = CreateThread(NULL, 0, PipeWriter, hPipeWriter, 0, NULL);
        ok(hThreadWriter != INVALID_HANDLE_VALUE, "CreateThread failed\n");

        if (hThreadWriter != INVALID_HANDLE_VALUE)
        {
            WaitForSingleObject(hThreadWriter, INFINITE);
            CloseHandle(hThreadWriter);
        }
        CloseHandle(hPipeWriter);
    }

    if (hThreadReader != INVALID_HANDLE_VALUE)
    {
        WaitForSingleObject(hThreadReader, INFINITE);
        CloseHandle(hThreadReader);
    }
    CloseHandle(hPipeReader);

    trace("adReadBufferSize = %lu - COMPLETED\n", adReadBufferSize);
}

static VOID TestFirstPipeInstance(VOID)
{
    WCHAR PipeName[64];
    HANDLE hFirst, hSecond, hThird;

    _snwprintf(PipeName, _countof(PipeName), L"\\\\.\\pipe\\rostest_first_instance_%lu", GetCurrentProcessId());

    /* Someone else owns the name: a first instance must not join it */
    hFirst = CreateNamedPipeW(PipeName, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT,
                              PIPE_UNLIMITED_INSTANCES, MAXBUFFERSIZE, MAXBUFFERSIZE, 0, NULL);
    ok(hFirst != INVALID_HANDLE_VALUE, "CreateNamedPipeW failed, last error = 0x%lx\n", GetLastError());
    if (hFirst == INVALID_HANDLE_VALUE)
        return;

    SetLastError(0xdeadbeef);
    hSecond = CreateNamedPipeW(PipeName, PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                               PIPE_TYPE_BYTE | PIPE_WAIT, PIPE_UNLIMITED_INSTANCES,
                               MAXBUFFERSIZE, MAXBUFFERSIZE, 0, NULL);
    ok(hSecond == INVALID_HANDLE_VALUE, "Instance with FILE_FLAG_FIRST_PIPE_INSTANCE joined an existing pipe\n");
    ok_hex(GetLastError(), ERROR_ACCESS_DENIED);
    if (hSecond != INVALID_HANDLE_VALUE)
        CloseHandle(hSecond);

    /* Without the flag, a further instance is still allowed */
    hThird = CreateNamedPipeW(PipeName, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT,
                              PIPE_UNLIMITED_INSTANCES, MAXBUFFERSIZE, MAXBUFFERSIZE, 0, NULL);
    ok(hThird != INVALID_HANDLE_VALUE, "Further instance failed, last error = 0x%lx\n", GetLastError());
    if (hThird != INVALID_HANDLE_VALUE)
        CloseHandle(hThird);
    CloseHandle(hFirst);

    /* Once every instance is closed, the name can be taken with the flag again */
    hFirst = CreateNamedPipeW(PipeName, PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                              PIPE_TYPE_BYTE | PIPE_WAIT, PIPE_UNLIMITED_INSTANCES,
                              MAXBUFFERSIZE, MAXBUFFERSIZE, 0, NULL);
    ok(hFirst != INVALID_HANDLE_VALUE, "First instance after close failed, last error = 0x%lx\n", GetLastError());
    if (hFirst != INVALID_HANDLE_VALUE)
        CloseHandle(hFirst);
}

/* Both ends of an unnamed pipe answer the calls that ask for the attributes of the file */
static VOID TestUnnamedPipeAttributes(VOID)
{
    HANDLE Ends[2], Copy;
    BY_HANDLE_FILE_INFORMATION Info;
    FILETIME Time;
    DWORD Index, Value;

    if (!CreatePipe(&Ends[0], &Ends[1], NULL, 0))
    {
        ok(FALSE, "CreatePipe failed, last error = %lu\n", GetLastError());
        return;
    }
    for (Index = 0; Index < _countof(Ends); ++Index)
    {
        PCSTR Name = Index ? "write" : "read";

        ok(GetFileTime(Ends[Index], &Time, NULL, NULL), "%s end: GetFileTime failed, last error = %lu\n", Name, GetLastError());
        ok(GetFileInformationByHandle(Ends[Index], &Info), "%s end: GetFileInformationByHandle failed, last error = %lu\n",
           Name, GetLastError());
        ok(GetNamedPipeInfo(Ends[Index], &Value, NULL, NULL, NULL), "%s end: GetNamedPipeInfo failed, last error = %lu\n",
           Name, GetLastError());
        ok(GetNamedPipeHandleStateW(Ends[Index], &Value, NULL, NULL, NULL, NULL, 0),
           "%s end: GetNamedPipeHandleState failed, last error = %lu\n", Name, GetLastError());
    }

    /* The write end is still not one to read from */
    SetLastError(0xdeadbeef);
    ok(!PeekNamedPipe(Ends[1], NULL, 0, NULL, &Value, NULL) && GetLastError() == ERROR_ACCESS_DENIED,
       "write end: PeekNamedPipe: last error = %lu\n", GetLastError());

    /* Without the right to read attributes the answer is no */
    if (DuplicateHandle(GetCurrentProcess(), Ends[1], GetCurrentProcess(), &Copy, FILE_WRITE_DATA | SYNCHRONIZE, FALSE, 0))
    {
        SetLastError(0xdeadbeef);
        ok(!GetFileTime(Copy, &Time, NULL, NULL) && GetLastError() == ERROR_ACCESS_DENIED,
           "copy only to write: GetFileTime: last error = %lu\n", GetLastError());
        CloseHandle(Copy);
    }
    else
        ok(FALSE, "DuplicateHandle failed, last error = %lu\n", GetLastError());
    CloseHandle(Ends[0]);
    CloseHandle(Ends[1]);
}

START_TEST(Pipes)
{
    TestUnnamedPipeAttributes();
    TestFirstPipeInstance();
    StartTestCORE17376(MINBUFFERSIZE);
    StartTestCORE17376(MAXBUFFERSIZE);
}
