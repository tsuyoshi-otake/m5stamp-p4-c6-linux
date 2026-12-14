[CmdletBinding()]
param(
  [Parameter(Mandatory = $true)] [string]$Port,
  [Parameter(Mandatory = $true)] [string]$OutputDirectory,
  [string]$Python = "python", [int]$Baud = 460800, [int]$FlashBytes = 0x1000000,
  [int]$ChunkBytes = 0x20000, [ValidateRange(1, 10)] [int]$MaxReadAttempts = 3,
  [ValidateRange(1, 4)] [int]$CopyCount = 1, [switch]$RequireMatchingCopies
)
$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest
if ($FlashBytes -le 0 -or $ChunkBytes -le 0) { throw "FlashBytes and ChunkBytes must be positive" }
if (($FlashBytes % 0x1000) -ne 0 -or ($ChunkBytes % 0x1000) -ne 0) { throw "FlashBytes and ChunkBytes must be 4 KiB aligned" }
if ($RequireMatchingCopies -and $CopyCount -lt 2) { throw "RequireMatchingCopies needs CopyCount of at least 2" }

# This script lives at <repository>/tools; its parent is the repository root.
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$destination = [IO.Path]::GetFullPath($OutputDirectory)
$repoPrefix = $repoRoot.TrimEnd([IO.Path]::DirectorySeparatorChar, [IO.Path]::AltDirectorySeparatorChar) + [IO.Path]::DirectorySeparatorChar
if ($destination -eq $repoRoot -or $destination.StartsWith($repoPrefix, [StringComparison]::OrdinalIgnoreCase)) { throw "Refusing to write a stock backup inside the repository: $destination" }
if (Test-Path -LiteralPath $destination) { if (@(Get-ChildItem -LiteralPath $destination -Force).Count -ne 0) { throw "Refusing to overwrite a non-empty backup directory: $destination" } } else { New-Item -ItemType Directory -Path $destination | Out-Null }
function Join-BackupChunks { param([array]$Chunks, [string]$OutputPath); $output = [IO.File]::Open($OutputPath, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write); try { foreach ($chunk in $Chunks) { $sourceStream = [IO.File]::OpenRead($chunk.path); try { $sourceStream.CopyTo($output) } finally { $sourceStream.Dispose() } } } finally { $output.Dispose() } }
function Get-Sha256 { param([string]$Path); $stream = [IO.File]::OpenRead($Path); try { return ([Security.Cryptography.SHA256]::Create().ComputeHash($stream) | ForEach-Object { $_.ToString('x2') }) -join '' } finally { $stream.Dispose() } }

$copies = @()
for ($copyIndex = 1; $copyIndex -le $CopyCount; $copyIndex++) {
  $copyName = "copy-{0:D2}" -f $copyIndex; $copyDirectory = Join-Path $destination $copyName; New-Item -ItemType Directory -Path $copyDirectory | Out-Null; $chunks = @(); $offset = 0
  while ($offset -lt $FlashBytes) {
    $size = [Math]::Min($ChunkBytes, $FlashBytes - $offset); $name = "flash-{0:X8}-{1:X8}.bin" -f $offset, $size; $path = Join-Path $copyDirectory $name; $completed = $false
    for ($attempt = 1; $attempt -le $MaxReadAttempts; $attempt++) {
      $attemptPath = "$path.attempt-$attempt"
      Write-Host ("Reading copy {0}/{1}, 0x{2:X}..0x{3:X}, attempt {4}/{5}" -f $copyIndex, $CopyCount, $offset, ($offset + $size), $attempt, $MaxReadAttempts)
      & $Python -m esptool --chip esp32p4 --port $Port --baud $Baud --before default_reset --after no_reset read_flash --no-progress ("0x{0:X}" -f $offset) ("0x{0:X}" -f $size) $attemptPath
      if ($LASTEXITCODE -eq 0 -and (Test-Path -LiteralPath $attemptPath)) { $item = Get-Item -LiteralPath $attemptPath; if ($item.Length -eq $size) { Move-Item -LiteralPath $attemptPath -Destination $path; $chunks += [ordered]@{ offset = $offset; size = $size; file = $name; path = $path; sha256 = Get-Sha256 $path }; $completed = $true; break }; Move-Item -LiteralPath $attemptPath -Destination "$path.failed-$attempt"; Write-Warning "short read preserved as $path.failed-$attempt" }
      elseif (Test-Path -LiteralPath $attemptPath) { Move-Item -LiteralPath $attemptPath -Destination "$path.failed-$attempt"; Write-Warning "failed read preserved as $path.failed-$attempt" }
      if ($attempt -lt $MaxReadAttempts) { Write-Warning ("Read failed at 0x{0:X}; retrying ({1} attempts remain)" -f $offset, ($MaxReadAttempts - $attempt)) }
    }
    if (-not $completed) { throw "esptool could not read flash at offset 0x{0:X} after $MaxReadAttempts attempts" -f $offset }; $offset += $size
  }
  $fullName = "p4-full-flash.bin"; $fullPath = Join-Path $copyDirectory $fullName; Join-BackupChunks -Chunks $chunks -OutputPath $fullPath; $full = Get-Item -LiteralPath $fullPath
  if ($full.Length -ne $FlashBytes) { throw "assembled backup ${fullPath} has $($full.Length) bytes, expected $FlashBytes" }
  $copies += [ordered]@{ directory = $copyName; full_flash_file = "$copyName/$fullName"; full_flash_bytes = $full.Length; full_flash_sha256 = Get-Sha256 $fullPath; chunks = @($chunks | ForEach-Object { [ordered]@{ offset = $_.offset; size = $_.size; file = $_.file; sha256 = $_.sha256 } }) }
}
$hashes = @($copies | ForEach-Object { $_.full_flash_sha256 } | Select-Object -Unique)
if ($RequireMatchingCopies -and $hashes.Count -ne 1) { throw "backup copies have different SHA-256 values; no verified backup was produced. Preserve this directory and do not flash." }
[ordered]@{ schema = 2; captured_utc = [DateTime]::UtcNow.ToString("o"); chip = "esp32p4"; port = $Port; flash_bytes = $FlashBytes; chunk_bytes = $ChunkBytes; max_read_attempts = $MaxReadAttempts; require_matching_copies = [bool]$RequireMatchingCopies; operation = "read-only esptool read_flash; no erase or write"; copies = $copies } | ConvertTo-Json -Depth 7 | Set-Content -LiteralPath (Join-Path $destination "manifest.json") -Encoding UTF8 -NoNewline
Write-Host "Read-only backup complete: $destination"
if ($RequireMatchingCopies) { Write-Host "Verified matching SHA256: $($hashes[0])" }
