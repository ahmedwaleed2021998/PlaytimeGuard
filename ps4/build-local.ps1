param(
    [Parameter(Mandatory = $true)][string]$SdkDir,
    [Parameter(Mandatory = $true)][string]$LlvmBin,
    [string]$OutDir = ""
)

# Builds the PS4 payload ELFs on Windows without Docker, using a normal LLVM
# toolchain and the ps4-payload-dev SDK sysroot.
#   .\build-local.ps1 -SdkDir C:\ps4-payload-sdk -LlvmBin C:\llvm\bin
# The resulting payloads are copied to ..\dist\ps4 by default.

$ErrorActionPreference = "Stop"
$ProjectDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$SdkDir = (Resolve-Path -LiteralPath $SdkDir).Path
$LlvmBin = (Resolve-Path -LiteralPath $LlvmBin).Path
if (-not $OutDir) { $OutDir = Join-Path (Split-Path -Parent $ProjectDir) "dist\ps4" }
if (-not (Test-Path (Join-Path $SdkDir "target\lib\crt1.o"))) {
    throw "PS4 payload SDK not found in $SdkDir (expected target\lib\crt1.o)."
}

$Clang = Join-Path $LlvmBin "clang.exe"
$Strip = Join-Path $LlvmBin "llvm-strip.exe"
$Nm = Join-Path $LlvmBin "llvm-nm.exe"
if (-not (Test-Path $Clang)) { $Clang = Join-Path $LlvmBin "clang-23.exe" }
foreach ($tool in @($Clang, $Strip, $Nm)) {
    if (-not (Test-Path $tool)) { throw "Missing LLVM tool: $tool" }
}
# clang targets x86_64-scie-ps4 invoke a linker named orbis-ld.
$OrbisLd = Join-Path $LlvmBin "orbis-ld.exe"
if (-not (Test-Path $OrbisLd)) {
    $Lld = Join-Path $LlvmBin "ld.lld.exe"
    if (-not (Test-Path $Lld)) { throw "Missing ld.lld.exe in $LlvmBin" }
    Copy-Item -LiteralPath $Lld -Destination $OrbisLd -Force
}

function To-Fwd([string]$p) { return $p.Replace('\', '/') }
$sdk = To-Fwd $SdkDir
$llvm = To-Fwd $LlvmBin
$proj = To-Fwd $ProjectDir
$env:PATH = "$LlvmBin;$env:PATH"

$Common = @(
    "-std=c11", "-O2", "-g", "-Wall", "-Wextra", "-Werror",
    "-D_FILE_OFFSET_BITS=64",
    "-I$proj/service", "-I$proj/.deps/cjson",
    "--target=x86_64-scie-ps4",
    "-fno-stack-protector", "-fno-plt", "-femulated-tls",
    "-ffunction-sections", "-fdata-sections",
    "-isysroot", $sdk,
    "-isystem", "$sdk/target/include",
    "-L", "$sdk/target/lib",
    "-B", $llvm,
    "-Wl,-m,elf_x86_64", "-Wl,-pie",
    "-Wl,-T,$sdk/ldscripts/elf_x86_64.x",
    "-Wl,--eh-frame-hdr", "-Wl,-z,max-page-size=0x4000",
    "-Wl,--gc-sections", "-Wl,--sysroot=$sdk"
)
$LinkTail = @(
    "$sdk/target/lib/crt1.o",
    "-lkernel_web", "-lc", "-lSceLibcInternal", "-lSceNet", "-lpthread"
)

function Build-Elf([string[]]$Sources, [string]$Output, [string[]]$Extra = @()) {
    $relative = $Output.Substring($ProjectDir.Length + 1)
    $outFwd = "$proj/$relative"
    $all = @() + $Common + $Extra + $Sources + $LinkTail + @("-o", $outFwd)
    Write-Host "Compiling $relative ..."
    & $Clang @all
    if ($LASTEXITCODE -ne 0) { throw "clang failed for $relative" }
    & $Strip --strip-unneeded $outFwd
    if ($LASTEXITCODE -ne 0) { throw "strip failed for $relative" }
}

Push-Location -LiteralPath $ProjectDir
try {
    New-Item -ItemType Directory -Force -Path "build" | Out-Null
    Build-Elf @("$proj/service/starter_main.c") "$ProjectDir\build\playtime_guard_starter.elf"
    Build-Elf @(
        "$proj/service/guard_engine.c", "$proj/service/state_io.c", "$proj/service/http_api.c",
        "$proj/service/sha256.c", "$proj/service/autoboot.c", "$proj/service/main.c",
        "$proj/service/platform_ps4.c", "$proj/service/ps4_modules.c", "$proj/service/remote.c",
        "$proj/.deps/cjson/cJSON.c"
    ) "$ProjectDir\build\playtime_guard_runtime.elf"
    Build-Elf @(
        "$proj/service/guard_engine.c", "$proj/service/state_io.c", "$proj/service/http_api.c",
        "$proj/service/sha256.c", "$proj/service/autoboot.c", "$proj/service/main.c",
        "$proj/service/platform_ps4.c", "$proj/service/ps4_modules.c", "$proj/service/remote.c",
        "$proj/service/embed_images.c", "$proj/.deps/cjson/cJSON.c"
    ) "$ProjectDir\build\playtime_guard.elf" @("-DPGUARD_EMBED_IMAGES")

    $combined = "$ProjectDir\build\playtime_guard.elf"
    $imports = & $Nm -D -u $combined | Out-String
    if ($LASTEXITCODE -ne 0) { throw "llvm-nm failed" }
    if ($imports -match "localtime_s|gmtime_s") {
        throw "Combined ELF unexpectedly imports localtime_s/gmtime_s"
    }
    $bytes = (Get-Item -LiteralPath $combined).Length
    if ($bytes -gt 4194304) { throw "Combined ELF is too large: $bytes bytes" }

    New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
    Copy-Item -LiteralPath "$ProjectDir\build\playtime_guard.elf" -Destination (Join-Path $OutDir "playtime_guard.elf") -Force
    Copy-Item -LiteralPath "$ProjectDir\build\playtime_guard_runtime.elf" -Destination (Join-Path $OutDir "playtime_guard_runtime.elf") -Force
    Get-ChildItem -LiteralPath $OutDir -Filter "*.elf" | Select-Object Name, Length, LastWriteTime
    Write-Host "PS4 payloads built successfully."
} finally {
    Pop-Location
}
