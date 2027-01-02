# The boot step (nitro-bootrec.exe): a frozen copy

Everything in this directory is frozen at the first release of the series. Do not edit it, do not "sync" it with the files one
level up or with the mbedTLS and zlib of the tree.

Why: nitro-bootrec.exe is a boot-critical file, and an update never replaces one. A later release is accepted only if its
boot-critical files are byte for byte those of the first release. While the boot step linked the engine's and the tree's shared
libraries, any change there changed its bytes, so no later release could have carried a fix to the update engine.

So the engine one level up (nitro-update.exe, which an update does replace) changes freely, and this copy does not. A fault
that needs a change here can only be fixed in a new series (a new installation image).

What is copied: the sources and third-party headers the program links. Not copied: the Windows headers, the C runtime start-up
(sdk/lib/nt), ntdll's import library and the compiler; those are shared with other boot-critical files and must not change
within a series either. The release gate compares the built program with the first release's.

The copy must stay able to finish what the newer engine journals: a change of the journal format in the engine one level up
must keep what the first release's boot step reads, or it cannot ship in this series.
