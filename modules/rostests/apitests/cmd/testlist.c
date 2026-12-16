#define STANDALONE
#include <apitest.h>

extern void func_attrib(void);
extern void func_cd(void);
extern void func_color(void);
extern void func_echo(void);
extern void func_echoenc(void);
extern void func_exit(void);
extern void func_exitb(void);
extern void func_fc(void);
extern void func_helpexit(void);
extern void func_mklink(void);
extern void func_mkdir(void);
extern void func_modecon(void);
extern void func_dirdenied(void);
extern void func_dirstreams(void);
extern void func_dirreparse(void);
extern void func_direxit(void);
extern void func_pipe(void);
extern void func_ftype(void);
extern void func_prompt(void);
extern void func_pushd(void);
extern void func_ren(void);
extern void func_search(void);
extern void func_setp(void);
extern void func_start(void);
extern void func_typefail(void);
extern void func_lockedrange(void);
extern void func_moreeol(void);
extern void func_copyeof(void);
extern void func_utf16(void);
extern void func_missing(void);
extern void func_movemsg(void);
extern void func_copyjoin(void);
extern void func_blanks(void);
extern void func_copyself(void);
extern void func_dirgroups(void);
extern void func_dirwide(void);
extern void func_copyprompt(void);
extern void func_pathquote(void);
extern void func_callprog(void);
extern void func_blockparen(void);
extern void func_typeperf(void);

const struct test winetest_testlist[] =
{
    { "attrib", func_attrib },
    { "cd", func_cd },
    { "color", func_color },
    { "echo", func_echo },
    { "echoenc", func_echoenc },
    { "exit", func_exit },
    { "exitb", func_exitb },
    { "fc", func_fc },
    { "helpexit", func_helpexit },
    { "mklink", func_mklink },
    { "mkdir", func_mkdir },
    { "modecon", func_modecon },
    { "dirdenied", func_dirdenied },
    { "dirstreams", func_dirstreams },
    { "dirreparse", func_dirreparse },
    { "direxit", func_direxit },
    { "pipe", func_pipe },
    { "ftype", func_ftype },
    { "prompt", func_prompt },
    { "pushd", func_pushd },
    { "ren", func_ren },
    { "search", func_search },
    { "setp", func_setp },
    { "start", func_start },
    { "typefail", func_typefail },
    { "lockedrange", func_lockedrange },
    { "moreeol", func_moreeol },
    { "copyeof", func_copyeof },
    { "utf16", func_utf16 },
    { "missing", func_missing },
    { "movemsg", func_movemsg },
    { "copyjoin", func_copyjoin },
    { "blanks", func_blanks },
    { "copyself", func_copyself },
    { "dirgroups", func_dirgroups },
    { "dirwide", func_dirwide },
    { "copyprompt", func_copyprompt },
    { "pathquote", func_pathquote },
    { "callprog", func_callprog },
    { "blockparen", func_blockparen },
    { "typeperf", func_typeperf },
    { 0, 0 }
};
