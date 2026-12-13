[CmdletBinding(SupportsShouldProcess = $true, ConfirmImpact = "High")]
param(
	[Parameter(Mandatory = $true)]
	[string] $Port,

	[Parameter(Mandatory = $true)]
	[string] $PythonPath,

	[Parameter(Mandatory = $true)]
	[string] $ArtifactsDirectory,

	[Parameter(Mandatory = $true)]
	[string] $StockReadback,

	[switch] $AllowCandidateWrite,

	# The board the OTA host was built for.  The default is detected from the
	# build output: a Tab5 build leaves project/components/tab5_c6_power and a
	# project/sdkconfig.defaults carrying the Tab5 SDIO pin map (C6 reset on
	# GPIO15).  When ArtifactsDirectory is a bare staging folder without the
	# project/ tree there is nothing to detect from, so pass -Board
	# explicitly; without a detection or this switch the default is stamp-p4.
	[ValidateSet("stamp-p4", "tab5")]
	[string] $Board,

	# SHA-256 of this board's stock 16 MiB readback.  The default follows the
	# detected or given board; an explicit value always wins.
	[string] $ExpectedStockSha256
)

# Stock readback hashes kept per board: Stamp-P4 Rev0.15 (two matched
# readbacks, 2026-08-09) and the Tab5 unit (stock-2026-11-10/tab5-stock.bin).
$StockSha256ByBoard = @{
	"stamp-p4" = "229459f251eaf6222f0c07968702d72a3818e520da1788ce465027d969020c24"
	"tab5"     = "a260eda93e4e5ddc1d3abddd361b1eb326c07d4248b67d1b493feba057fde231"
}

# This image is a temporary P4 host used only to migrate the C6 slave over the
# already-wired SDIO link. It is not the Linux image and does not program a C6
# USB port. Keep the same explicit stock-readback gate as the Linux flasher.
$ErrorActionPreference = "Stop"
if (-not $AllowCandidateWrite) {
	throw "Refusing temporary OTA-host write. Re-run with -AllowCandidateWrite after reviewing the recovery procedure."
}

# Normalize both sides of the containment check. The TEMP prefix may
# use an 8.3 alias even when Join-Path returns the long directory name.
$artifactRoot = [System.IO.Path]::GetFullPath((Resolve-Path -LiteralPath $ArtifactsDirectory).Path).TrimEnd('\','/')

$stockPath = (Resolve-Path -LiteralPath $StockReadback).Path
$manifestPath = Join-Path $artifactRoot "ota-host-manifest.json"
$manifest = $null
if (Test-Path -LiteralPath $manifestPath -PathType Leaf) {
	$manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
	if ($manifest.format -ne 1 -or $manifest.board -notin @("stamp-p4", "tab5")) { throw "Invalid OTA-host manifest: $manifestPath" }
}

# Board resolution, same idea as flash-candidate.ps1's package check: the
# build output marks itself.  tab5_c6_power exists only under ES_BOARD=tab5;
# the sdkconfig.defaults copy selects the C6 reset pin per board (Tab5=15,
# Stamp=42).  A bare staging directory has neither marker and stays stamp-p4.
if (-not $PSBoundParameters.ContainsKey("Board")) {
	$Board = if ($manifest) { [string]$manifest.board } else { "stamp-p4" }
	if (-not $manifest -and -not (Test-Path -LiteralPath (Join-Path $artifactRoot "project/sdkconfig.defaults"))) {
		throw "Specify -Board for legacy flat artifacts without a manifest."
	}
	if (Test-Path -LiteralPath (Join-Path $artifactRoot "project/components/tab5_c6_power") -PathType Container) {
		$Board = "tab5"
	} else {
		$sdkdefaults = Join-Path $artifactRoot "project/sdkconfig.defaults"
		if ((Test-Path -LiteralPath $sdkdefaults -PathType Leaf) -and
			(Select-String -LiteralPath $sdkdefaults -Pattern "CONFIG_ESP_HOSTED_SDIO_GPIO_RESET_SLAVE=15" -Quiet)) {
			$Board = "tab5"
		}
	}
}
if (-not $PSBoundParameters.ContainsKey("ExpectedStockSha256")) {
	$ExpectedStockSha256 = $StockSha256ByBoard[$Board]
}
if ($manifest -and $manifest.board -ne $Board) { throw "OTA-host manifest is for $($manifest.board), not $Board" }

# SHA-256 through .NET.  Get-FileHash is in a module that Windows PowerShell
# cannot load when it is started from a PowerShell 7 shell: it inherits that
# shell's PSModulePath and finds the wrong Microsoft.PowerShell.Utility.
function Get-Sha256([string] $Path) {
	$stream = [System.IO.File]::OpenRead($Path)
	try {
		$sha = [System.Security.Cryptography.SHA256]::Create()
		try {
			$bytes = $sha.ComputeHash($stream)
		} finally {
			$sha.Dispose()
		}
	} finally {
		$stream.Dispose()
	}
	return ([System.BitConverter]::ToString($bytes) -replace "-", "").ToLowerInvariant()
}

function Assert-File([string] $Name, [UInt32] $MaxBytes) {
	$relative = $Name
	$expectedHash = $null
	$expectedSize = $null
	if ($manifest) {
		$entry = $manifest.artifacts.$Name
		if (-not $entry -or -not $entry.path -or -not $entry.sha256 -or -not $entry.size) { throw "OTA-host manifest omits $Name" }
		$relative = [string]$entry.path; $expectedHash = [string]$entry.sha256; $expectedSize = [Int64]$entry.size
	}
	$path = [System.IO.Path]::GetFullPath((Join-Path $artifactRoot $relative))
	if (-not $path.StartsWith($artifactRoot + [System.IO.Path]::DirectorySeparatorChar, [System.StringComparison]::OrdinalIgnoreCase)) { throw "Unsafe manifest path: $relative" }
	if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
		throw "Missing artifact: $path"
	}
	$item = Get-Item -LiteralPath $path
	if ($item.Length -le 0 -or $item.Length -gt $MaxBytes) {
		throw "Artifact $Name has size $($item.Length), expected 1..$MaxBytes bytes"
	}
	if ($manifest -and ($item.Length -ne $expectedSize -or (Get-Sha256 $path) -ne $expectedHash.ToLowerInvariant())) { throw "OTA-host manifest checksum or size mismatch: $Name" }
	return $path
}

if ((Get-Item -LiteralPath $stockPath).Length -ne 0x1000000) {
	throw "Stock readback must be exactly 16 MiB: $stockPath"
}
$stockHash = Get-Sha256 $stockPath
if ($stockHash -ne $ExpectedStockSha256.ToLowerInvariant()) {
	throw "Stock readback SHA-256 mismatch: got $stockHash, expected $ExpectedStockSha256"
}

$artifacts = @(
	@{ Address = "0x2000"; Name = "bootloader.bin"; Max = 0x6000 },
	@{ Address = "0x8000"; Name = "partition-table.bin"; Max = 0x1000 },
	@{ Address = "0xd000"; Name = "ota_data_initial.bin"; Max = 0x2000 },
	@{ Address = "0x10000"; Name = "host_performs_slave_ota.bin"; Max = 0x200000 },
	@{ Address = "0x5f0000"; Name = "network_adapter.bin"; Max = 0x200000 }
)
$paths = @{}
foreach ($artifact in $artifacts) {
	$paths[$artifact.Name] = Assert-File $artifact.Name $artifact.Max
}

# The C6 network-adapter image is intentionally stored in a P4 data
# partition.  Validate it as a C6 image before the write; esptool's normal
# image-chip check cannot be used when that raw image is included beside P4
# application images.
$c6Info = (& $PythonPath -m esptool --chip esp32c6 image_info $paths["network_adapter.bin"] 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0) {
	throw "C6 slave image validation failed; no P4 or C6 bytes were written: $($c6Info.Trim())"
}

$versionOutput = (& $PythonPath -m esptool version 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or $versionOutput -notmatch "4\.8\.1") {
	throw "This target is pinned to esptool 4.8.1; detected: $($versionOutput.Trim())"
}

Write-Host "P4 temporary OTA-host write gate passed"
Write-Host "  port=$Port"
Write-Host "  board=$Board"
Write-Host "  stock=$stockPath"
Write-Host "  stock_sha256=$stockHash"
Write-Host "  artifacts=$artifactRoot"
Write-Host "  C6 write: SDIO slave image at 0x5f0000 (no C6 USB/serial port)"

if (-not $PSCmdlet.ShouldProcess($Port, "flash temporary $Board C6 OTA host on P4")) { Write-Host "No hardware operation performed."; return }

$chipArgs = @(
	"-m", "esptool", "--chip", "esp32p4", "--port", $Port,
	"--baud", "460800", "--before", "default_reset", "--after", "no_reset",
	"chip_id"
)
& $PythonPath @chipArgs
if ($LASTEXITCODE -ne 0) {
	throw "P4 ROM chip_id failed; no write was attempted"
}

$writeArgs = @(
	"-m", "esptool", "--chip", "esp32p4", "--port", $Port,
	"--baud", "460800", "--before", "default_reset", "--after", "no_reset",
	"write_flash", "-z", "--flash_mode", "dio", "--flash_freq", "80m",
	"--flash_size", "16MB"
)
foreach ($artifact in ($artifacts | Where-Object { $_.Name -ne "network_adapter.bin" })) {
	$writeArgs += $artifact.Address
	$writeArgs += $paths[$artifact.Name]
}

if ($WhatIfPreference) {
	Write-Host "WhatIf: no bytes written"
	return
}

& $PythonPath @writeArgs
if ($LASTEXITCODE -ne 0) {
	throw "P4 temporary OTA-host application write failed. Enter ROM mode and restore the preserved stock readback before retrying."
}

# This is the only deliberately forced write: the C6 binary is not a P4
# image, and it is being written as opaque data at the reserved slave_fw
# partition offset.  The C6 header was validated above and the offset/size
# are fixed by the checked-in partition map.
$c6WriteArgs = @(
	"-m", "esptool", "--chip", "esp32p4", "--port", $Port,
	"--baud", "460800", "--before", "default_reset", "--after", "no_reset",
	"write_flash", "--force", "0x5f0000", $paths["network_adapter.bin"]
)
& $PythonPath @c6WriteArgs
if ($LASTEXITCODE -ne 0) {
	throw "C6 slave image write failed after P4 updater write. Restore the preserved stock readback before retrying."
}

$verifyArgs = @(
	"-m", "esptool", "--chip", "esp32p4", "--port", $Port,
	"--baud", "460800", "--before", "default_reset", "--after", "no_reset",
	"verify_flash"
)
foreach ($artifact in $artifacts) {
	$verifyArgs += $artifact.Address
	$verifyArgs += $paths[$artifact.Name]
}
& $PythonPath @verifyArgs
if ($LASTEXITCODE -ne 0) {
	throw "P4 temporary OTA-host verify failed. Do not continue; restore the stock readback."
}

Write-Host "P4 temporary OTA-host write and verify passed"
Write-Host "Recovery command (only after entering ROM mode):"
Write-Host "  $PythonPath -m esptool --chip esp32p4 --port $Port write_flash 0x0 $stockPath"
