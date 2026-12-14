# Self-contained host tests for tools/readback-stock.ps1. Run from the repository root:
#   powershell -NoProfile -ExecutionPolicy Bypass -File tests/readback-stock-tests.ps1
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$tool = Join-Path $root 'tools/readback-stock.ps1'
$sandbox = Join-Path ([IO.Path]::GetTempPath()) ('p4-readback-test-' + [guid]::NewGuid())
New-Item -ItemType Directory -Path $sandbox | Out-Null
try {
  $fake = Join-Path $sandbox 'fake-esptool.cmd'
  @'
@echo off
set "out="
:next
if "%~1"=="" goto done
set "out=%~1"
shift
goto next
:done
echo call>> "%READBACK_TEST_CALLS%"
fsutil file createnew "%out%" 4095 >nul
exit /b 1
'@ | Set-Content -LiteralPath $fake -Encoding ASCII
  $env:READBACK_TEST_CALLS = Join-Path $sandbox 'calls.txt'
  $failed = $false
  try { & $tool -Port COM999 -OutputDirectory (Join-Path $sandbox 'bounded') -Python $fake -FlashBytes 0x1000 -ChunkBytes 0x1000 -MaxReadAttempts 3 } catch { $failed = $true }
  if (-not $failed) { throw 'a permanently failing 4 KiB read unexpectedly succeeded' }
  if ((Get-Content -LiteralPath $env:READBACK_TEST_CALLS).Count -ne 3) { throw '4 KiB failure was not bounded to MaxReadAttempts' }
  if (-not (Test-Path -LiteralPath (Join-Path $sandbox 'bounded/copy-01/flash-00000000-00001000.bin.failed-1'))) { throw 'partial read was not preserved separately' }
  if (Test-Path -LiteralPath (Join-Path $sandbox 'bounded/manifest.json')) { throw 'failed backup wrote a manifest' }
  $failed = $false
  try { & $tool -Port COM999 -OutputDirectory (Join-Path $root 'backup-must-not-be-here') -Python $fake -FlashBytes 0x1000 -ChunkBytes 0x1000 } catch { $failed = $true }
  if (-not $failed) { throw 'repository-local backup directory was accepted' }
  @'
@echo off
set "out="
:next
if "%~1"=="" goto done
set "out=%~1"
shift
goto next
:done
set "READBACK_TEST_OUT=%out%"
set "value=0"
if not "%READBACK_TEST_MISMATCH%"=="1" goto write
echo %out% | find /I "copy-02" >nul && set "value=1"
:write
powershell -NoProfile -Command "$b=New-Object byte[] 4096; $b[0]=%value%; [IO.File]::WriteAllBytes($env:READBACK_TEST_OUT,$b)"
exit /b %ERRORLEVEL%
'@ | Set-Content -LiteralPath $fake -Encoding ASCII
  $env:READBACK_TEST_MISMATCH = '0'
  & $tool -Port COM999 -OutputDirectory (Join-Path $sandbox 'matching') -Python $fake -FlashBytes 0x1000 -ChunkBytes 0x1000 -CopyCount 2 -RequireMatchingCopies
  if (-not (Test-Path -LiteralPath (Join-Path $sandbox 'matching/manifest.json'))) { throw 'matching copies did not create a manifest' }
  $env:READBACK_TEST_MISMATCH = '1'; $failed = $false
  try { & $tool -Port COM999 -OutputDirectory (Join-Path $sandbox 'mismatch') -Python $fake -FlashBytes 0x1000 -ChunkBytes 0x1000 -CopyCount 2 -RequireMatchingCopies } catch { $failed = $true }
  if (-not $failed -or (Test-Path -LiteralPath (Join-Path $sandbox 'mismatch/manifest.json'))) { throw 'mismatched copies were accepted as a verified backup' }
  Write-Host 'readback-stock tests passed'
} finally {
  Remove-Item -LiteralPath $sandbox -Recurse -Force -ErrorAction SilentlyContinue
  Remove-Item Env:READBACK_TEST_CALLS -ErrorAction SilentlyContinue
  Remove-Item Env:READBACK_TEST_MISMATCH -ErrorAction SilentlyContinue
}
