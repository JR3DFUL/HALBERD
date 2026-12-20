# HALBERD one-click for Windows: started by "Play HALBERD.bat" in the
# repository's top folder.
#
# The first time, it gets what building needs (Git and Visual Studio 2022
# Build Tools with clang, through winget, after asking once), downloads the
# pinned dependencies (recomp/deps.sh) and the shader filters' library
# (recomp/tools/librashader.sh), builds HALBERD and starts it. After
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

function Minimize-Console {
    try {
        Add-Type -Name ConsoleWindow -Namespace Halberd -MemberDefinition @'
[DllImport("kernel32.dll")] public static extern IntPtr GetConsoleWindow();
[DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr window, int command);
'@
        [Halberd.ConsoleWindow]::ShowWindow([Halberd.ConsoleWindow]::GetConsoleWindow(), 6) | Out-Null
    } catch { }
}

# Names the program addresses in crash-log lines ("halberd-recomp.exe+0x...")
# with llvm-symbolizer (installed with clang) and the halberd-recomp.pdb the
# build makes. Returns the lines to add to the report.
function Get-SymbolLines([string[]]$LogLines) {
    $ErrorActionPreference = 'Continue'
    $addresses = @()
    foreach ($m in [regex]::Matches(($LogLines -join "`n"), 'halberd-recomp\.exe\+0x([0-9a-fA-F]+)')) {
        $a = '0x' + $m.Groups[1].Value
        if ($addresses -notcontains $a) { $addresses += $a }
    }
    if ($addresses.Count -eq 0) { return @() }
    $pdb = [IO.Path]::ChangeExtension($Exe, '.pdb')
    if (-not (Test-Path $pdb)) { return @('', '(no halberd-recomp.pdb: the program addresses above are not named)') }
    $candidates = @()
    $clang = Get-Command clang-cl -ErrorAction SilentlyContinue
    if ($clang) { $candidates += (Join-Path (Split-Path $clang.Source) 'llvm-symbolizer.exe') }
    $candidates += (Join-Path $env:ProgramFiles 'LLVM\bin\llvm-symbolizer.exe')
    $onPath = Get-Command llvm-symbolizer -ErrorAction SilentlyContinue
    if ($onPath) { $candidates += $onPath.Source }
    $sym = $candidates | Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
    if (-not $sym) { return @('', '(llvm-symbolizer not found: the program addresses above are not named)') }
    try {
        $out = @(& $sym "--obj=$Exe" --relative-address --pretty-print @addresses 2>$null)
    } catch {
        return @('', "(llvm-symbolizer failed: $_)")
    }
    # One block per address, in order, ended by an empty line.
    $result = @('', '--- the program addresses above, named ---')
    $i = 0
    $block = @()
    foreach ($line in ($out + @(''))) {
        if ([string]::IsNullOrWhiteSpace([string]$line)) {
            if ($block.Count -gt 0 -and $i -lt $addresses.Count) {
                $result += ('halberd-recomp.exe+{0}: {1}' -f $addresses[$i], ($block -join ' | '))
                $i++
            }
            $block = @()
        } else {
            $block += ([string]$line).Trim()
        }
    }
    return $result
}

# Starts HALBERD and waits for it. If it ends abnormally, the crash report
# is made here, from outside the game (a crashed process cannot be trusted
# to write anything), from its exit code and halberd.log, and opened in
# Notepad, ready to copy. HALBERD_LAUNCHER tells the game not to open its
# own report window.
function Start-Halberd {
    Say 'Starting HALBERD (this window waits in the background, to catch a crash)'
    $data = Join-Path $env:APPDATA 'halberd-recomp'
    $report = Join-Path $data 'crash-report.txt'
    $log = Join-Path $data 'halberd.log'
    $env:HALBERD_LAUNCHER = '1'
    $game = Start-Process -FilePath $Exe -WorkingDirectory $Build -PassThru
    $null = $game.Handle  # keeps the exit code readable after it ends
    Minimize-Console
    $game.WaitForExit()
    $code = $game.ExitCode
    if ($code -ne 0) {
        $lines = @(
            'HALBERD crash report -- copy all of this into a bug report.',
            '',
            ('{0}: halberd-recomp ended with exit code {1} (0x{1:X8}).' -f (Get-Date), $code),
            '',
            '--- halberd.log ---'
        )
        if (Test-Path $log) {
            $tail = @(Get-Content -Path $log -Tail 3000)
            $lines += $tail
            $lines += Get-SymbolLines $tail
        } else {
            $lines += '(no halberd.log)'
        }
        New-Item -ItemType Directory -Force -Path $data | Out-Null
        Set-Content -Path $report -Value $lines -Encoding UTF8
        Start-Process -FilePath 'notepad.exe' -ArgumentList "`"$report`""
    }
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

# RT64's Direct3D 12 renderer needs a Windows SDK whose d3d12.h has
# D3D12_HEAP_TYPE_GPU_UPLOAD: 10.0.26100 or newer (10.0.22621 does not).
$SdkComponent = 'Microsoft.VisualStudio.Component.Windows11SDK.26100'
function Find-WindowsSdk {
    $root = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\Include'
    if (-not (Test-Path $root)) { return $null }
    foreach ($dir in (Get-ChildItem -Path $root -Directory | Sort-Object Name -Descending)) {
        $header = Join-Path $dir.FullName 'um\d3d12.h'
        if ((Test-Path $header) -and (Select-String -Path $header -Pattern 'D3D12_HEAP_TYPE_GPU_UPLOAD' -SimpleMatch -Quiet)) {
            return $dir.Name
        }
    }
    return $null
}

$needGit = -not (Get-Command git -ErrorAction SilentlyContinue)
$vs = Find-VisualStudio
$needVs = -not $vs
$sdk = Find-WindowsSdk
$needSdk = -not $sdk

if ($needGit -or $needVs -or $needSdk) {
    if (-not (Get-Command winget -ErrorAction SilentlyContinue)) {
        Fail ('winget is missing. Install "App Installer" from the Microsoft Store, then run Play HALBERD.bat again.')
    }
    Write-Host ''
    Write-Host 'To build HALBERD this computer needs (free, from Microsoft and the Git project):' -ForegroundColor Cyan
    if ($needGit) { Write-Host '  - Git for Windows' }
    if ($needVs) { Write-Host '  - Visual Studio 2022 Build Tools with the C++ and Clang compilers (several GB; Windows asks for permission)' }
    if ($needSdk -and -not $needVs) { Write-Host '  - the Windows 11 SDK 10.0.26100, added to your Visual Studio (Windows asks for permission)' }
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
                  " --add $SdkComponent" +
                  ' --add Microsoft.VisualStudio.Component.VC.CMake.Project' +
                  ' --add Microsoft.VisualStudio.Component.VC.Llvm.Clang' +
                  ' --add Microsoft.VisualStudio.Component.VC.Llvm.ClangToolset'
        & winget install --id Microsoft.VisualStudio.2022.BuildTools -e --source winget --accept-package-agreements --accept-source-agreements --override $vsArgs
        $vs = Find-VisualStudio
        if (-not $vs) { Fail 'Visual Studio Build Tools did not install with the C++, Clang and CMake parts.' }
    }
    if (-not (Find-WindowsSdk)) {
        Say 'Adding the Windows 11 SDK 10.0.26100 to Visual Studio (this takes a few minutes)'
        $installer = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\setup.exe'
        if (Test-Path $installer) {
            $modifyArgs = "modify --installPath `"$vs`" --add $SdkComponent --passive --norestart --wait"
            try {
                Start-Process -FilePath $installer -ArgumentList $modifyArgs -Verb RunAs -Wait | Out-Null
            } catch {
                Write-Host "Visual Studio's installer did not run: $($_.Exception.Message)"
            }
        }
        if (-not (Find-WindowsSdk)) {
            # The SDK on its own, if Visual Studio's installer could not add it.
            & winget install --id Microsoft.WindowsSDK.10.0.26100 -e --source winget --accept-package-agreements --accept-source-agreements
        }
    }
    $sdk = Find-WindowsSdk
    if (-not $sdk) { Fail 'the Windows 11 SDK 10.0.26100 did not install.' }
}

# ---------------------------------------------------------------- the compiler environment

Say "Using Visual Studio at $vs, Windows SDK $sdk"
$vsDevCmd = Join-Path $vs 'Common7\Tools\VsDevCmd.bat'
if (-not (Test-Path $vsDevCmd)) { Fail "no VsDevCmd.bat in $vs" }
$envLines = & cmd.exe /c "`"$vsDevCmd`" -arch=amd64 -host_arch=amd64 -winsdk=$sdk -no_logo && set"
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

# ---------------------------------------------------------------- librashader

# The shader filters' library, built from its pinned source with Visual
# Studio's compiler (this environment) and a pinned Rust. If it fails,
# HALBERD is built without shader filters.
Say 'Building the shader filter library (a few minutes the first time)'
$librashader = ''
$lrsDir = Join-Path $Repo 'third_party\librashader-lib'
$lrsScript = (Join-Path $Repo 'recomp\tools\librashader.sh') -replace '\\', '/'
try {
    $lrsLines = @(& $bash $lrsScript ($lrsDir -replace '\\', '/') | ForEach-Object { Write-Host $_; $_ })
    if ($LASTEXITCODE -eq 0 -and $lrsLines.Count -gt 0) {
        # Its last line is the library's path (/c/... in Git Bash's form).
        $path = ([string]$lrsLines[-1]).Trim()
        if ($path -match '^/([a-zA-Z])/(.*)$') { $path = $Matches[1] + ':/' + $Matches[2] }
        if (-not (Test-Path $path)) { $path = Join-Path $lrsDir 'librashader.dll' }
        if (Test-Path $path) { $librashader = (Resolve-Path $path).Path }
    }
} catch {
    Write-Host $_.Exception.Message
}
if (-not $librashader) {
    Write-Host 'The shader filter library could not be built (see above): HALBERD is built without shader filters.' -ForegroundColor Yellow
}

# ---------------------------------------------------------------- build

# A build folder made with another Windows SDK (or by an older version of
# this script) is started over.
$SdkStamp = Join-Path $Build 'oneclick-windows-sdk.txt'
if ((Test-Path $Build) -and (-not (Test-Path $SdkStamp) -or (Get-Content $SdkStamp -Raw).Trim() -ne $sdk)) {
    Say 'Starting the build over (the Windows SDK changed)'
    Remove-Item -Recurse -Force $Build
}

Say 'Building HALBERD (the first time takes a while)'
& cmake -S (Join-Path $Repo 'recomp') -B $Build -G Ninja -DCMAKE_BUILD_TYPE=Release `
        -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl "-DHALBERD_LIBRASHADER=$librashader"
if ($LASTEXITCODE -ne 0) { Fail 'configuring the build failed (see above).' }
Set-Content -Path $SdkStamp -Value $sdk
& ninja -C $Build halberd-recomp
if ($LASTEXITCODE -ne 0) { Fail 'the build failed (see above).' }
if (-not (Test-Path $Exe)) { Fail "the build finished without $Exe" }
Set-Content -Path $Stamp -Value (Get-Head)

Start-Halberd
