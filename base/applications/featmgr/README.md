# featmgr (Optional Features / Addon Manager)

Feature catalog, `featmgr.exe` (CLI) and the Optional Features applet (`optfeatures.exe`); Scoop apps are installed
through `scoop.c` / `engine.c`. Roundtrip test: `tests\roundtrip.cmd` (offline, in a guest); Scoop live test: `tests\scoop-live.cmd`.

- The Scoop folder (`scooproot.c`): featmgr creates it, owned by Administrators, writable by administrators only. An
  existing folder is used only when it and everything in it is owned by SYSTEM or an administrator and nobody else can
  write there (links must stay inside it); otherwise featmgr refuses, leaves it as it is and says how to repair the
  item. SCOOP and PATH are set for all users only after that check, and are taken back before Scoop is removed.
- NitroOS default for VS Code: after featmgr installs or updates the Scoop app `vscode` or `vscode-insiders`, it adds
  `"terminal.integrated.windowsUseConptyDll": false` to `<scoop>\persist\<app>\data\user-data\User\settings.json`
  when that key is absent (an existing value is never changed). One file, `scoopdefaults.c`; remove it when
  CONSOLE-condrv-device (`\Device\ConDrv`) lands. A plain `scoop install` typed in a shell does not go through featmgr.
- NitroOS default for WezTerm (`wezterm`, `wezterm-nightly`): its bundled `conpty.dll` and `OpenConsole.exe` need
  `\Device\ConDrv`, so featmgr renames them to `*.off` in each real version directory under `<scoop>\apps\<app>`
  after an install/update it runs (WezTerm then uses the system ConPTY; it has no setting for that). With no WezTerm config
  present it also writes `~\.wezterm.lua` (`default_prog` = pwsh).
- NitroOS default for Alacritty: when `%APPDATA%\alacritty` has no `alacritty.toml`/`alacritty.yml`, featmgr writes
  one with an installed font (Lucida Console) and `pwsh` (else `cmd`); Alacritty's own defaults (Consolas, powershell)
  do not exist here. These two never follow links (reparse-point checks, CREATE_NEW). Same removal rule as above.

## First boot defaults, icon, removed entries (2026-11-11)

- `optfeatures /firstboot` installs the Default=1 components of `components.ini` AND every catalog entry with
  `[Feature] FirstBootDefault=1` that was never installed and is available on this build (today: `aac`, the full AAC decoder, a
  hosted pack, amd64: both the 64-bit and the 32-bit decoder). Such entries go first (they are small); a failure never stops the
  other components; the SHA-256 checks of the hosted download are unchanged. An entry the user turned off (State Disabled) is left off.
- After the install, first boot shows the entry's `Notice` (the patent notice) once in an informational box on the desktop
  (nothing waits for a click to install); `NoticeShown.<id>` (HKLM\SOFTWARE\ReactOS\Nitro\Featmgr) records it, so a retry or a later boot
  stays quiet. The notice stays reachable: Optional Features shows it again when the entry is turned on, and the licence texts
  (including `aac-patent-notice.txt`) are in `%SystemRoot%\System32\aac-licenses`. `Removable=1`: turning `aac` off removes it as before.
- `res/featmgr.ico` is a copy of `base/applications/rapps/res/main.ico` (the in-tree icon of the Applications Manager that featmgr replaces, GPL, no new third-party file; it carries the 16x16 sizes the Start menu uses - the 32x32-only appwiz icon showed as a blank icon there); it is the icon
  resource of `optfeatures.exe` (the Start menu shortcut of `media/inf/shortcuts.inf` uses icon index 0 of the exe) and of its windows.
- Removed: the Claude Desktop catalog entry (`catalog/claude-desktop.ini` and its `add_cd_file`). Nothing else in featmgr depended on it
  (the Provider=native code path is generic and stays; RAPPS-format entries still use it).

## Operating system components: add and remove (`oscomp.c`)

The optional components of `boot/bootdata/components.inf` (wow64, powershell7, gl, vulkan, gl-wow64, fonts-cjk, fonts-emoji, games,
accessories, net-legacy, tests) are features of group "Components" (`featmgr /list /tier:os`) on a system whose setup recorded them
(HKLM\SOFTWARE\ReactOS\Nitro\Components, `Installed` per component).

- `featmgr /enable <component> [/source:<folder or drive>]` copies a left-out component from the installation medium (the CD/DVD
  drive, or the folder/drive that holds the disc's amd64 or i386 folder: no network): files out of the cabinets, the registry lines of
  `registry.inf` it owns, Start menu entries from `shortcuts.inf`, fonts, the Vulkan ICD value, and for wow64 the 32-bit COM
  registrations. What it needs (`Depends`) is added first. The disc must be the one the system was installed from (`/force` overrides).
- `featmgr /disable <component> [/source:<...>] [/cascade] [/force]` is the inverse. It reads what the component owns from the same
  medium (components.inf patterns matched against the file lists of the cabinets, the `Registry` patterns against `registry.inf`), so
  it needs the disc or `/source:` as `/enable` does. It unloads and unregisters fonts, removes the Vulkan ICD value, the Start menu
  entries, the registry values the component owns (and the keys that are empty afterwards), applies the `[<id>.Off]` lines of
  components.inf (net-legacy: the two services Start=4), and deletes the files the cabinet lists for the component (never a file that
  is not in the cabinet), then empty folders (below the first level; SysWOW64 itself; never `Featmgr\Payload`). The record
  (`Installed=0`, `AnyOff`, Panther\components.txt) is changed last, so a power cut leaves "installed" with some files gone and a second
  `/disable` finishes the job.
- Refused unless `/cascade`: components that depend on it (`gl` with `vulkan` on; `wow64` with `gl-wow64`) and features that need it
  (`FeaturesNeed`, e.g. wine-gecko with wow64) and the turned-on feature that is the installed form of the component (`FeaturesOwn`:
  powershell-7 for powershell7: removing the component uninstalls PowerShell 7). With `/cascade` they are removed / turned off first.
  A component of the other edition is not a dependent.
- A file in use (a loaded DLL, a running program) is renamed to `<name>.fmdel[N]` and deleted at the next restart (the names are in
  `PendingFiles` of the component's record); if it cannot even be moved (the font files of fonts-cjk: the font engine keeps them
  open), it is deleted at the next restart under its own name. The command prints what waits. `/enable` of the component (or of
  one that needs it) refuses while any such file is still there: the old copies are mapped, and the 32-bit registration of the new
  ones fails (error 1114) until the restart. In the tests 33 DLLs of SysWOW64 were in use after one 32-bit program had run.
- A system installed with everything has no record at all (setup writes none then). The first `/disable` makes one in setup's
  form (every component `Installed=1`, `RecordedByFeatmgr=1`; no `MediumId`, so the medium is not checked against the install).
- What an entry of components.inf may name: an entry is never turned into a path. A `Files` entry is a pattern matched against the
  destination paths that the cabinet's own file lists give (the folder of `[Directories]` plus the name, relative to the installation
  directory). Each of those paths is brought to one form first (`RelPathForm`, `RelPathOnDisk`: `\` between the elements, no dot or
  blank at the end of an element, the long name for the 8.3 name of a file that exists); the patterns, the list of protected files,
  the copy and the removal all read that form. A path that leaves the installation directory or does not fit is dropped. Before anything is added or removed (for every
  component that goes, so before the first one of a `/cascade`), `CheckComponent` refuses, with nothing changed (error 13, one
  message): a `Files` entry with a colon (drive or stream), a rooted path, a `.` or `..` element, an empty element, a trailing
  separator or a first character that is a wildcard; a `Registry` entry that does not start with HKLM, HKCR or HKCU (below HKLM the
  first two key elements must be spelled out); any component with a registry line (of registry.inf, or of its `[<id>.Off]` section)
  for a place that is not in the list of `RegTargetOk` (the file types and program entries of the accessories, the OpenGL driver and
  WinRT class entries, and `Start` of the services tcpsvcs and telnetd; a new component with other places extends the list); and any component whose files include a protected system file (`ProtectedRel`: the
  kernel, hal, ntdll, kernel32, the session and logon programs, `system32\config\`, `system32\drivers\` except `etc`, the feature
  manager itself).
- `registry.inf` is read whole or not at all (`ReadInfText`): a file above 64 MB, or one that cannot be read, refuses the operation
  before anything is changed. An add that fails while it copies deletes the files that it made; a file that replaced an older copy stays.
- An interrupted removal (power cut, killed guest): the record gets `Removing=1` (flushed) and the file
  `<windir>\Featmgr\Removing-<id>.txt` is written and flushed, before the first file is touched; both go when the removal ends (the hive
  is written lazily, the file is flushed with FlushFileBuffers). While it is set the component reports `Disabled` (description says so); `/disable` finishes the removal
  and `/enable /source:` copies everything again (it treats the component as left out); neither refuses.
- Not done: the Optional Features window does not offer removal (components stay "built in" there); the 32-bit COM registrations of
  wow64 stay in the registry after wow64 is removed (they name files that are gone); the component list has no size or compatibility
  line in the window. Test: `tests\oscomp-roundtrip.cmd` (stages 1 to 3, needs the installation disc in the CD drive).

## The record of a feature and an interrupted enable (`engine.c`)

What an enable changes is in the record of the feature (HKLM\SOFTWARE\ReactOS\Nitro\OptionalFeatures\<id>): `Files`, `Backups`
("dest|bak"), `NewFiles` ("dest|new", only until the feature is enabled), `RegUndo`, `Services`, `PathUndo`, and `HookStarted` while
the Enable hook may have done something. The order:

1. the whole list of files with the backup names and the new names, flushed; 2. each file: the pack's file is copied beside the
   original (`.fmnew`; a file that has got this name since step 1 is not touched and the enable fails), flushed and checked, then the
   original is moved to its backup name and the new file gets the name; 3. each registry value, PATH folder and service: recorded, flushed when it is in another registry file than the
   record, then made; 4. `HookStarted`, flushed, then the hook; 5. all registry files flushed, then `State=Enabled`, flushed.

- A disable writes `State=Disabled` and `HookStarted`, flushed, then runs the Disable hook and undoes the lists; they are deleted when
  everything is back and flushed.
- A record with one of these lists and without `State=Enabled` is an unfinished enable or disable. The next `/enable`, `/disable` or
  `/uninstall` undoes it first, with the same code as a disable.
- A change whose line cannot be written into the record is not made; the enable fails and is rolled back.
- The record can name a change that was not made. A file whose recorded backup does not exist is the original: it stays.
- A backup gets a free name (`.fmbak`, `.fmbak1`, ...). An enable never deletes or replaces an existing `.fmbak`. When only the
  `.fmbak` of a file exists and not the file, it is moved back first.
- An original that cannot be put back, now or at the next restart, keeps its `Backups` line. The disable ends with an error that names
  it; the next `/disable`, `/uninstall` or `/enable` tries again first. Until it is back the feature is not turned on again.
- One lock for the machine: enables, disables and uninstalls of features, programs and operating system components wait for each
  other. The lock is in a private namespace of the Administrators group. When it cannot be opened, nothing is changed.
- Installers, uninstallers and hooks run with System32 as their current folder, whatever folder featmgr was started from. A command line
  that gives only a program name (`msiexec.exe`) starts the one in System32, the Windows folder or an absolute folder of PATH, in
  this order; a relative path is refused.

## Hosted payloads (OS-tier packs downloaded at enable time)

An OS-tier manifest whose files are not in the image lists them in `[Download]`, one line per file:
`File<N>=<file name>|<SHA-256>|<size in bytes>`, where `<file name>` is the `[Payload]` source name. When the pack is
turned on, featmgr fetches each file that is not already staged (and verified) in `%SystemRoot%\Featmgr\Payload\<id>\`
from `<base>/<[Source] Path>/<file name>` with the component downloader (https only, retries, progress, Cancel),
refuses it unless its SHA-256 matches, then applies `[Payload]` and `[Registry]` as for a staged pack (an existing
destination file is moved aside to `.fmbak` and put back when the pack is turned off) and deletes the downloaded copies.
Nothing outside `%SystemRoot%\Featmgr` changes until every file is downloaded and verified. Every `[Payload]` file of a hosted pack must have a
`[Download]` hash (else the pack fails closed), each installed copy is re-hashed where it lands, and a download is
aborted as soon as it is larger than its pinned size. A file in use when the pack is turned off (a loaded DLL) is
renamed to a free `<name>.fmdel[N]` and deleted at reboot, so the original goes back at once; if it cannot be renamed,
the original replaces it at the next boot (a reboot-delete is never queued for the real name of a backed-up file).

A `[Registry]` line of type `REG_SZ_IF_ABSENT` is for a value that others set too: a value that exists, of any type, is
left alone; one that is written is removed with the feature only while it is still a `REG_SZ` with exactly that data.

- `<base>`: `HKLM\SOFTWARE\ReactOS\Nitro\Featmgr`, value `PayloadBaseUrl` (REG_SZ), when set; otherwise `[Source] BaseUrl`
  of the manifest (`lavapipe-pack`: `https://repo.nitroos.org/featmgr`). A base that still holds a `REPLACE-WITH-...`
  placeholder, or that is not `https://`, makes the pack listed as "not available yet" (no broken enable).
- `[Source] Arch=amd64`: on any other architecture the entry says so ("Only for 64-bit (amd64) NitroOS").
- `[Feature] BuiltInFile=<path>`: when the image already carries the pack (that file exists) and featmgr has no record of
  it, the entry shows Enabled, "included in this image", and cannot be turned off there.
- Downgrade guard: `[Source] PackFileTime` + `GuardFiles` + `GuardMinSize` (all three, else no guard). Turning the pack on is
  refused with "already newer, skipped" (log and UI message, exit code 0, nothing changed) when one of the `GuardFiles` in
  System32 or SysWOW64 is at least `GuardMinSize` bytes and its last-write time is not older than `PackFileTime`. The Mesa
  DLLs have no version resource, so a pack is identified by the time of its files. `lavapipe-pack` pins the 26.3.0-dc4 files
  (the shader disk cache pack that images are built with), so on an image that has them the pack is skipped.
- The hosted files of `lavapipe-pack` (the 26.3.0-dc4 pack) are produced by `tools/stage-lavapipe-payload.sh <dir>` (the six files of
  `[Download]` plus `SHA256SUMS`); the catalog expects them at `https://repo.nitroos.org/featmgr/lavapipe-pack/26.3.0-dc4/`. Copying them into the payload
  folder instead makes the pack installable offline (they are still verified). Offline tests: `tests\roundtrip.cmd` (H1-H29).

## AAC audio decoder (AAC-LC), opt-in add-on

Entry `aac-lc` (`catalog/aac-lc.ini`, amd64): a hosted pack (see above) that installs `nitroaacdec.dll`, an AAC-LC decoder Media
Foundation transform (`CLSID_CMSAACDecMFT`, the CLSID Firefox's WMF path creates for `audio/mp4a-latm`), into System32 and, for 32-bit
programs, SysWOW64, with the licence texts and the written source offer in `System32\aac-lc-licenses`. It is NOT in the image:
real MP4 files carry AAC audio and without a decoder Firefox refuses the whole file ("no decoder found for audio/mp4a-latm").
The decoder is FFmpeg's native `aac` decoder (LGPL-2.1-or-later) built AAC-LC only (SBR, PS and USAC removed by
`dll/3rdparty/nitro-aacdec/ffmpeg-9.0.2-aac-lc-only.patch`), the way Fedora keeps HE-AAC out of fdk-aac-free; see
`dll/3rdparty/nitro-aacdec/README.md` for what Fedora does exactly. Because AAC has a patent pool, `[Feature] Notice=` is shown before
the feature is turned on: the Optional Features GUI asks OK/Cancel, `featmgr /enable aac-lc` prints it first.

- Registration is `[Registry]` only (no regsvr32): the CLSID/InprocServer32 keys and the `MediaFoundation\Transforms` entries for the
  64-bit view and for `Classes\Wow6432Node`. New value type `REG_BINARY` (hex digits) and the pseudo-type `KEY`
  (`HKLM|subkey||KEY`: creates the key, and turning the feature off deletes it again when this enable created it and it is empty).
- Files: `tools/stage-aac-lc-payload.sh <dir>` builds them (reproducibly, `build-aacdec.sh`), checks the pins of the catalog and writes
  `SHA256SUMS` and the source tarball; the folder is published at `https://repo.nitroos.org/featmgr/aac-lc/<version>-<hash>/`.
- Tests: `tests\aaclc-live.cmd` (turn on, notice, files, both registry views, decoder via `mfplat_apitest MftAac` and `mfttest`
  against FFmpeg's own decode, HE-AAC refused, turn off removes everything, turn on again).

### Full AAC (AAC-LC, HE-AAC, HE-AAC v2): entry `aac`

Entry `aac` (`catalog/aac.ini`, amd64) is the same decoder built from the UNPATCHED FFmpeg 9.0.2 native `aac` decoder (SBR and PS
included, as in Fedora's ffmpeg-free; `AAC_VARIANT=full` in `build-aacdec.sh` / `tools/stage-aac-lc-payload.sh`): the same
`nitroaacdec.dll` names, the same CLSID and the same registry keys as `aac-lc`, licence texts in `System32\aac-licenses`, a notice that
names HE-AAC and HE-AAC v2. It is a separate feature id, not a new version of `aac-lc`: the published `aac-lc` pack (and its pins) stay
valid. Because both write the same files and keys they exclude each other, with two catalog keys in `[Feature]`:

- `Replaces=aac-lc` (in `aac.ini`): turning `aac` on first turns `aac-lc` off when it is on (its files and keys are removed, or what it
  backed up is restored), after the pack of `aac` is downloaded and verified (a failed download leaves `aac-lc` in place), then installs
  the full decoder. A removal that has to wait for a reboot (files in use) stops the upgrade with a message instead of mixing the two.
- `Conflicts=aac` (in `aac-lc.ini`): `aac-lc` refuses to turn on while `aac` is on.

Turning `aac` off removes everything; `aac-lc` stays off (it is not restored). Tests: `tests\aac-live.cmd` (A: turn on, notice, files, both
views, decoder LC/HE-AAC/HE-AAC v2, off, on again; upgrade from `aac-lc`; `aac-lc` refused while `aac` is on).

## OpenSSH Client (Win32-OpenSSH), on demand

Entry `openssh-client` (`catalog/openssh-client.ini`, i386 and amd64; Provider=component, recipe in `catalog/components.ini`). The
client programs are not in the image: Install downloads the official Win32-OpenSSH 10.4.0.0p1 zip of this architecture from the
project's GitHub release (the 64-bit or the 32-bit archive, each pinned by URL, size and SHA-256 with `Url.amd64` / `Url.x86` and so
on), refuses it unless the SHA-256 matches, and unpacks it itself (`featmgr /zip-install`, `zipinst.c`; the engine runs it as a child like
`/nat-install`). Licence: BSD-style (OpenSSH; no GPL code), `LICENSE.txt` and `NOTICE.txt` of the release are installed next to the programs.

- Installed: `ssh scp sftp ssh-keygen ssh-add ssh-agent ssh-keyscan ssh-pkcs11-helper ssh-sk-helper` (`.exe`), `libcrypto.dll`, the two
  licence texts, into `%SystemRoot%\System32\OpenSSH` (the list is `ZipFiles=` of the component; every file must be in the archive, nothing
  else is unpacked; the folder name is `ZipDir=`, which must be a folder of its own directly below System32 or Program Files).
  No server file (`sshd*`, `sftp-server`, `ssh-shellhost`), no `.ps1` script, no service: `ssh-agent` is not registered (Windows documents
  it as disabled by default; how it is registered is not recorded in our evidence, so it is left to the user), and `sshd` is a separate item.
- `ZipPath=1` puts the folder on the machine PATH (`HKLM ...\Session Manager\Environment`, REG_EXPAND_SZ form
  `%SystemRoot%\System32\OpenSSH` when the PATH is one); an entry that already names the folder is not added twice. The engine
  broadcasts `WM_SETTINGCHANGE` and the CLI/GUI print the "open a new terminal" hint, as for PowerShell 7.
- Nothing is replaced: a target file that exists stops the install before anything is written. What was written (folder, files, the exact
  PATH text) is recorded in `HKLM\SOFTWARE\ReactOS\Nitro\Featmgr\Zip\<id>`; `featmgr /zip-uninstall <id>` removes exactly that (a file in
  use is renamed and deleted at the next restart), the PATH entry it added, and the folder when it created it and it is empty. A failed
  install removes what it wrote. Without a record nothing is removed.
- Tests: `tests\openssh-live.cmd` (install, files, no server files, PATH, `ssh -V`, uninstall leaves the PATH as it was and a user file in the
  folder alone); `tests\openssh-negative.cmd <zip>` (the refusals and rollbacks: an existing file, a file that is not a zip, a listed file
  missing from the archive, folders that are not allowed, a PATH that already has the folder, a second install and uninstall). Note for
  test scripts: `|` in a `ZipFiles=` line must not meet the batch parser (`%var%` is expanded before pipes are parsed, as on Windows):
  use delayed expansion. A version bump: take the new asset digests from the release page and change `Url.*`, `Sha256.*`, `SizeBytes.*`,
  `FileName.*` in components.ini and `Version=` / the Description in `openssh-client.ini`.

## Wine Gecko 2.47.4 (the mshtml engine)

Entry `wine-gecko` (`catalog/wine-gecko.ini`, i386 and amd64; Provider=component, recipe in `catalog/components.ini`). Setup
installs the engine from the image (`dll/3rdparty/wine-gecko`: the files of the MSI packages without their `browser` and `gmp-clearkey` directories, no `GeckoPath` value; amd64 both
engines, i386 one), so the entry shows it Enabled; the LiveCD does not have it. After a
removal, Install downloads the official packages, refuses them unless the SHA-256 (and the SHA-1) match, and runs them silently.
It is compatibility-only (an old engine for WebBrowser controls, help viewers and installers; not for browsing untrusted
sites). Licence: MPL 2.0, with the LGPL and the third-party licences of the engine's about:license page (the package's `LICENSE`
points to it); the media carry files of the unmodified WineHQ build, and Setup installs its licence page and the address of its source
with it. mshtml (synced to Wine 10.0) accepts exactly Gecko 2.47.4 (`GECKO_VERSION` in `dll/win32/mshtml/nsiface.idl`), WineHQ has nothing newer.

- Two packages on a 64-bit system, as for the add-on prompt of appwiz.cpl (the same sources and SHA-1 pins; `tools\check-gecko-pins.sh`
  compares `dll\cpl\appwiz\addons.c` with `components.ini`): `[wine-gecko]` is the WineHQ 32-bit MSI (installed by the
  32-bit msiexec into SysWOW64, and the only package on i386), `[wine-gecko-x64]` the WineHQ x86_64 MSI. `Also=` in the component
  list chains them: installed one after the other, a package whose own detect rule already holds (installed by appwiz's prompt) is
  skipped, a failing second package takes the first out again, and the entry is Enabled only when every package of this build is there.
  appwiz's prompt installs only the package of its own architecture, so after it on amd64 featmgr shows Wine Gecko as not installed
  (the 32-bit programs have no engine yet) and Install adds the missing one.
- Detected by the engine's `gecko\2.47.4\wine_gecko\VERSION` in System32 (and SysWOW64). mshtml and iexplore look
  there first and then at `HKLM\Software\Wine\MSHTML\2.47.4\GeckoPath`, taken only as `REG_SZ`: the path never depends
  on the environment of the process.
- Uninstall runs `msiexec /x` for each product (an already removed one, error 1605, counts as removed), then the list's `Cleanup=`
  line, which deletes the VERSION files first: the files Setup installed belong to no product, and the 32-bit and the 64-bit MSI register one component, so removing
  both leaves the files of one of them behind, and a stale 32-bit `GeckoPath`. Without a recorded install (Setup or appwiz did
  it) the same lines are derived from the component list.
- Tests: `tests\gecko-live.cmd` (real downloads; `mshtmlrender.c` is the mshtml consumer: it builds with any Windows compiler for
  both architectures and checks title, script and layout), `tests\components-live.cmd` C25-C45 (the `Also=` rules with fixtures).
  `tests\notice-confirm.cmd` N1-N13 (a feature with `NoticeConfirm=1` is refused without a confirmation, as a dependency too; offline, with
  fixtures). `tests\webview2-live.cmd` downloads the real runtime (about 295 MB) and is run by hand only.

## Native installs and the RAPPS catalog (rapps.exe is gone)

NitroOS no longer builds or ships `rapps.exe` / `rapps.com` (the upstream source stays in `base/applications/rapps*`, unbuilt).
Everything it did for us is done here:

- **Provider=native** (`native.c`, `natgen.c`; the old spelling `rapps` is read as `native`): featmgr downloads the file itself
  (wininet; https, or http when the entry has a checksum, for the address of the entry and for those the server sends the
  download on to; components, hosted packs and the catalog itself: https at every address), verifies SHA-256, else SHA-1 (both
  when both are given; an entry with neither is refused and not imported), then installs silently: `msiexec /i ... /qn /norestart <MsiProperties>`, Inno / NSIS
  switches (from `Installer=` or detected from the file), the entry's `SilentParameters`, or `Installer=Generate` (unpack a zip or
  cab, move the `[Generate] Files`, write the Add/Remove Programs record and the Start menu shortcut) / `Installer=ExeInZip`.
  ExeInZip unpacks below `%SystemRoot%\Featmgr\Temp`, which only SYSTEM and Administrators can open (an existing folder of another
  owner is refused). Generate and ExeInZip run in a `featmgr /nat-install` child; archive entry names are checked (no `..`, no drive), files are
  created `CREATE_NEW`, and an existing reparse point is never written through.
- **Uninstall**: the recorded line is `featmgr /nat-uninstall <RegName|-> <name> <tag>`: it finds the program's Uninstall key
  (HKCU, HKLM, HKLM WoW64; key name = RegName or name, or DisplayName), then removes what a Generate install recorded, or runs
  `msiexec /x{key} /qn`, or the QuietUninstallString / UninstallString with the silent switches of the program's installer type
  (NSIS runs in place with `_?=` so that it finishes before featmgr looks). `[Rapps] UninstallCmd[.amd64|.x86]` still overrides.
- **Installed state**: a native entry is also `Enabled` when its Uninstall key exists (RegName / UninstallName / Name), as RAPPS saw it.
- **Local-first**: `[Rapps] LocalInstaller=` names a file in the feature's payload folder (PowerShell 7's MSI, put there by the
  image); it is used, with no download, when its hash matches `[Source] ArtifactSHA256`. `[Rapps] LocalInstallerDrop=1` (PowerShell 7)
  deletes that staged file after a successful install (exit code 0, no restart pending, and a Windows Installer cached copy of the
  package, found by its Add/Remove Programs name under `Installer\UserData`, exists with the same size): msiexec keeps its own copy
  in `%SystemRoot%\Installer`, so repair (`msiexec /fa`) and uninstall still work and the 118 MB are not on the disk twice. A failed
  or restart-pending install keeps the file.
- **Catalog**: `featmgr /update-catalog` (the GUI's *Update catalog* button) downloads `https://rapps.reactos.org/rappmgr2.cab`
  (the address rapps used; the server certificate chain must end in the ISRG Root X1/X2 pins rapps had), unpacks the entries
  into `%SystemRoot%\Featmgr\RappsDb\appdb` (admin-writable, replaced only when complete) and runs `/import-rapps` on it. The
  importer keeps RAPPS rules: `[Section.<arch>]` overrides `[Section]`, the generic URL is ignored on non-x86 unless `/anyarch`,
  `NTVersion` is honoured. Dropped: entries without a checksum, and `firefox`, `firefox-esr`, `firefox28`, `firefox36` (the native
  `firefox` entry, current release, replaces the old overlay).
- `featmgr /install <name>` resolves a bare RAPPS package name to `rapps-<name>` and fetches the catalog when there is none (the Japanese
  language package, scripts). Setup installs Gecko from the image and asks for neither it nor WineVDM; both are catalog entries (`wine-gecko`; `winevdm`, i386 only: a
  `Provider=component` manifest plus its `components.ini` section), so they need no RAPPS catalog download.
- **Entry points**: Start menu "Optional Features" replaces "Applications Manager"; appwiz.cpl "Programs and Features" is its own
  list of installed programs (uninstall / change) with a "Turn features on or off" button, and has no software catalog (as in
  Windows 10); browserchooser installs Firefox with `featmgr /install firefox`; syssetup and the language page call
  `featmgr /install <package>`. `rapps://` was never registered by anything in the tree, so there is no compatibility shim;
  programs that rapps' Generate installer registered keep working: `/nat-uninstall` reads the same `RApps` record.
- `unattend.inf` `[Unattend] AcknowledgeAddonNotices = yes` (default no; only with `UnattendSetupEnabled = yes`): syssetup records
  `HKLM\SOFTWARE\ReactOS\Nitro\Featmgr\NoticesAcknowledged=1`, and first boot then shows no notice box (it logs that the answer file
  acknowledged it, and sets `NoticeShown.<id>` as if shown). Without the key the notice is shown once as above. For automated installs
  (the regtest ISO sets it): a modal box would hang the first logon.
- `unattend.inf` keeps the old key name `RappsDownload` (existing answer files): it now allows featmgr to download the add-ons.
- Tests: `tests\roundtrip.cmd` (offline fixtures) and `tests\live-install.cmd` (a real HTTP download of a test installer, hash
  check, silent install, uninstall through the Uninstall key).
