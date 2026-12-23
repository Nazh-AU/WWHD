<#
WWHD setup for Windows: builds WWHD for the Switch 2 from your own copy of the game and lays out an SD card folder.

Easiest: double-click setup.bat in the top folder of WWHD and answer the questions.
Or, from PowerShell in that folder:

  .\setup.bat                                   asks for everything
  .\setup.bat -GameDir D:\WWHD\game             an extracted game (code\, content\, meta\)
  .\setup.bat -Image D:\WWHD\game.wux           a disc image (.wux or .wud): GAME.key next to it, and the Wii U
                                                common key in common.key next to it (or WIIU_COMMON_KEY)
  .\setup.bat -Wua D:\WWHD\game.wua             a Cemu archive (no keys)
  .\setup.bat -Fresh                            translate the game code again even if it is up to date
  .\setup.bat -Hd 2d                            make the HD textures without asking (step 7)
  .\setup.bat -NoHd                             no HD textures, and no question about them
  .\setup.bat -HdOnly                           only step 7 (the rest done before): HD textures for a build
                                                you already have; with -Hd 2d it also brings a pack up to date
  .\setup.bat -RebuildHd                        HD textures made again from the start

What it does (each step is skipped when it is already done):
  1. checks devkitPro (the Switch toolchain), Python 3.14 or newer, and the Python packages
  2. adds the ouncebrew package repository and installs libounce, ouncevk and libkaihen (the Switch 2 SDK)
  3. installs drako3d, libuam2rt and uam2 (Switch 2 graphics) from the WWHD build tools release
  4. checks your game (USA or EU, version 0) and translates its code to C (build\gen)
  5. builds build\switch2-dk\wwhd.nro
  6. writes build\sd\switch\wwhd\ (wwhd.nro and the game), ready to copy to the SD card
  7. optional: HD textures for the 2D art (menus, map, icons, HUD, text; 2x), made on this PC from your own game
     files (tools\hdpack): a trial run on a test picture first, then a question with the time it would take here.
     It downloads the upscaler (Real-ESRGAN) and texconv from their official releases.

Nothing from the game is downloaded or uploaded. What this makes contains the game (the HD textures too): it is for
your own console only. Do not share it.
#>
[CmdletBinding()]
param(
    [string]$GameDir,
    [string]$Image,
    [string]$Wua,
    [string]$DepsDir,
    [switch]$Fresh,
    [ValidateSet('', '2d')][string]$Hd = '',
    [switch]$NoHd,
    [switch]$HdOnly,
    [switch]$RebuildHd,
    [switch]$NoPause
)

# Native programs (bash, python, pacman) write progress and warnings to stderr. That must not stop the script, so
# a failing cmdlet stops it (the default below) and a program stops it only through an exit code checked here.
$ErrorActionPreference = 'Continue'
$PSDefaultParameterValues = @{ '*:ErrorAction' = 'Stop' }
Set-StrictMode -Version 1

# ---------------------------------------------------------------------------------------------------------------
# settings

# The WWHD build tools: drako3d, libuam2rt and uam2, prebuilt from ouncebrew's sources (licences inside each zip).
# No game files in them: only the Switch 2 graphics libraries and their shader compiler.
# libuam2rt and uam2 need tools/setup/patches/uam2-invariant-position.patch (in uam2's source tree: git apply), until
# uam2 has it: without it, `invariant gl_Position` has no effect on shaders compiled from SPIR-V, and surfaces drawn in
# several passes flicker (runtime/src/gfx/deko/shader_files.h).
$DepsRelease = 'https://github.com/Nazh-AU/WWHD/releases/download/build-tools-1'
$Deps = @(
    @{ Name = 'drako3d-switch2-prebuilt.zip'
       Sha256 = '202cc902a6f26fcb457bafce1670ca23d9a1cef04f16e54a214fcecc62f14239'
       Files = @('libounce\lib\libdrako3d.a', 'libounce\include\drako3d.h', 'portlibs\switch2\lib\libuam2rt.a') },
    @{ Name = 'uam2-windows.zip'
       Sha256 = '733806f5d9176c97df62a27fcd2b8d38ca2e6d24c8f726ad37faa7c580d247c6'
       Files = @('tools\bin\uam2.exe') }
)
# devkitPro's own packages the build uses (switch-dev is a group: pacman -Q cannot check it, so libnx and
# switch-tools stand for it in the check)
$DkpPackages = @('devkitA64', 'switch-dev', 'switch-cmake', 'switch-lz4', 'switch-zlib', 'deko3d', 'uam', 'cmake', 'make')
$DkpCheck = @('devkitA64', 'libnx', 'switch-tools', 'switch-cmake', 'switch-lz4', 'switch-zlib', 'deko3d', 'uam', 'cmake', 'make')
# the Switch 2 SDK, from ouncebrew's package repository (github.com/ouncebrew/pacman)
$OuncePackages = @('libounce', 'ouncevk', 'libkaihen')
$OunceServer = 'https://pkg.ouncebrew.org'
$OunceKey = 'DFEAE7FA965D1E6C0D41D4D75DB9FDBFA4A4DE29'
# Step 7 (HD textures): the official Real-ESRGAN NCNN release (realesrgan-ncnn-vulkan, MIT; its model
# realesr-animevideov3, BSD-3-Clause) and texconv from the official DirectXTex release (MIT). Downloaded by the
# player's setup, never shipped by us; each pinned by SHA-256 (the same files the port's own tests used).
$HdDownloads = @(
    @{ Name = 'realesrgan-ncnn-vulkan-20220424-windows.zip'
       What = 'the upscaler (Real-ESRGAN, official release v0.2.5.0, 46 MB)'
       Url = 'https://github.com/xinntao/Real-ESRGAN/releases/download/v0.2.5.0/realesrgan-ncnn-vulkan-20220424-windows.zip'
       Sha256 = 'abc02804e17982a3be33675e4d471e91ea374e65b70167abc09e31acb412802d'
       Dir = 'realesrgan'; Zip = $true
       Files = @('realesrgan-ncnn-vulkan.exe', 'models\realesr-animevideov3-x2.param', 'models\realesr-animevideov3-x2.bin') },
    @{ Name = 'texconv.exe'
       What = 'texconv (DirectXTex, official release may2026, 1 MB)'
       Url = 'https://github.com/microsoft/DirectXTex/releases/download/may2026/texconv.exe'
       Sha256 = 'dcfdec10244e02cf5037fba089c55fb7e1326b1c8181742d77d15fa5cb5eef06'
       Dir = 'texconv'; Zip = $false
       Files = @('texconv.exe') }
)

$Root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$Build = Join-Path $Root 'build'
$Total = 7

# ---------------------------------------------------------------------------------------------------------------
# helpers

function Say([string]$text) { Write-Host $text }
function Step([int]$n, [string]$text) { Write-Host ''; Write-Host ("[{0}/{1}] {2}" -f $n, $Total, $text) -ForegroundColor Cyan }
function Ok([string]$text) { Write-Host ('  OK: ' + $text) -ForegroundColor Green }
function Note([string]$text) { Write-Host ('  ' + $text) }
function Warn([string]$text) { Write-Host ('  WARNING: ' + $text) -ForegroundColor Yellow }
function Stop-Setup([string]$text) { throw ('SETUP: ' + $text) }

function Ask-YesNo([string]$question) {
    $a = ([string](Read-Host ('  ' + $question + ' [Y/n]'))).Trim()
    return ($a -eq '' -or $a -match '^[Yy]')
}

function Clean-Path([string]$p) {
    # a path dragged into the window comes with quotes around it
    if (-not $p) { return $p }
    return $p.Trim().Trim('"').Trim("'")
}

function Msys-Path([string]$p) {
    # C:\x\y becomes /c/x/y, for devkitPro's bash
    $p = $p.Replace('\', '/')
    if ($p -match '^([A-Za-z]):/(.*)$') { return '/' + $Matches[1].ToLower() + '/' + $Matches[2] }
    return $p
}

function Invoke-Native([string]$exe, [string[]]$arguments) {
    # runs a program with its output (stderr too) on screen and in the log; returns its exit code
    & $exe @arguments 2>&1 | ForEach-Object { Write-Host ([string]$_) }
    return $LASTEXITCODE
}

function Find-DevkitPro {
    $letters = @('C') + @([char[]]([int][char]'A'..[int][char]'Z') | Where-Object { $_ -ne 'C' })
    foreach ($letter in $letters) {
        $dir = "${letter}:\devkitPro"
        if (Test-Path "$dir\msys2\usr\bin\bash.exe") { return $dir }
    }
    return $null
}

function Find-Python {
    # py.exe (the Python launcher) knows every Python installed from python.org; else python.exe on PATH
    $candidates = @()
    if (Get-Command py -ErrorAction SilentlyContinue) {
        # (py -0p lists every Python it knows with its path, and writes nothing to stderr)
        foreach ($line in @(& py -0p)) {
            if ([string]$line -match '([A-Za-z]:\\.*python\.exe)') { $candidates += $Matches[1] }
        }
    }
    foreach ($c in @(Get-Command python -All -ErrorAction SilentlyContinue)) {
        if ($c.Source -notlike '*\WindowsApps\*') { $candidates += $c.Source }  # (the Store's stand-in only opens the Store)
    }
    $candidates += @(Get-ChildItem -Path 'C:\Python3*\python.exe', "$env:LOCALAPPDATA\Programs\Python\Python3*\python.exe" -ErrorAction SilentlyContinue | ForEach-Object { $_.FullName })
    foreach ($exe in $candidates) {
        $v = & $exe -c "import sys; print('%d.%d' % sys.version_info[:2])" 2>$null
        if ($LASTEXITCODE -eq 0 -and $v) {
            try { if ([version](([string]$v).Trim()) -ge [version]'3.14') { return $exe } } catch { }
        }
    }
    return $null
}

function Dkp-Bash([string]$command, [switch]$Quiet) {
    # runs a command in devkitPro's MSYS2 bash, in the WWHD folder (as make_sd.py does); returns its exit code
    $env:DEVKITPRO = '/opt/devkitpro'
    $env:CHERE_INVOKING = '1'
    $env:MSYS2_PATH_TYPE = 'inherit'
    $bash = Join-Path $script:Dkp 'msys2\usr\bin\bash.exe'
    Push-Location $Root
    try {
        # stderr joined to stdout inside bash, so PowerShell gets plain lines
        if ($Quiet) { & $bash -l -c "( $command ) >/dev/null 2>&1"; return $LASTEXITCODE }
        & $bash -l -c "( $command ) 2>&1" | ForEach-Object { Write-Host ([string]$_) }
        return $LASTEXITCODE
    } finally { Pop-Location }
}

# Python runs with -E -P (no PYTHON* variables, no script folder on the import path) but not -I: -I would also leave
# out the user's own packages folder, where pip puts pycryptodome and Pillow for a Python installed for one user.
function Run-Python([string[]]$arguments, [string]$what) {
    Note ('> python ' + ($arguments -join ' '))
    Push-Location $Root
    try { $rc = Invoke-Native $script:Py $arguments } finally { Pop-Location }
    if ($rc -ne 0) { Stop-Setup "$what failed (exit code $rc; see the messages above)" }
}

function Valid-GameFolder([string]$dir) {
    return ($dir -and (Test-Path (Join-Path $dir 'code\cking.rpx')) -and (Test-Path (Join-Path $dir 'content')) -and
            (Test-Path (Join-Path $dir 'meta\meta.xml')))
}

function Copy-Game([string]$from, [string]$to) {
    foreach ($part in @('code', 'content', 'meta')) {
        # robocopy copies only what changed (a second run takes seconds); its exit codes below 8 mean success
        & robocopy (Join-Path $from $part) (Join-Path $to $part) /E /NJH /NJS /NDL /NFL /NP /R:1 /W:1 | Out-Null
        if ($LASTEXITCODE -ge 8) { Stop-Setup "copying the game's $part folder failed (robocopy code $LASTEXITCODE)" }
    }
}

function Ask-NoYes([string]$question) {
    # the same question with no as the answer when Enter is pressed
    $a = ([string](Read-Host ('  ' + $question + ' [y/N]'))).Trim()
    return ($a -match '^[Yy]')
}

function Get-Pinned([string]$url, [string]$file, [string]$sha256) {
    # downloads $url to $file unless it is there with the right SHA-256; returns $null or what went wrong
    if ((Test-Path $file) -and (Get-FileHash -Algorithm SHA256 $file).Hash.ToLower() -eq $sha256) { return $null }
    $ProgressPreference = 'SilentlyContinue'  # (its progress bar makes Invoke-WebRequest many times slower)
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    try { Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile "$file.part" } catch { return $_.Exception.Message }
    if ((Get-FileHash -Algorithm SHA256 "$file.part").Hash.ToLower() -ne $sha256) {
        Remove-Item -Force "$file.part" -ErrorAction SilentlyContinue
        return 'it does not match its checksum (a broken download?)'
    }
    Move-Item -Force "$file.part" $file
    return $null
}

function Invoke-HdPython([string[]]$arguments) {
    # tools\hdpack\hdpack.py with texdump's MSYS2 libraries on PATH; returns the exit code (output on screen)
    $old = $env:PATH
    $env:PATH = (Join-Path $script:Dkp 'msys2\usr\bin') + ';' + $env:PATH
    Push-Location $Root
    try { return (Invoke-Native $script:Py (@('-E', '-P', 'tools\hdpack\hdpack.py') + $arguments)) }
    finally { Pop-Location; $env:PATH = $old }
}

function Invoke-HdTrial([string]$hdTools, [string]$hdWork, $gpu) {
    # the device check: hdpack.py trial; returns its JSON as an object, or $null
    $a = @('trial', '--tools', $hdTools, '--work', $hdWork)
    if ($null -ne $gpu) { $a += @('--gpu', [string]$gpu) }
    Push-Location $Root
    try { $out = @(& $script:Py -E -P 'tools\hdpack\hdpack.py' @a 2>$null) } finally { Pop-Location }
    $line = @($out | Where-Object { ([string]$_).StartsWith('{') }) | Select-Object -Last 1
    if (-not $line) { return $null }
    try { return ($line | ConvertFrom-Json) } catch { return $null }
}

function Make-HdTextures([string]$hdOut, [string]$hdWork, [string]$hdTools) {
    # step 7. Returns $true when the pack is made. A problem here never stops setup: the game is already built.
    Say '  Setup can make HD versions of the game''s 2D art (menus, map, icons, HUD and on-screen text) at twice'
    Say '  the resolution, from your own game files, on this PC. They are optional: the game plays the same without'
    Say '  them, and you can turn them on or off in the game''s settings menu (Video tab).'
    Say '  Setup first checks what this PC can do: it downloads the upscaler (Real-ESRGAN, 46 MB, official release)'
    Say '  and runs it once on a test picture it draws itself.'

    # free space: the work folder (about 2 GB) and the pack (about 250 MB)
    $drive = (Get-Item $Build).PSDrive
    if ($drive -and $drive.Free -lt 3GB) {
        Warn ('HD textures skipped: they need about 3 GB free on ' + $drive.Name + ': (' + [int]($drive.Free / 1MB) + ' MB free)')
        return $false
    }

    # Python's numpy (the checks and colour match); Pillow was checked in step 1
    & $script:Py -E -P -c "import importlib.util, sys; sys.exit(0 if all(importlib.util.find_spec(m) for m in ('numpy', 'PIL')) else 1)"
    if ($LASTEXITCODE -ne 0) {
        Note 'installing Python packages: numpy, pillow'
        $rc = Invoke-Native $script:Py @('-m', 'pip', 'install', '--user', '--disable-pip-version-check', 'numpy', 'pillow')
        if ($rc -ne 0) { Warn 'HD textures skipped: numpy could not be installed (see above)'; return $false }
    }

    # the programs, from their official releases (pinned by SHA-256)
    foreach ($t in $HdDownloads) {
        $dir = Join-Path $hdTools $t.Dir
        $have = $true
        foreach ($f in $t.Files) { if (-not (Test-Path (Join-Path $dir $f))) { $have = $false } }
        if ($have) { continue }
        New-Item -ItemType Directory -Force -Path $dir | Out-Null
        Note ('downloading ' + $t.What)
        $file = Join-Path $hdTools $t.Name
        $err = Get-Pinned $t.Url $file $t.Sha256
        if ($err) { Warn ('HD textures skipped: could not download ' + $t.Name + ': ' + $err); return $false }
        if ($t.Zip) {
            $tmp = Join-Path $hdTools 'unzip'
            Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
            Expand-Archive -Path $file -DestinationPath $tmp
            Copy-Item -Force (Join-Path $tmp '*.exe'), (Join-Path $tmp '*.dll') $dir
            New-Item -ItemType Directory -Force -Path (Join-Path $dir 'models') | Out-Null
            Copy-Item -Force (Join-Path $tmp 'models\realesr-animevideov3-x*') (Join-Path $dir 'models')
            Remove-Item -Recurse -Force $tmp
            Remove-Item -Force $file
        } else {
            Move-Item -Force $file (Join-Path $dir $t.Name)
        }
        foreach ($f in $t.Files) {
            if (-not (Test-Path (Join-Path $dir $f))) { Warn ('HD textures skipped: ' + $t.Name + ' has no ' + $f); return $false }
        }
    }

    # texdump: reads a texture the way the game's port does (the runtime's own address library), built here
    $texdump = Join-Path $hdTools 'texdump\texdump.exe'
    $src = Join-Path $Root 'tools\hdpack\wwhd\texdump.cpp'
    if (-not (Test-Path $texdump) -or (Get-Item $src).LastWriteTime -gt (Get-Item $texdump).LastWriteTime) {
        if ((Dkp-Bash 'command -v g++' -Quiet) -ne 0) {
            Note 'installing the C++ compiler into devkitPro''s MSYS2 (gcc, about 100 MB; once)'
            if ((Dkp-Bash 'pacman -S --needed --noconfirm gcc') -ne 0) { Warn 'HD textures skipped: gcc could not be installed (see above)'; return $false }
        }
        Note 'building texdump (a minute)'
        New-Item -ItemType Directory -Force -Path (Split-Path $texdump) | Out-Null
        $c = 'runtime/third_party/cemu'
        $cmd = "g++ -O2 -w -std=c++20 -DFMT_HEADER_ONLY -include $c/cemu_shim.h -I$c -I$c/Cafe -Iruntime/src " +
               "-Iruntime/third_party/fmt/include tools/hdpack/wwhd/texdump.cpp $c/Cafe/HW/Latte/LatteAddrLib/LatteAddrLib.cpp " +
               "$c/Cafe/HW/Latte/LatteAddrLib/LatteAddrLib_Coord.cpp -o '" + (Msys-Path $texdump) + "'"
        if ((Dkp-Bash $cmd) -ne 0 -or -not (Test-Path $texdump)) { Warn 'HD textures skipped: texdump did not build (see above)'; return $false }
    }

    # the device check
    $cards = @(Get-CimInstance Win32_VideoController -ErrorAction SilentlyContinue | ForEach-Object { $_.Name + ' (driver ' + $_.DriverVersion + ')' })
    if ($cards.Count) { Note ('graphics: ' + ($cards -join '; ')) }
    # The upscaler runs on any Vulkan device, built-in graphics included; hdpack.py trial tries each one and keeps the
    # fastest that works. (No CPU path: the official realesrgan-ncnn-vulkan has none; -g -1 is "invalid gpu device".)
    Note 'trial run on each Vulkan graphics device of this PC...'
    $trial = Invoke-HdTrial $hdTools $hdWork $null
    if ($trial -and $trial.devices) {
        foreach ($d in @($trial.devices)) {
            $n = if ($d.device) { $d.device } else { 'device ' + $d.gpu }
            if ($d.ok) { Note ($n + ': works (about ' + $d.estimate_min + ' minutes)') }
            else { Note ($n + ': did not work (' + $d.error + ')') }
        }
    }
    if (-not ($trial -and $trial.ok)) {
        if ($trial -and $trial.reason -eq 'no-vulkan') {
            Warn 'HD textures skipped: no Vulkan graphics device was found on this PC.'
            Note 'The upscaler runs on any graphics chip with a Vulkan driver, the processor''s built-in graphics too.'
            Note 'Installing the latest graphics driver from the chip''s maker (Intel, AMD or NVIDIA) usually adds Vulkan.'
        } else {
            $why = if ($trial -and $trial.error) { $trial.error } else { 'no result' }
            Warn ('HD textures skipped: the trial run did not work on any graphics device here (' + $why + ').')
            Note 'Installing the latest graphics driver from the chip''s maker (Intel, AMD or NVIDIA) may help.'
        }
        Note 'Then run: setup.bat -HdOnly'
        return $false
    }
    $gpu = $trial.gpu
    Ok ('using ' + $trial.device + ' (trial run ' + $trial.seconds + ' s)')
    Say ('  Estimate on this PC: about ' + $trial.estimate_min + ' minutes; about 250 MB on the SD card, and about 2 GB')
    Say '  here while it runs. You can stop with Ctrl+C and run setup.bat -HdOnly later: finished textures are kept.'
    $yes = [bool]$Hd -or (Ask-YesNo 'Make the HD textures now?')
    if (-not $yes) {
        Note 'skipped. To make them later: setup.bat -HdOnly'
        return $false
    }

    $a = @('build', '--game', (Join-Path $GameDir 'content'), '--tools', $hdTools, '--work', $hdWork, '--out', $hdOut)
    if ($null -ne $gpu) { $a += @('--gpu', [string]$gpu) }
    if ($RebuildHd) { $a += '--rebuild' }
    $t0 = Get-Date
    $rc = Invoke-HdPython $a
    if ($rc -ne 0) {
        Warn ('HD textures stopped (exit code ' + $rc + '; see above). Run setup.bat -HdOnly to continue: finished textures are kept.')
        return $false
    }
    Ok ($hdOut + ' (' + [int]((Get-Date) - $t0).TotalMinutes + ' min)')
    $size = (Get-ChildItem -Recurse -File $hdWork -ErrorAction SilentlyContinue | Measure-Object Length -Sum).Sum
    if ($size -and -not $Hd -and (Ask-NoYes ('Delete the work folder ' + $hdWork + ' (' + [int]($size / 1MB) + ' MB)? The pack is kept; a later update then redoes every texture.'))) {
        Remove-Item -Recurse -Force $hdWork
        Ok 'work folder deleted'
    }
    return $true
}

# ---------------------------------------------------------------------------------------------------------------

New-Item -ItemType Directory -Force -Path $Build | Out-Null
$log = Join-Path $Build 'setup.log'
try { Start-Transcript -Path $log -Force | Out-Null } catch { }

$failed = $false
try {
    Say ''
    Say 'WWHD setup (Switch 2)'
    Say ('  folder: ' + $Root)
    if (-not (Test-Path (Join-Path $Root 'tools\switch\build.sh'))) {
        Stop-Setup 'this is not the WWHD folder (no tools\switch\build.sh). Run setup.bat from the top folder of WWHD.'
    }

    # -------------------------------------------------------------------------------------------------------
    # the question first, so the long part runs without anyone watching
    $sources = @(@($GameDir, $Image, $Wua) | Where-Object { $_ })
    if ($sources.Count -gt 1) { Stop-Setup 'give only one of -GameDir, -Image or -Wua' }
    if ($sources.Count -eq 0) {
        $here = Join-Path $Root 'game'
        if (Valid-GameFolder $here) {
            $GameDir = $here
            Say ('  game: ' + $here + ' (found in the WWHD folder)')
        } else {
            Say ''
            Say '  Where is your game? Drag one of these into this window, then press Enter:'
            Say '    - the extracted game folder (the one with code, content and meta in it)'
            Say '    - a disc image (.wux or .wud), with GAME.key and common.key next to it'
            Say '    - a Cemu archive (.wua)'
            $p = Clean-Path (Read-Host '  Game')
            if (-not $p) { Stop-Setup 'no game given' }
            if (Test-Path $p -PathType Container) { $GameDir = $p }
            elseif ($p -match '\.wua$') { $Wua = $p }
            elseif ($p -match '\.(wux|wud)$') { $Image = $p }
            else { Stop-Setup "not a game folder, .wux, .wud or .wua: $p" }
        }
    }
    if ($GameDir) { $GameDir = (Resolve-Path (Clean-Path $GameDir)).Path }
    if ($Image) { $Image = (Resolve-Path (Clean-Path $Image)).Path }
    if ($Wua) { $Wua = (Resolve-Path (Clean-Path $Wua)).Path }

    # -------------------------------------------------------------------------------------------------------
    Step 1 'devkitPro and Python'
    $script:Dkp = Find-DevkitPro
    if (-not $script:Dkp) {
        Say ''
        Say '  devkitPro is not installed. It is the free toolchain Switch homebrew is built with.'
        Say '  1. Download its installer (devkitProUpdater-X.Y.Z.exe) from'
        Say '     https://github.com/devkitPro/installer/releases/latest'
        Say '  2. Run it, keep the default folder (C:\devkitPro), and tick "Switch Development".'
        Say '  3. When it is done, run setup.bat again.'
        try { Start-Process 'https://github.com/devkitPro/installer/releases/latest' } catch { }
        Stop-Setup 'devkitPro is needed first'
    }
    Ok ('devkitPro in ' + $script:Dkp)

    $script:Py = Find-Python
    if (-not $script:Py) {
        Say '  Python 3.14 or newer is not installed.'
        if ((Get-Command winget -ErrorAction SilentlyContinue) -and (Ask-YesNo 'Install Python 3.14 now (with winget, for your user only)?')) {
            Invoke-Native 'winget' @('install', '--id', 'Python.Python.3.14', '--scope', 'user',
                                     '--accept-package-agreements', '--accept-source-agreements') | Out-Null
            $script:Py = Find-Python
        }
        if (-not $script:Py) {
            Say '  Install Python 3.14 from https://www.python.org/downloads/ (tick "Add python.exe to PATH"),'
            Say '  then run setup.bat again.'
            Stop-Setup 'Python 3.14 or newer is needed'
        }
    }
    Ok ('Python: ' + $script:Py)

    $mods = @{ 'PIL' = 'pillow' }  # step 7 (HD textures); it checks again
    if ($Image) { $mods['Crypto'] = 'pycryptodome' }  # opening the disc image
    $missing = @()
    foreach ($m in $mods.Keys) {
        # (find_spec prints nothing either way: a failed import's traceback on stderr shows as a red PowerShell error)
        & $script:Py -E -P -c "import importlib.util, sys; sys.exit(0 if importlib.util.find_spec('$m') else 1)"
        if ($LASTEXITCODE -ne 0) { $missing += $mods[$m] }
    }
    if ($missing.Count -gt 0) {
        Note ('installing Python packages: ' + ($missing -join ', '))
        $rc = Invoke-Native $script:Py (@('-m', 'pip', 'install', '--user', '--disable-pip-version-check') + $missing)
        if ($rc -ne 0) {
            if ($missing -contains 'pycryptodome') { Stop-Setup 'pycryptodome could not be installed (it opens the disc image)' }
            Warn 'Pillow could not be installed: step 7 (HD textures) tries again'
        }
    }
    Ok 'Python packages'

    # -------------------------------------------------------------------------------------------------------
    Step 2 'the Switch toolchain and the Switch 2 SDK (devkitPro packages)'
    # (-HdOnly: steps 2, 3, 5 and 6 and the translation were done by an earlier run)
    if ($HdOnly) { Note 'skipped (-HdOnly)' } else {
        $want = @($DkpPackages + $OuncePackages)
        if ((Dkp-Bash ('pacman -Q ' + (@($DkpCheck + $OuncePackages) -join ' ')) -Quiet) -eq 0) {
            Ok 'all installed'
        } else {
            $conf = Join-Path $script:Dkp 'msys2\etc\pacman.conf'
            if (-not (Select-String -Path $conf -Pattern '^\[ounce\]' -Quiet)) {
                Note 'adding the ouncebrew package repository (pkg.ouncebrew.org: the Switch 2 SDK)'
                $cmd = "set -e; cd /tmp; curl -fsSLO $OunceServer/ounce.gpg; pacman-key --add ounce.gpg; " +
                       "pacman-key --lsign-key $OunceKey; printf '\n[ounce]\nServer = $OunceServer\n' >> /etc/pacman.conf"
                if ((Dkp-Bash $cmd) -ne 0) { Stop-Setup 'the ouncebrew repository could not be added (see above)' }
            }
            # a full update first (-Syu), as devkitPro asks: installing new packages over old ones (-Sy alone) can leave
            # programs such as cmake without the libraries they need. Twice, since an update of MSYS2's own core stops
            # after that part.
            Note 'updating devkitPro and installing (a few hundred MB the first time)'
            Dkp-Bash 'pacman -Syu --noconfirm' | Out-Null
            if ((Dkp-Bash ('pacman -Syu --needed --noconfirm ' + ($want -join ' '))) -ne 0) {
                Stop-Setup ('pacman could not install the packages. Open MSYS2 from the devkitPro folder of the Start menu, ' +
                            'run: pacman -Syu  (again if it asks you to close the window), then run setup.bat again')
            }
            Ok 'installed'
        }
        if (-not (Test-Path (Join-Path $script:Dkp 'libounce\switch2_rules'))) { Stop-Setup 'libounce did not install (no libounce\switch2_rules)' }

    }

    # -------------------------------------------------------------------------------------------------------
    Step 3 'Switch 2 graphics: drako3d, libuam2rt and uam2'
    if ($HdOnly) { Note 'skipped (-HdOnly)' } else {
        foreach ($d in $Deps) {
            $have = $true
            foreach ($f in $d.Files) { if (-not (Test-Path (Join-Path $script:Dkp $f))) { $have = $false } }
            if ($have) { Ok ($d.Name + ' (already installed)'); continue }
            if ($DepsDir) {
                $zip = Join-Path (Clean-Path $DepsDir) $d.Name
            } else {
                $zip = Join-Path $Build $d.Name
                if (-not (Test-Path $zip)) {
                    Note ('downloading ' + $d.Name)
                    $ProgressPreference = 'SilentlyContinue'  # (its progress bar makes Invoke-WebRequest many times slower)
                    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
                    try { Invoke-WebRequest -UseBasicParsing -Uri "$DepsRelease/$($d.Name)" -OutFile "$zip.part" }
                    catch { Stop-Setup ('could not download ' + $d.Name + ': ' + $_.Exception.Message) }
                    Move-Item -Force "$zip.part" $zip
                }
            }
            if (-not (Test-Path $zip)) { Stop-Setup ('not found: ' + $zip) }
            if ((Get-FileHash -Algorithm SHA256 $zip).Hash.ToLower() -ne $d.Sha256) {
                if (-not $DepsDir) { Remove-Item -Force $zip -ErrorAction SilentlyContinue }
                Stop-Setup ($d.Name + ' does not match its checksum (a broken download?): run setup.bat again')
            }
            $tmp = Join-Path $Build ('deps-' + [IO.Path]::GetFileNameWithoutExtension($d.Name))
            Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
            Expand-Archive -Path $zip -DestinationPath $tmp
            # merged into devkitPro, where "make install" would have put them (robocopy: exit codes below 8 mean success)
            & robocopy (Join-Path $tmp 'devkitPro') $script:Dkp /E /NJH /NJS /NDL /NFL /NP /R:1 /W:1 | Out-Null
            if ($LASTEXITCODE -ge 8) { Stop-Setup ('could not copy ' + $d.Name + ' into ' + $script:Dkp + ' (robocopy code ' + $LASTEXITCODE + ')') }
            Remove-Item -Recurse -Force $tmp
            foreach ($f in $d.Files) { if (-not (Test-Path (Join-Path $script:Dkp $f))) { Stop-Setup ($d.Name + ' did not install ' + $f) } }
            Ok ($d.Name + ' installed into ' + $script:Dkp)
        }

    }

    # -------------------------------------------------------------------------------------------------------
    Step 4 'your game, and translating its code to C'
    if ($Image -or $Wua) {
        $dst = Join-Path $Build 'sd-game'
        $part = "$dst.partial"
        if (Valid-GameFolder $dst) {
            Ok ('already extracted: ' + $dst)
        } else {
            Remove-Item -Recurse -Force $part -ErrorAction SilentlyContinue
            if ($Image) {
                $key = [IO.Path]::ChangeExtension($Image, '.key')
                if (-not (Test-Path $key)) { Stop-Setup "the disc key was not found: put it next to the image as $key" }
                Run-Python @('-E', '-P', 'tools\wudextract.py', $Image, 'extract', $part) 'extracting the disc image'
            } else {
                Run-Python @('-E', '-P', 'tools\wuaextract.py', $Wua, 'extract', $part) 'extracting the .wua'
            }
            if (-not (Valid-GameFolder $part)) { Stop-Setup 'the extracted files are incomplete (no code\cking.rpx, content or meta\meta.xml)' }
            Remove-Item -Recurse -Force $dst -ErrorAction SilentlyContinue
            Move-Item $part $dst
        }
        $GameDir = $dst
    }
    if (-not (Valid-GameFolder $GameDir)) { Stop-Setup "$GameDir is not an extracted game (code\cking.rpx, content, meta\meta.xml)" }
    Note $GameDir

    # make_sd.py's checks: version 0 of the USA or EU game, and its files against that version's list
    $check = @'
import os, sys
sys.dont_write_bytecode = True
root, game = sys.argv[1], sys.argv[2]
sys.path[:0] = [os.path.join(root, "tools", "installer"), os.path.join(root, "tools", "switch")]
import setup, game_files
try:
    build = setup.check_game_version(game)
except setup.SetupError as e:
    sys.exit("  " + str(e))
print("  OK: The Wind Waker HD (%s), version 0" % build.name)
problems = game_files.check(game, build.name)
if problems and any(problems):
    print("  WARNING: game files missing or damaged: %d" % sum(len(p) for p in problems))
    for line in game_files.report(problems):
        print("    " + line)
    print("  The game may crash where it needs them. Dump or extract the game again.")
'@
    $checkFile = Join-Path $Build 'setup_check.py'
    Set-Content -Path $checkFile -Value $check -Encoding ASCII
    if ((Invoke-Native $script:Py @('-E', '-P', $checkFile, $Root, $GameDir)) -ne 0) { Stop-Setup 'this game cannot be used (see above)' }

    if ($HdOnly) { Note 'skipped (-HdOnly)' } else {
        # build\gen is made again when it is missing, when the translator changed since, for another game, or with
        # -Fresh. Plain recomp.py, as the WWHD builds are made: the frame-rate work needs every frame hook, so not
        # make_sd.py's players' code, which leaves some out.
        $gen = Join-Path $Build 'gen'
        $table = Join-Path $gen 'table.c'
        $stamp = Join-Path $gen 'setup-game.txt'
        $rpx = Join-Path $GameDir 'code\cking.rpx'
        $rpxHash = (Get-FileHash -Algorithm SHA256 $rpx).Hash
        $redo = $Fresh -or -not (Test-Path $table)
        if (-not $redo) {
            $made = (Get-Item $table).LastWriteTime
            $newer = @(Get-ChildItem -Recurse -File (Join-Path $Root 'tools\recomp') | Where-Object { $_.LastWriteTime -gt $made }) | Select-Object -First 1
            if ($newer) { $redo = $true; Note ('the translator changed (' + $newer.Name + '): translating again') }
            elseif ((Test-Path $stamp) -and ((Get-Content $stamp -Raw).Trim() -ne $rpxHash)) { $redo = $true; Note 'another game: translating again' }
        }
        if ($redo) {
            Note 'translating (a minute or two)'
            Remove-Item -Recurse -Force $gen -ErrorAction SilentlyContinue
            Run-Python @('-E', '-P', 'tools\recomp\recomp.py', $rpx, $gen) 'translating the game code'
            Set-Content -Path $stamp -Value $rpxHash -Encoding ASCII
            Ok 'build\gen'
        } else {
            Ok 'build\gen is up to date'
        }

    }

    # -------------------------------------------------------------------------------------------------------
    Step 5 'building wwhd.nro (10 to 30 minutes the first time, a few minutes after that)'
    if ($HdOnly) { Note 'skipped (-HdOnly)' } else {
        $nro = Join-Path $Build 'switch2-dk\wwhd.nro'
        $env:WWHD_PYTHON = Msys-Path $script:Py
        if ((Dkp-Bash 'bash tools/switch/build.sh --switch2') -ne 0) { Stop-Setup 'the build failed (see the errors above)' }
        if (-not (Test-Path $nro)) { Stop-Setup "the build made no $nro" }
        Ok $nro

    }

    # -------------------------------------------------------------------------------------------------------
    Step 6 'the SD card folder'
    if ($HdOnly) { Note 'skipped (-HdOnly)' } else {
        $wwhd = Join-Path $Build 'sd\switch\wwhd'
        New-Item -ItemType Directory -Force -Path $wwhd | Out-Null
        Copy-Item -Force $nro (Join-Path $wwhd 'wwhd.nro')
        Copy-Game $GameDir (Join-Path $wwhd 'game')
        Ok $wwhd

    }

    # -------------------------------------------------------------------------------------------------------
    Step 7 'HD textures (optional)'
    $hdOut = Join-Path $Build 'sd\switch\wwhd\hd2d\2x'
    $hdWork = Join-Path $Build 'hd'
    $hdTools = Join-Path $Build 'hdtools'
    $hdMade = $false
    if ($NoHd) {
        Note 'skipped (-NoHd)'
    } elseif ((Test-Path (Join-Path $hdOut 'pack.json')) -and -not $Hd -and -not $RebuildHd) {
        Ok ('already made: ' + $hdOut)
        Note 'To bring it up to date after an update of WWHD: setup.bat -HdOnly -Hd 2d (finished textures are kept).'
        $hdMade = $true
    } else {
        $hdMade = Make-HdTextures $hdOut $hdWork $hdTools
    }

    Say ''
    Write-Host 'Done.' -ForegroundColor Green
    Say ('  Copy the contents of ' + (Join-Path $Build 'sd') + ' to the root of the SD card (by card reader or FTP),')
    Say '  so the card has switch/wwhd/wwhd.nro and switch/wwhd/game/. The game folder only needs copying once;'
    Say '  after a rebuild, wwhd.nro is enough. Saves and settings already on the card are kept.'
    Say '  On the Switch 2 (kaiHEN): hold R while starting a game to open the Homebrew Menu, then pick Wind Waker HD.'
    Say '  The first time, the console prepares the graphics as you play, so expect some stutter at first.'
    if ($hdMade) {
        Say '  HD textures: they are in build\sd too (switch\wwhd\hd2d\2x), so they go to the card with the rest. In the'
        Say '  game, hold Minus for half a second to open the settings menu, then Video tab, HD 2D art: 2x. After a later'
        Say '  run, crc.txt in that folder lists every file with its checksum, so you can copy only the files that changed.'
    }
    Say '  These files contain the game: they are for your own console only. Do not share them.'
} catch {
    $failed = $true
    $msg = [string]$_.Exception.Message
    Write-Host ''
    if ($msg.StartsWith('SETUP: ')) { Write-Host ('setup stopped: ' + $msg.Substring(7)) -ForegroundColor Red }
    else { Write-Host ('setup stopped: ' + $msg) -ForegroundColor Red; Write-Host $_.ScriptStackTrace }
} finally {
    try { Stop-Transcript | Out-Null } catch { }
}
if ($failed) { Write-Host ('The log is in ' + $log + ' (attach it when you report a problem).') }
if (-not $NoPause) { Read-Host 'Press Enter to close' | Out-Null }
if ($failed) { exit 1 }
