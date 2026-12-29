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
    Get-ChildItem -LiteralPath (Join-Path $Root 'apps'), (Join-Path $Root 'persist') -Force -ErrorAction SilentlyContinue |
        ForEach-Object {
            Get-ChildItem -LiteralPath $_.FullName -Force -ErrorAction SilentlyContinue |
                Where-Object { $_.Attributes -band [IO.FileAttributes]::ReparsePoint } |
                ForEach-Object { cmd.exe /c rmdir "$($_.FullName)" 2>&1 | Out-Null }
        }
    Remove-Item -LiteralPath $Root -Recurse -Force -ErrorAction SilentlyContinue
}

if (Test-Path -LiteralPath $Root) { Say "ERROR: $Root could not be removed"; exit 1 }
Say "Scoop removed"
exit 0
