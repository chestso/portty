# install.ps1 — install the latest portty release bundle for the current user
# on Windows.
#
# Usage:
#   irm https://chest.so/portty/install.ps1 | iex
#
# Environment overrides:
#   PORTTY_VERSION        release tag to install (default: latest release)
#   PORTTY_INSTALL_DIR    install directory (default: %LOCALAPPDATA%\Programs\Portty)
#   PORTTY_NO_SHORTCUT=1  skip the Start Menu shortcut
#   PORTTY_NO_PATH=1      do not add the install directory to the user PATH
#   PORTTY_UNINSTALL=1    remove the installed files, shortcut and PATH entry
#   PORTTY_DOWNLOAD_BASE  base URL holding the release assets and SHA256SUMS
#
# The script is wrapped in a script block so piping it to Invoke-Expression
# does not leave its variables in the caller's session.

& {
	$ErrorActionPreference = 'Stop'
	$ProgressPreference = 'SilentlyContinue'

	function Say([string]$Message) { Write-Host "==> $Message" }
	function Fail([string]$Message) { throw "portty-install: $Message" }

	# Windows PowerShell 5.1 defaults some hosts to older protocols; GitHub
	# requires TLS 1.2. PowerShell 7 ignores this setting.
	try {
		$current = [Net.ServicePointManager]::SecurityProtocol
		[Net.ServicePointManager]::SecurityProtocol =
			$current -bor [Net.SecurityProtocolType]::Tls12
	} catch {
	}

	function Get-LatestTag {
		$request = [Net.HttpWebRequest]::Create('https://github.com/chestso/portty/releases/latest')
		$request.AllowAutoRedirect = $false
		$request.UserAgent = 'portty-install'
		$response = $request.GetResponse()
		try {
			$location = $response.Headers['Location']
		} finally {
			$response.Close()
		}
		if (-not $location) { Fail 'could not resolve the latest release tag' }
		$tag = ($location.TrimEnd('/') -split '/')[-1]
		if ($tag -notmatch '^v[0-9]') { Fail "unexpected release tag: $tag" }
		return $tag
	}

	function Save-Url([string]$Url, [string]$Path) {
		if (Get-Command curl.exe -ErrorAction SilentlyContinue) {
			& curl.exe -fsSL --retry 3 -o $Path $Url
			if ($LASTEXITCODE -ne 0) { Fail "failed to download $Url" }
			return
		}
		$client = New-Object System.Net.WebClient
		try {
			$client.DownloadFile($Url, $Path)
		} finally {
			$client.Dispose()
		}
	}

	function Test-Checksum([string]$File, [string]$Name, [string]$SumsFile) {
		$want = $null
		foreach ($line in Get-Content -LiteralPath $SumsFile) {
			$parts = $line -split '\s+', 2
			if ($parts.Count -eq 2 -and ($parts[1] -replace '^\*', '') -eq $Name) {
				$want = $parts[0]
				break
			}
		}
		if (-not $want) { Fail "SHA256SUMS has no entry for $Name" }
		$got = (Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash
		if ($got -ne $want.ToUpperInvariant()) { Fail "checksum mismatch for $Name" }
	}

	function Remove-FromPath([string]$Value, [string]$Entry) {
		if (-not $Value) { return $Value }
		$kept = @($Value -split ';' | Where-Object { $_ -and $_ -ine $Entry })
		return ($kept -join ';')
	}

	$uninstall = $env:PORTTY_UNINSTALL -eq '1'
	$installDir = $env:PORTTY_INSTALL_DIR
	if (-not $installDir) { $installDir = Join-Path $env:LOCALAPPDATA 'Programs\Portty' }
	$installDir = [IO.Path]::GetFullPath($installDir)
	$startMenu = Join-Path ([Environment]::GetFolderPath('Programs')) 'Portty.lnk'

	if ($uninstall) {
		if (Test-Path -LiteralPath $startMenu) { Remove-Item -LiteralPath $startMenu -Force }
		if (Test-Path -LiteralPath $installDir) {
			try {
				Remove-Item -LiteralPath $installDir -Recurse -Force
			} catch {
				Fail "could not remove $installDir - close Portty and retry ($($_.Exception.Message))"
			}
		}
		$userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
		if ($userPath) {
			[Environment]::SetEnvironmentVariable('Path', (Remove-FromPath $userPath $installDir), 'User')
		}
		$env:Path = Remove-FromPath $env:Path $installDir
		Say "Removed $installDir"
		Say "Your configuration in $(Join-Path $env:APPDATA 'portty') is untouched"
		return
	}

	if ($env:PORTTY_VERSION) {
		$tag = $env:PORTTY_VERSION
		if ($tag -notmatch '^v') { $tag = "v$tag" }
	} else {
		$tag = Get-LatestTag
	}
	if ($tag -notmatch '^v[0-9]') { Fail "unexpected release tag: $tag" }
	$ver = $tag.Substring(1)

	$rawArch = $env:PROCESSOR_ARCHITECTURE
	switch ($rawArch) {
		'AMD64' { $arch = 'x86_64' }
		'ARM64' { $arch = 'aarch64' }
		default { Fail "unsupported Windows architecture: $rawArch" }
	}
	if ($arch -ne 'x86_64') {
		Fail "no Windows bundle for $rawArch in $tag (x86_64 only); build from source"
	}
	$asset = "portty-$ver-windows-$arch-sdl3.zip"
	$base = $env:PORTTY_DOWNLOAD_BASE
	if (-not $base) { $base = "https://github.com/chestso/portty/releases/download/$tag" }
	$base = $base.TrimEnd('/')

	$tmp = Join-Path ([IO.Path]::GetTempPath()) ('portty-install-' + [Guid]::NewGuid().ToString('N'))
	New-Item -ItemType Directory -Path $tmp | Out-Null
	try {
		$zip = Join-Path $tmp $asset
		Say "Portty $tag (windows-$arch)"
		Say "Downloading $base/$asset"
		Save-Url "$base/$asset" $zip
		$sums = Join-Path $tmp 'SHA256SUMS'
		$haveSums = $false
		try {
			Save-Url "$base/SHA256SUMS" $sums
			$haveSums = $true
		} catch {
			Write-Warning "no SHA256SUMS in $tag; skipping checksum verification"
		}
		if ($haveSums) {
			Test-Checksum $zip $asset $sums
			Say 'Checksum verified'
		}

		$extract = Join-Path $tmp 'extract'
		Expand-Archive -LiteralPath $zip -DestinationPath $extract -Force
		$stage = Get-ChildItem -LiteralPath $extract -Directory | Select-Object -First 1
		if (-not $stage) { Fail "unexpected archive layout in $asset" }

		$parent = Split-Path -Parent $installDir
		if ($parent -and -not (Test-Path -LiteralPath $parent)) {
			New-Item -ItemType Directory -Path $parent -Force | Out-Null
		}
		if (Test-Path -LiteralPath $installDir) {
			try {
				Remove-Item -LiteralPath $installDir -Recurse -Force
			} catch {
				Fail "could not replace $installDir - close Portty and retry ($($_.Exception.Message))"
			}
		}
		Move-Item -LiteralPath $stage.FullName -Destination $installDir
		Say "Installed to $installDir"

		$pathChanged = $false
		if ($env:PORTTY_NO_PATH -ne '1') {
			$userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
			$entries = @()
			if ($userPath) { $entries = @($userPath -split ';' | Where-Object { $_ }) }
			if (-not ($entries | Where-Object { $_ -ieq $installDir })) {
				[Environment]::SetEnvironmentVariable('Path', (@($entries + $installDir) -join ';'), 'User')
				Say "Added $installDir to the user PATH"
				$pathChanged = $true
			}
			if (-not ($env:Path -split ';' | Where-Object { $_ -ieq $installDir })) {
				$env:Path = "$env:Path;$installDir"
			}
		}

		if ($env:PORTTY_NO_SHORTCUT -ne '1') {
			$shortcutScript = Join-Path $installDir 'share\scripts\install-shortcut.ps1'
			$launcherExe = Join-Path $installDir 'porttyw.exe'
			if (Test-Path -LiteralPath $shortcutScript) {
				# Evaluating the file as a script block avoids the machine's
				# script execution policy, which blocks running .ps1 files.
				$block = [scriptblock]::Create((Get-Content -LiteralPath $shortcutScript -Raw))
				& $block -ExePath $launcherExe
			} else {
				# Bundles from before the shortcut script shipped get a plain
				# shortcut, without the AppUserModelID property.
				$shell = New-Object -ComObject WScript.Shell
				$shortcut = $shell.CreateShortcut($startMenu)
				$shortcut.TargetPath = $launcherExe
				$shortcut.IconLocation = "$launcherExe,0"
				$shortcut.Description = 'Portty'
				$shortcut.WorkingDirectory = $installDir
				$shortcut.Save()
				Say "Installed Start Menu shortcut: $startMenu"
			}
		}

		Say 'Run: portty'
		if ($pathChanged) { Say 'Open a new terminal for PATH to take effect' }
	} finally {
		Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
	}
}
