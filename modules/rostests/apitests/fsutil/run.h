#ifndef FSUTIL_APITEST_RUN_H
#define FSUTIL_APITEST_RUN_H

/* Runs "fsutil.exe <Args>"; Output is a HeapAlloc'ed string the caller frees */
BOOL RunFsutil(const char *Args, char **Output, DWORD *ExitCode);

/* "\n" -> "\r\n", as the text arrives through a pipe */
void ExpectedToCrLf(const char *In, char *Out);

#endif
