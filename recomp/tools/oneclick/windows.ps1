# HALBERD one-click for Windows: started by "Play HALBERD.bat" in the
# repository's top folder.
#
# The first time, it gets what building needs (Git and Visual Studio 2022
# Build Tools with clang, through winget, after asking once), downloads the
# pinned dependencies (recomp/deps.sh), builds HALBERD and starts it. After
# that it only starts it, and rebuilds by itself when the branch changed.
# No game files are involved in any of this: HALBERD asks for your ROM when
# it starts.
#
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$Repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$Build = Join-Path $Repo 'recomp\build'
$Exe = Join-Path $Build 'halberd-recomp.exe'
$Stamp = Join-Path $Build 'oneclick-built-from.txt'

function Say([string]$Message) {
    Write-Host ''
    Write-Host "== $Message" -ForegroundColor Magenta
}

function Fail([string]$Message) {
    Write-Host ''
    Write-Host "HALBERD could not be set up: $Message" -ForegroundColor Red
    Write-Host 'Nothing was changed outside this folder except what was installed above.'
    exit 1
}

function Refresh-Path {
    $env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' +
                [Environment]::GetEnvironmentVariable('Path', 'User')
}

function Get-Head {
    if (Get-Command git -ErrorAction SilentlyContinue) {
        # Windows PowerShell turns a redirected stderr line into an error,
        # which 'Stop' would make fatal (e.g. a folder that is not a git
        # checkout).
        try {
            $head = & git -C $Repo rev-parse HEAD 2>$null
            if ($LASTEXITCODE -eq 0 -and $head) { return ([string]$head).Trim() }
        } catch { }
    }
    return ''
}

function Start-Halberd {
    Say 'Starting HALBERD'
    Start-Process -FilePath $Exe -WorkingDirectory $Build
    exit 0
}

# ---------------------------------------------------------------- already built?

$head = Get-Head
if (Test-Path $Exe) {
    $built = ''
    if (Test-Path $Stamp) { $built = (Get-Content $Stamp -Raw).Trim() }
    if ($head -eq '' -or $built -eq $head) { Start-Halberd }
    Say 'The branch changed since HALBERD was built: rebuilding (only what changed)'
}

# ---------------------------------------------------------------- what is missing

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$VsComponents = @(
    'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
    'Microsoft.VisualStudio.Component.VC.Llvm.Clang',
    'Microsoft.VisualStudio.Component.VC.CMake.Project'
)

function Find-VisualStudio {
    if (-not (Test-Path $vswhere)) { return $null }
    $path = & $vswhere -latest -products * -version '[17.0,)' -requires $VsComponents -property installationPath
    if ($LASTEXITCODE -eq 0 -and $path) { return ([string]($path | Select-Object -First 1)).Trim() }
    return $null
}

$needGit = -not (Get-Command git -ErrorAction SilentlyContinue)
$vs = Find-VisualStudio
$needVs = -not $vs

if ($needGit -or $needVs) {
    if (-not (Get-Command winget -ErrorAction SilentlyContinue)) {
        Fail ('winget is missing. Install "App Installer" from the Microsoft Store, then run Play HALBERD.bat again.')
    }
    Write-Host ''
    Write-Host 'To build HALBERD this computer needs (free, from Microsoft and the Git project):' -ForegroundColor Cyan
    if ($needGit) { Write-Host '  - Git for Windows' }
    if ($needVs) { Write-Host '  - Visual Studio 2022 Build Tools with the C++ and Clang compilers (several GB; Windows asks for permission)' }
    Write-Host ''
    Write-Host 'They are installed with winget, which accepts their licence terms for you.'
    Read-Host 'Press Enter to install them, or close this window to stop' | Out-Null

    if ($needGit) {
        Say 'Installing Git for Windows'
        & winget install --id Git.Git -e --source winget --silent --accept-package-agreements --accept-source-agreements
        Refresh-Path
        if (-not (Get-Command git -ErrorAction SilentlyContinue)) { Fail 'Git did not install.' }
    }
    if ($needVs) {
        Say 'Installing Visual Studio 2022 Build Tools (this takes a while)'
        $vsArgs = '--passive --wait --norestart' +
                  ' --add Microsoft.VisualStudio.Workload.VCTools' +
                  ' --add Microsoft.VisualStudio.Component.VC.Tools.x86.x64' +
                  ' --add Microsoft.VisualStudio.Component.Windows11SDK.22621' +
                  ' --add Microsoft.VisualStudio.Component.VC.CMake.Project' +
                  ' --add Microsoft.VisualStudio.Component.VC.Llvm.Clang' +
                  ' --add Microsoft.VisualStudio.Component.VC.Llvm.ClangToolset'
        & winget install --id Microsoft.VisualStudio.2022.BuildTools -e --source winget --accept-package-agreements --accept-source-agreements --override $vsArgs
        $vs = Find-VisualStudio
        if (-not $vs) { Fail 'Visual Studio Build Tools did not install with the C++, Clang and CMake parts.' }
    }
}

# ---------------------------------------------------------------- the compiler environment

Say "Using Visual Studio at $vs"
$vsDevCmd = Join-Path $vs 'Common7\Tools\VsDevCmd.bat'
if (-not (Test-Path $vsDevCmd)) { Fail "no VsDevCmd.bat in $vs" }
$envLines = & cmd.exe /c "`"$vsDevCmd`" -arch=amd64 -host_arch=amd64 -no_logo && set"
if ($LASTEXITCODE -ne 0) { Fail 'the Visual Studio developer environment did not start.' }
foreach ($line in $envLines) {
    if ($line -match '^([^=]+)=(.*)$') {
        [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process')
    }
}
$env:Path = (Join-Path $vs 'VC\Tools\Llvm\x64\bin') + ';' + $env:Path
foreach ($tool in 'clang-cl', 'cmake', 'ninja', 'git') {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) { Fail "$tool is not available after setting up Visual Studio." }
}

# ---------------------------------------------------------------- dependencies

$gitExe = (Get-Command git).Source
$bash = Join-Path (Split-Path (Split-Path $gitExe -Parent) -Parent) 'bin\bash.exe'
if (-not (Test-Path $bash)) { $bash = Join-Path $env:ProgramFiles 'Git\bin\bash.exe' }
if (-not (Test-Path $bash)) { Fail 'Git for Windows'' bash.exe was not found.' }

Say 'Downloading the dependencies (N64ModernRuntime, RT64; about 1 GB the first time)'
$depsScript = (Join-Path $Repo 'recomp\deps.sh') -replace '\\', '/'
& $bash $depsScript
if ($LASTEXITCODE -ne 0) { Fail 'downloading the dependencies failed (see above).' }

# ---------------------------------------------------------------- build

Say 'Building HALBERD (the first time takes a while)'
& cmake -S (Join-Path $Repo 'recomp') -B $Build -G Ninja -DCMAKE_BUILD_TYPE=Release `
        -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl
if ($LASTEXITCODE -ne 0) { Fail 'configuring the build failed (see above).' }
& ninja -C $Build halberd-recomp
if ($LASTEXITCODE -ne 0) { Fail 'the build failed (see above).' }
if (-not (Test-Path $Exe)) { Fail "the build finished without $Exe" }
Set-Content -Path $Stamp -Value (Get-Head)

Start-Halberd
