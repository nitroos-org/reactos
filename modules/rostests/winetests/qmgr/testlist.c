/* Automatically generated file; DO NOT EDIT!! */

#define STANDALONE
#include <wine/test.h>

extern void func_caller(void);
extern void func_enum_files(void);
extern void func_enum_jobs(void);
extern void func_file(void);
extern void func_job(void);
extern void func_lifetime(void);
extern void func_qmgr(void);
extern void func_ranges(void);

const struct test winetest_testlist[] =
{
    { "caller", func_caller },
    { "enum_files", func_enum_files },
    { "enum_jobs", func_enum_jobs },
    { "file", func_file },
    { "job", func_job },
    { "lifetime", func_lifetime },
    { "qmgr", func_qmgr },
    { "ranges", func_ranges },
    { 0, 0 }
};
