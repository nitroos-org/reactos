<#
.SYNOPSIS
    featmgr "scoop" feature: install Scoop headless into the root featmgr prepared (SCOOP-FEATMGR-01).
.DESCRIPTION
    Run by featmgr with PowerShell 7 (pwsh -NoProfile -NonInteractive -ExecutionPolicy Bypass -File).
    Before this script runs, featmgr creates the root (or checks an existing one): only administrators can change
    it. After it succeeds, featmgr checks everything in the root again and only then sets the machine SCOOP variable
    and puts <root>\shims on the machine PATH (scooproot.c). The script does neither.
    1. Adopts an existing Scoop in the root (exit 0), refuses a non-empty foreign directory.
    2. Downloads the upstream installer from a COMMIT-PINNED URL (not the moving get.scoop.sh) and
       refuses to run it unless its SHA-256 equals $InstallerSha256.
    3. Runs it with -ScoopDir <root> -RunAsAdmin (nitro's account is an administrator).
    Exit 0 = Scoop is installed and usable; anything else = failure (message on stdout).

    What the pin covers: this script. The pinned installer itself downloads Scoop and the Main bucket
    as .../archive/master.zip (its own "TODO: Use a specific version"), or git-clones them if git is
    on PATH; those cannot be hashed from outside. Every app download is later verified by Scoop
    against the hash in its manifest.

    Bumping the pin (manual, reviewed, then re-run tests\scoop-live.cmd):
      git ls-remote https://github.com/ScoopInstaller/Install master        -> new commit
      curl -L https://raw.githubusercontent.com/ScoopInstaller/Install/<commit>/install.ps1 | sha256sum
    and change $InstallerCommit / $InstallerSha256 here and Artifact / ArtifactSHA256 in scoop.ini.
#>
param([string] $Root)

$ErrorActionPreference = 'Stop'
$InstallerCommit = '1e2f334083d609986d8c8bc9e31ae8e87c39fab4'
$InstallerSha256 = '94f983b190438311e006b957db7c8422709e0ba62a6c2ac04e278164108f2512'
$InstallerUrl    = "https://raw.githubusercontent.com/ScoopInstaller/Install/$InstallerCommit/install.ps1"

function Say($m) { Write-Output ("scoop-install: " + $m) }
function Die($m) { Write-Output ("scoop-install: ERROR: " + $m); exit 1 }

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

try {
    if (-not $Root) {
        $Root = [Environment]::GetEnvironmentVariable('SCOOP', 'Machine')
        if (-not $Root) { $Root = Join-Path $env:SystemDrive 'scoop' }
    }
    $shim = Join-Path $Root 'shims\scoop.cmd'
    $core = Join-Path $Root 'apps\scoop\current\bin\scoop.ps1'
    $env:SCOOP = $Root

    if ((Test-Path -LiteralPath $core) -and -not (Test-Path -LiteralPath $shim)) {
        # The Scoop installer creates its shim last: core without shim is what a failed or cancelled install
        # leaves behind (a retry used to "adopt" it and stop at "scoop.cmd is missing"). When the root holds
        # nothing but that (no other app, no persisted data), clear it and install again; anything else in
        # it is the user's and is not touched.
        $apps = @(Get-ChildItem -LiteralPath (Join-Path $Root 'apps') -Force -ErrorAction SilentlyContinue)
        $bkts = @(Get-ChildItem -LiteralPath (Join-Path $Root 'buckets') -Force -ErrorAction SilentlyContinue)
        $top  = @(Get-ChildItem -LiteralPath $Root -Force -ErrorAction SilentlyContinue)
        $onlyScoop = (-not ($apps | Where-Object { $_.Name -ne 'scoop' })) -and
                     (-not ($bkts | Where-Object { $_.Name -ne 'main' })) -and
                     (-not ($top  | Where-Object { @('apps', 'buckets', 'shims', 'cache') -notcontains $_.Name }))
        if (-not $onlyScoop) { Die "Scoop in $Root is damaged ($shim is missing) and the folder holds other data; repair or remove it first" }
        Say "found a half-finished Scoop install in $Root ($shim is missing); removing it and starting over"
        # junctions (Scoop's current and data links) first, without following them
        Get-ChildItem -LiteralPath $Root -Directory -Force -ErrorAction SilentlyContinue |
            ForEach-Object { Remove-Links $_ }
        # what is in the root, not the root: its owner and permissions stay
        Get-ChildItem -LiteralPath $Root -Force -ErrorAction SilentlyContinue |
            Remove-Item -Recurse -Force -ErrorAction SilentlyContinue
        if (Get-ChildItem -LiteralPath $Root -Force -ErrorAction SilentlyContinue) { Die "cannot remove the half-finished Scoop install in $Root" }
    }

    if (Test-Path -LiteralPath $core) {
        Say "Scoop already present in $Root; adopting it"
    } else {
        if ((Test-Path -LiteralPath $Root) -and (Get-ChildItem -Force -LiteralPath $Root -ErrorAction SilentlyContinue)) {
            Die "$Root exists and is not empty (and holds no Scoop); move it away first"
        }
        # --- fetch + verify the pinned installer
        $tmp = Join-Path ([IO.Path]::GetTempPath()) ("scoop-install-" + [Guid]::NewGuid().ToString('N') + '.ps1')
        $ok = $false
        for ($try = 1; $try -le 3 -and -not $ok; $try++) {
            try {
                Say "downloading $InstallerUrl (attempt $try)"
                Invoke-WebRequest -Uri $InstallerUrl -UseBasicParsing -OutFile $tmp -TimeoutSec 120
                $ok = $true
            } catch {
                Say ("download failed: " + $_.Exception.Message)
                if ($try -lt 3) { Start-Sleep -Seconds 3 }
            }
        }
        if (-not $ok) { Die "cannot download the Scoop installer (check the network connection): $InstallerUrl" }
        $got = (Get-FileHash -Algorithm SHA256 -LiteralPath $tmp).Hash.ToLowerInvariant()
        if ($got -ne $InstallerSha256) {
            Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue
            Die "SHA-256 of the downloaded installer is $got, expected $InstallerSha256; refusing to run it"
        }
        Say "installer SHA-256 verified; running it (root $Root)"
        $global:LASTEXITCODE = 0
        try {
            & $tmp -ScoopDir $Root -RunAsAdmin
        } finally {
            Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue
        }
        if ($LASTEXITCODE -ne 0) { Die "the Scoop installer exited with code $LASTEXITCODE" }
    }

    if (-not (Test-Path -LiteralPath $shim)) { Die "Scoop installer finished but $shim is missing" }

    Say "Scoop is installed in $Root"
    exit 0
} catch {
    Die ($_.Exception.Message)
}
