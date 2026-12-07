/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The kernel's copy of the wow64cpu sequences a context request completes or restarts
 *              (sdk/include/reactos/wow64cpuseq.inc): data, never run. psctx.c compares the code at the
 *              addresses a WoW64 process publishes with it.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <asm.inc>
#include <ksamd64.inc>
#include <reactos/wow64cpuseq.inc>

.const

PUBLIC PspWow64SeqEntry
PspWow64SeqEntry:
    WOW64_SEQ_ENTRY
PUBLIC PspWow64SeqServiceResult
PspWow64SeqServiceResult:
    WOW64_SEQ_SERVICE_RESULT
PUBLIC PspWow64SeqServiceCommit
PspWow64SeqServiceCommit:
    WOW64_SEQ_SERVICE_COMMIT
PUBLIC PspWow64SeqReturn
PspWow64SeqReturn:
    WOW64_SEQ_RETURN
PUBLIC PspWow64SeqSaveFp
PspWow64SeqSaveFp:
    WOW64_SEQ_SAVE_FP
PUBLIC PspWow64SeqSaveFpEnd
PspWow64SeqSaveFpEnd:
    WOW64_SEQ_SAVE_FP_END
    ret
PUBLIC PspWow64SeqEnd
PspWow64SeqEnd:

END
