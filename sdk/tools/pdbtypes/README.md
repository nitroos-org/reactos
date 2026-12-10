# pdbtypes: type information for the PDB files of the symbols package

`pdbtypes.py` adds type information to a PDB that GNU ld wrote with `--pdb` (public symbols only). The types come from
the DWARF of our own build: a small source file that includes the headers of an image is compiled with the definitions,
include directories and options of that image plus `-g`, and the tool converts the DWARF of that object into CodeView type
records. The layouts are therefore the ones the compiler gave the image itself; nothing is taken from any other PDB.

It runs only in the symbols package (`-DNITRO_PDB_PUBLICS=ON`, `ninja nitro_symbols`, see `process/SYMBOLS.md` of the
harness): the images and the PDB files written by the link are not changed, and `all` does not compile anything more.

## What it writes

A copy of the PDB (same GUID and age, so it still matches the image) with

- a TPI stream: `LF_STRUCTURE`, `LF_UNION`, `LF_ENUM` (definitions and forward references), `LF_FIELDLIST` with
  `LF_MEMBER`/`LF_ENUMERATE` (continued through `LF_INDEX` when long), `LF_POINTER`, `LF_MODIFIER` (const/volatile),
  `LF_ARRAY` (also multi-dimensional), `LF_BITFIELD`, `LF_PROCEDURE` + `LF_ARGLIST` (function pointers), and the TPI hash
  stream (hash values, index offsets) through which a debugger finds a definition by name;
- `S_UDT` symbols for every typedef and every named structure, union and enumeration, and `S_GDATA32` symbols (with a type)
  for every global variable that the headers declare and that has a public symbol in the PDB (the address is the public's);
  they go into the global symbol stream with a new global symbol hash.

Unnamed structure and union members are flattened into the containing structure (their members are found by name in the
parent, as with MSVC's PDBs). An unnamed structure named by a typedef gets the typedef's name. The IPI stream stays empty
(no line information, no function ids).

## Images that get types

`nitro_pdb_types(<module> <source>)` (sdk/cmake/gcc.cmake) is called for `ntoskrnl`, `ntkrnlmp`, `ntkrnlkd` (source
`ntoskrnl/pdbtypes.c`) and `ntdll` (`dll/ntdll/pdbtypes.c`). The typed copies are written to `<build>/pdb-types/` and
`pdb_package.cmake` puts them into the store in place of the PDBs of the link (the package manifest gives their size and
SHA-256). Another image gets types by calling the function with a source file that includes its headers.

`nitro_pdb_types(... LAYOUT_OF NAME=SOURCE)` passes `--layout-of NAME=SOURCE` to the tool: the definition of the structure
`NAME` in the PDB gets the members and the size of the structure `SOURCE`; references to `NAME` stay references to `NAME`.
The amd64 kernels use it for `_KPCR=_KIPCR`: the public `_KPCR` declaration ends before the processor block, which follows
in `_KIPCR` (`Prcb` at 0x180), and debugger extensions read the PCR through the type `_KPCR`. The headers are not changed.

## Test

    CC=x86_64-w64-mingw32-gcc python3 test/run_test.py [WORKDIR]
    CC=i686-w64-mingw32-gcc   python3 test/run_test.py [WORKDIR]

needs the toolchain's GCC and binutils 2.40 or later (`ld --pdb`) on `PATH`; it compiles `test/types_test.c` into an object
with DWARF and into a DLL with a PDB, runs the tool and checks the result with the tool's reader and, when `llvm-pdbutil`
(or `llvm-pdbutil-NN`) is on `PATH`, against `llvm-pdbutil dump --types --globals`: member offsets and size against the
compiler's `offsetof()`, bit fields, the flattened anonymous union, enumerators, forward references, `S_UDT`, `S_GDATA32`.

## References (public; no code copied)

- LLVM: "The PDB File Format" (https://llvm.org/docs/PDB/index.html: MSF, PDB information stream, TPI/IPI streams and
  their hashing, DBI, global and public symbol streams) and `llvm-pdbutil` (used to check the output); Apache-2.0 WITH
  LLVM-exception.
- The CodeView record layouts and leaf numbers as documented by LLVM and in Microsoft's public `microsoft-pdb` repository
  (`cvinfo.h`, MIT licence; read as documentation).
- DWARF Debugging Information Format, versions 2 to 5 (https://dwarfstd.org).
