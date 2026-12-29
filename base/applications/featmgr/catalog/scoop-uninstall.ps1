<#
.SYNOPSIS
    featmgr "scoop" feature: remove Scoop, every app installed with it, and the environment entries.
.DESCRIPTION
    Removes the machine/user SCOOP variable and shims PATH entries, then runs Scoop's own uninstaller
    (bin\uninstall.ps1 with purge; its confirmation prompt is answered on stdin). If Scoop's
    uninstaller leaves the directory behind, junctions are removed first (without following them) and
    the tree is deleted. Exit 0 = Scoop is gone.
#>
param([string] $Root)

$ErrorActionPreference = 'Continue'
function Say($m) { Write-Output ("scoop-uninstall: " + $m) }

# Removes every directory link at or below the folder $item, at any depth (Scoop keeps data links under
# apps\<app>\<version>). A link is removed itself, never entered; no outside program is used. A file link goes with the
# tree, which does not follow it.
function Remove-Links($item) {
    # read again just before use: what the listing of the parent said may be old by the time this one has its turn
    $item.Refresh()
    if (-not $item.Exists) { return }
    if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        # Scoop marks its junctions read-only
        if ($item.Attributes -band [IO.FileAttributes]::ReadOnly) {
            $item.Attributes = $item.Attributes -bxor [IO.FileAttributes]::ReadOnly
        }
        [IO.Directory]::Delete($item.FullName)
    } else {
        Get-ChildItem -LiteralPath $item.FullName -Directory -Force -ErrorAction SilentlyContinue |
            ForEach-Object { Remove-Links $_ }
    }
}

if (-not $Root) { $Root = [Environment]::GetEnvironmentVariable('SCOOP', 'Machine') }
# no guess: what is run and deleted below is the folder that was named
if (-not $Root) { Say "ERROR: no Scoop folder named (pass -Root <folder>)"; exit 1 }
$shims = Join-Path $Root 'shims'
$env:SCOOP = $Root
$env:PATH = "$shims;$env:PATH"

# --- environment first: machine + user SCOOP variable and the shims PATH entry. PATH does not name <root>\shims at any
# time when the folder is not there, also when this script is stopped half-way. (featmgr has taken the machine values
# back before it starts this script.)
# The registry is edited directly: [Environment] reads PATH with its %variables% expanded and writes it back as
# REG_SZ. featmgr tells running programs about the change when this script ends.
$places = @(
    @([Microsoft.Win32.Registry]::LocalMachine, 'SYSTEM\CurrentControlSet\Control\Session Manager\Environment'),
    @([Microsoft.Win32.Registry]::CurrentUser, 'Environment'))
foreach ($place in $places) {
    $key = $place[0].OpenSubKey($place[1], $true)
    if (-not $key) { continue }
    # the account's own SCOOP may name another folder of its own: it goes only when it is empty or names this root
    $v = [string] $key.GetValue('SCOOP')
    if ($place[0] -eq [Microsoft.Win32.Registry]::LocalMachine -or -not $v -or $v.TrimEnd('\') -eq $Root.TrimEnd('\')) {
        $key.DeleteValue('SCOOP', $false)
    }
    $p = $key.GetValue('Path', $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
    if ($p) {
        $all = @($p -split ';' | Where-Object { $_ })
        $keep = @($all | Where-Object {
            [Environment]::ExpandEnvironmentVariables($_).TrimEnd('\') -ne $shims.TrimEnd('\') })
        if ($keep.Count -ne $all.Count) { $key.SetValue('Path', ($keep -join ';'), $key.GetValueKind('Path')) }
    }
    $key.Close()
}

$uninst = Join-Path $Root 'apps\scoop\current\bin\uninstall.ps1'
if (Test-Path -LiteralPath $uninst) {
    Say "running Scoop's uninstaller"
    $pwsh = (Get-Process -Id $PID).Path
    # uninstall.ps1 takes [bool] parameters and asks 'Are you sure? (yN)': feed it 'y' on stdin.
    'y' | & $pwsh -NoLogo -NoProfile -ExecutionPolicy Bypass -Command "& '$uninst' `$false `$true"
    Say "Scoop's uninstaller exited with $LASTEXITCODE"
}

if (Test-Path -LiteralPath $Root) {
    Say "directory still present; removing junctions, then the tree"
    try {
        Get-ChildItem -LiteralPath $Root -Directory -Force -ErrorAction SilentlyContinue |
            ForEach-Object { Remove-Links $_ }
    } catch {
        Say "ERROR: a link below $Root could not be removed, what is left of the folder stays: $($_.Exception.Message)"
        exit 1
    }
    Remove-Item -LiteralPath $Root -Recurse -Force -ErrorAction SilentlyContinue
}

if (Test-Path -LiteralPath $Root) { Say "ERROR: $Root could not be removed"; exit 1 }
Say "Scoop removed"
exit 0
