# One-shot build of the GDI (software rendering) version. See GDI_BUILD.md.
$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
Set-Location $root

function Run {
    $exe, $rest = $args
    $rest = @($rest)   # a lone string would otherwise be splatted character by character
    & $exe @rest
    if ($LASTEXITCODE -ne 0) { throw "FAILED ($LASTEXITCODE): $args" }
}
function CloneAt($url, $dir, $sha) {
    if (-not (Test-Path "$dir\.git")) {
        if (Test-Path $dir) { Remove-Item -Recurse -Force $dir }
        Run git clone -c core.autocrlf=false -c core.eol=lf $url $dir
        Run git -C $dir checkout -q $sha
    }
}

# ---- 0. prerequisites ------------------------------------------------------
if (-not (Test-Path "baserom.z64")) { throw "Put your own US v1.0 ROM here as baserom.z64" }
if ((Get-FileHash baserom.z64 -Algorithm MD5).Hash -ne "ed1378bc12115f71209a77844965ba50") {
    throw "baserom.z64 is not US v1.0 in .z64 byte order (MD5 mismatch)"
}
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw "Install Visual Studio 2022 with C++ and Clang tools" }
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw "No Visual Studio installation with C++ tools found" }
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { Set-Item "env:$($matches[1])" $matches[2] }
}
$env:PATH = "$vs\VC\Tools\Llvm\x64\bin;$env:PATH"
foreach ($tool in "git", "cmake", "ninja", "clang-cl") {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) { throw "$tool not found on PATH" }
}

# ---- fast path: everything already built, so only rebuild changed sources ----
# Use "build_gdi.bat -Full" to force the complete setup checks.
if (($args -notcontains "-Full") -and (Test-Path "build\build.ninja") -and (Test-Path "generated\lookup.cpp")) {
    Run cmake --build build --target PokemonStadiumRecomp
    Copy-Item baserom.z64 build\baserom.z64 -Force
    Write-Host "`nDone: build\PokemonStadiumRecomp.exe"
    return
}

# ---- 1. dependencies (versions this was checked against) -------------------
New-Item -ItemType Directory -Force lib | Out-Null
$rt = "lib\N64ModernRuntime"
CloneAt https://github.com/mstan/N64ModernRuntime.git $rt d4bf882
Run git -C $rt submodule update --init N64Recomp thirdparty/miniz thirdparty/o1heap thirdparty/xxHash
$nr = "$rt\N64Recomp"
Run git -C $nr checkout -q 2b949c5c3f1c41dd76023e7626a6302a4a262a8a
# Not recursive on purpose: the ares submodule points at an unavailable commit.
Run git -C $nr submodule update --init lib/rabbitizer lib/ELFIO lib/fmt lib/tomlplusplus lib/sljit

CloneAt https://github.com/pret/pokestadium.git disasm 756f7e332ee3837ead17197276cebc071108e8c6
# Windows PowerShell turns redirected stderr into an error under "Stop".
$ErrorActionPreference = "Continue"
git -C disasm apply --reverse --check --ignore-whitespace ..\tools\disasm_fragment78_split.patch 2>$null
$patched = ($LASTEXITCODE -eq 0)
$ErrorActionPreference = "Stop"
if (-not $patched) {
    Run git -C disasm apply --ignore-whitespace ..\tools\disasm_fragment78_split.patch
}

# ---- 2. disassembly ELF (needs Linux tools, so runs in WSL) ----------------
if (Test-Path "pokestadium-us.elf") {
    # Built separately on Ubuntu with ubuntu_build_elf.sh.
    New-Item -ItemType Directory -Force disasm\build | Out-Null
    Copy-Item pokestadium-us.elf disasm\build\pokestadium-us.elf -Force
}
if (-not (Test-Path "disasm\build\pokestadium-us.elf")) {
    if (-not (Get-Command wsl -ErrorAction SilentlyContinue)) {
        throw "Build pokestadium-us.elf with ubuntu_build_elf.sh and put it next to this script"
    }
    New-Item -ItemType Directory -Force disasm\baseroms\us | Out-Null
    Copy-Item baserom.z64 disasm\baseroms\us\baserom.z64 -Force
    Run wsl --cd $root bash tools/build_elf.sh
}

# ---- 3. recompile the game into generated\ (skipped once done) -------------
if (-not (Test-Path "generated\lookup.cpp")) {
    Run cmake -S $nr -B build-recomp -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl
    Run cmake --build build-recomp --target N64RecompCLI
    New-Item -ItemType Directory -Force generated | Out-Null
    Run .\build-recomp\N64Recomp.exe game.toml
    if (-not (Test-Path "generated\lookup.cpp")) { throw "N64Recomp did not produce generated\lookup.cpp (see its output above)" }
} else {
    Write-Host "generated\ already exists - skipping recompilation (delete the folder to redo it)"
}

# ---- 4. build the game -----------------------------------------------------
if (-not (Test-Path "build\build.ninja")) {
    Run cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DPSR_RENDERER_GDI=ON
}
Run cmake --build build --target PokemonStadiumRecomp
Copy-Item baserom.z64 build\baserom.z64 -Force
Write-Host "`nDone: build\PokemonStadiumRecomp.exe"
