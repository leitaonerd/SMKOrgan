# SPDX-License-Identifier: GPL-3.0-only
# Build the SMKOrgan (Giubiasco) interactive SMK-37 Pro WebAssembly browser simulator on Windows.
[CmdletBinding()]
param(
    [string]$SampleSet = "",
    [string]$OutDir = "build/emu",
    [string]$Emcc = $env:EMCC
)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $root

function Resolve-Emcc([string]$hint) {
    if ($hint -and (Test-Path -LiteralPath $hint)) { return $hint }
    $cmd = Get-Command emcc -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $candidates = @()
    if ($env:EMSDK) { $candidates += (Join-Path $env:EMSDK "upstream\emscripten\emcc.bat") }
    $candidates += @(
        "X:\Rafael\Documents\emscipten\emsdk\upstream\emscripten\emcc.bat",
        "$HOME\emsdk\upstream\emscripten\emcc.bat",
        "C:\emsdk\upstream\emscripten\emcc.bat"
    )
    foreach ($c in $candidates) {
        if ($c -and (Test-Path -LiteralPath $c)) { return $c }
    }
    throw "Emscripten (emcc) not found. Activate emsdk, set `$env:EMSDK / `$env:EMCC, or pass -Emcc <path-to-emcc.bat>."
}

$emccBin = Resolve-Emcc $Emcc

if ($SampleSet) {
    Write-Host "Building Giubiasco v0.2 ADPCM ROM from: $SampleSet"
    python tools/build_adpcm_bank.py --sample-set "$SampleSet" --report
    if ($LASTEXITCODE -ne 0) { throw "build_adpcm_bank.py failed" }
} elseif (!(Test-Path "firmware/src/giubiasco_rom.h")) {
    throw "firmware/src/giubiasco_rom.h not found. Pass -SampleSet <path-to-Giubiasco_GrandOrgue> to generate it."
}

if (!(Test-Path "build/gen/felucca_tables.h") -or !(Test-Path "build/gen/ui_fonts.h")) {
    New-Item -ItemType Directory -Force -Path "build/gen" | Out-Null
    python tools/gen_aa_font.py build/gen/ui_fonts.h --preset inter-tight
    python tools/gen_aa_icons.py build/gen/ui_icons.h
    python tools/gen_aa_keycaps.py build/gen/ui_keycaps.h
    python tools/gen_ui_palettes.py build/gen/ui_palettes.h
    python tools/gen_tables.py build/gen/felucca_tables.h
}

New-Item -ItemType Directory -Force -Path "$OutDir/fonts" | Out-Null

$coreH = Get-Content -Raw "firmware/src/core.h"
$ver = "v0.1.0-giubiasco"
if ($coreH -match '#define ORGANVAVE_VERSION "([^"]+)"') { $ver = $Matches[1] }

Write-Host "Compiling SMKOrgan ($ver) via $emccBin -> $OutDir/felucca.wasm ..."
& $emccBin `
    "-O2" "-ffp-contract=off" "-std=gnu99" "-Wall" "-Wno-unused-function" "-Wno-unused-variable" "-Wno-unused-parameter" `
    "-DBOARD_SMK37=1" `
    "-Ibuild/gen" "-Ifirmware/src" "-Iweb/emu/wasi_shim" `
    "-sSTANDALONE_WASM=1" "-sPURE_WASI=0" "--no-entry" `
    "-sINITIAL_MEMORY=33554432" "-sSTACK_SIZE=1048576" `
    "-Wl,--export-dynamic" `
    "web/emu/felucca_web.c" "-o" "$OutDir/felucca.wasm"
if ($LASTEXITCODE -ne 0) { throw "emcc failed ($LASTEXITCODE)" }

$html = (Get-Content -Raw "web/emu/smk/index.html" -Encoding UTF8).Replace("@VERSION@", "SMKOrgan $ver").Replace("@PREVIEW@", "")
[IO.File]::WriteAllText((Join-Path $root "$OutDir/index.html"), $html, (New-Object Text.UTF8Encoding $false))
Copy-Item "web/emu/smk/worklet.js" "$OutDir/worklet.js" -Force
Copy-Item "web/emu/fonts/DotGothic16-subset.woff" "$OutDir/fonts/" -Force
Copy-Item "web/emu/fonts/OFL.txt" "$OutDir/fonts/" -Force

$sz = (Get-Item "$OutDir/felucca.wasm").Length
Write-Host "OK: $OutDir/felucca.wasm ($sz bytes) + index.html + worklet.js"
Write-Host "Run: python -m http.server -d $OutDir 8790  -> open http://localhost:8790/"
