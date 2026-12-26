param(
    [switch]$Test
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$gcc = Join-Path $root '..\tools\w64devkit\bin\gcc.exe'
if (-not (Test-Path -LiteralPath $gcc)) {
    throw "gcc not found: $gcc (set up tools\w64devkit first)"
}
$tmp = Join-Path $root '.tmp'
$bin = Join-Path $root 'bin'
New-Item -ItemType Directory -Force -Path $tmp, $bin | Out-Null
$env:TMP = $tmp
$env:TEMP = $tmp
$common = @('-O2', '-Wall', '-Wextra', '-D_WIN32_WINNT=0x0A00', '-static-libgcc', '-Wl,--enable-stdcall-fixup')
$core = @('src\detour.c', 'src\stub.c', 'src\lines.c', 'src\overlay.c', 'src\hook_targets.c')
if ($Test) {
    $out = Join-Path $bin 'ChatCopyHookTest.dll'
    $args = @('-shared') + $common + @(
        '-DCCH_TEST_AUTOSTART', '-DCCH_DEBUG_LOG_DEFAULT=1',
        '-o', $out, 'src\entry.c'
    ) + $core + @('-lgdi32', '-luser32')
    & $gcc @args
    if ($LASTEXITCODE -ne 0) { throw "test DLL build failed: $LASTEXITCODE" }
    $out2 = Join-Path $bin 'selftest.exe'
    & $gcc @('-O2', '-Wall', '-Wextra', '-o', $out2, 'tests\selftest.c', 'src\detour.c', 'src\stub.c', '-static')
    if ($LASTEXITCODE -ne 0) { throw "selftest build failed: $LASTEXITCODE" }
    $out3 = Join-Path $bin 'test_lines.exe'
    & $gcc @('-O2', '-Wall', '-Wextra', '-o', $out3, 'tests\test_lines.c', 'src\lines.c', '-static')
    if ($LASTEXITCODE -ne 0) { throw "line test build failed: $LASTEXITCODE" }
    Write-Host "Built $out and test executables"
} else {
    $out = Join-Path $bin 'ChatCopyHook.dll'
    $args = @('-shared') + $common + @(
        '-I', 'third_party', '-o', $out, 'src\nexus_entry.c'
    ) + $core + @('-lgdi32', '-luser32')
    & $gcc @args
    if ($LASTEXITCODE -ne 0) { throw "plugin build failed: $LASTEXITCODE" }
    Write-Host "Built $out"
}
