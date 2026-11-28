# 诊断脚本：确认 ctest 失败是环境问题还是代码问题。
# 用法（仓库根目录，Windows PowerShell 5.1 或 PowerShell 7 均可）：
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\check_test_env.ps1
# 只读检查 + 在临时目录写一个探针文件；不改动账号库与设置。

param(
    [string]$BuildDir = (Join-Path $PSScriptRoot '..\build-local')
)

$ErrorActionPreference = 'Continue'
$build = (Resolve-Path -LiteralPath $BuildDir).Path
$debug = Join-Path $build 'Debug'
if (-not (Test-Path -LiteralPath $debug)) { $debug = $build }

function Section($title) { "`n=== $title ===" }

Section '系统与身份'
"OS         : " + [System.Environment]::OSVersion.VersionString
"User       : " + [System.Security.Principal.WindowsIdentity]::GetCurrent().Name
$principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
"Elevated   : " + $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
"PowerShell : " + $PSVersionTable.PSVersion.ToString()

Section '临时目录'
foreach ($name in 'TEMP', 'TMP') {
    $value = [System.Environment]::GetEnvironmentVariable($name)
    $exists = $false
    if ($value) { $exists = Test-Path -LiteralPath $value }
    "$name = $value  (存在: $exists)"
}
$probeBase = [System.IO.Path]::GetTempPath()
"GetTempPath() = $probeBase"
try {
    $probe = Join-Path $probeBase ("bh3-probe-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
    New-Item -ItemType Directory -Path $probe -ErrorAction Stop | Out-Null
    Set-Content -LiteralPath (Join-Path $probe 'x.txt') -Value 'ok' -ErrorAction Stop
    Remove-Item -LiteralPath $probe -Recurse -Force -ErrorAction SilentlyContinue
    'write probe   : OK'
} catch {
    'write probe   : FAILED -> ' + $_.Exception.Message
}

Section 'DPAPI (CurrentUser)'
try {
    Add-Type -AssemblyName System.Security -ErrorAction Stop
    $bytes = [System.Text.Encoding]::UTF8.GetBytes('bh3-dpapi-probe')
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $scope = [System.Security.Cryptography.DataProtectionScope]::CurrentUser
    $cipher = [System.Security.Cryptography.ProtectedData]::Protect($bytes, $null, $scope)
    $round = [System.Security.Cryptography.ProtectedData]::Unprotect($cipher, $null, $scope)
    $sw.Stop()
    'Protect/Unprotect : OK, ' + $sw.ElapsedMilliseconds + ' ms, cipher ' + $cipher.Length + ' B'
} catch {
    'DPAPI         : FAILED -> ' + $_.Exception.Message
}

Section 'per-test (bypassing ctest)'
$tests = @(
    'core_tests', 'parser_tests', 'decode_age_tests', 'mock_flow_tests',
    'integration_ports_tests', 'ticket_cache_tests', 'auto_confirm_tests',
    'shutdown_tests', 'session_auto_tests', 'auto_exit_tests', 'protocol_tests', 'dpapi_tests',
    'vault_tests', 'qr_test', 'vision_tests'
)
foreach ($name in $tests) {
    $exe = Join-Path $debug "$name.exe"
    if (-not (Test-Path -LiteralPath $exe)) { "{0,-22} missing: {1}" -f $name, $exe; continue }
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $out = & $exe 2>&1
    $code = $LASTEXITCODE
    $sw.Stop()
    $tail = ($out | Where-Object { $_ -match '^FAIL|Assertion failed' } | Select-Object -First 3) -join ' | '
    if (-not $tail) { $tail = ($out | Select-Object -Last 1) }
    "{0,-22} exit={1,-3} {2,7} ms  {3}" -f $name, $code, $sw.ElapsedMilliseconds, $tail
}

Section 'notes'
'- If a test passes alone but fails under ctest, send the whole block above back.'
'- If the write probe FAILED, %TEMP% is not writable. The tests now fall back to the'
'  exe directory; you can also set $env:BH3_TEST_TMP to a writable directory.'
