# Test scripts/install.ps1 against the bundle built in this job, using a
# file:// download base so the test needs no network. Installs into a temp
# directory, checks the installed files, shortcut, PATH entry and binary,
# then uninstalls and checks the cleanup.
$ErrorActionPreference = 'Stop'

$archive = Get-ChildItem -Path (Join-Path $PSScriptRoot '..') -Filter 'portty-*-windows-*-sdl3.zip' |
	Select-Object -First 1
if (-not $archive) { throw 'no Windows bundle archive found' }
if ($archive.Name -notmatch '^portty-(.+)-windows-.*\.zip$') {
	throw "unexpected archive name: $($archive.Name)"
}
$version = $Matches[1]

$dir = Join-Path $env:RUNNER_TEMP ('portty-install-test-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $dir | Out-Null
$installDir = Join-Path $dir 'Portty'
$startMenu = Join-Path ([Environment]::GetFolderPath('Programs')) 'Portty.lnk'
try {
	Copy-Item -LiteralPath $archive.FullName -Destination (Join-Path $dir $archive.Name)
	$zip = Join-Path $dir $archive.Name
	$hash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
	"$hash  $($archive.Name)" | Set-Content -LiteralPath (Join-Path $dir 'SHA256SUMS') -Encoding ascii
	$base = 'file:///' + (($dir -replace '\\', '/').TrimStart('/'))

	$installer = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'install.ps1') -Raw

	$env:PORTTY_VERSION = "v$version"
	$env:PORTTY_DOWNLOAD_BASE = $base
	$env:PORTTY_INSTALL_DIR = $installDir
	Remove-Item Env:PORTTY_UNINSTALL, Env:PORTTY_NO_SHORTCUT, Env:PORTTY_NO_PATH -ErrorAction SilentlyContinue
	$installer | Invoke-Expression

	$exe = Join-Path $installDir 'portty.exe'
	if (-not (Test-Path -LiteralPath $exe)) { throw 'portty.exe missing after install' }
	foreach ($f in @('porttyw.exe', 'portty.cmd', 'share\terminfo', 'share\scripts\install-shortcut.ps1')) {
		if (-not (Test-Path -LiteralPath (Join-Path $installDir $f))) {
			throw "bundle file missing after install: $f"
		}
	}
	if (-not (Test-Path -LiteralPath $startMenu)) { throw "Start Menu shortcut missing after install: $startMenu" }
	$userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
	if (-not ($userPath -split ';' | Where-Object { $_ -ieq $installDir })) {
		throw 'installer did not add the user PATH entry'
	}
	$out = & $exe --version | Out-String
	if ($out -notmatch [Regex]::Escape($version)) {
		throw "installed portty reports '$($out.Trim())', expected $version"
	}
	Write-Host "installed portty reports: $($out.Trim())"

	$env:PORTTY_UNINSTALL = '1'
	$installer | Invoke-Expression
	if (Test-Path -LiteralPath $installDir) { throw 'uninstall left the install directory behind' }
	if (Test-Path -LiteralPath $startMenu) { throw 'uninstall left the Start Menu shortcut behind' }
	$userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
	if ($userPath -and ($userPath -split ';' | Where-Object { $_ -ieq $installDir })) {
		throw 'uninstall left the user PATH entry behind'
	}
} finally {
	Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction SilentlyContinue
	Remove-Item Env:PORTTY_VERSION, Env:PORTTY_DOWNLOAD_BASE, Env:PORTTY_INSTALL_DIR,
		Env:PORTTY_UNINSTALL, Env:PORTTY_NO_SHORTCUT, Env:PORTTY_NO_PATH -ErrorAction SilentlyContinue
}
Write-Host 'installer test passed'
