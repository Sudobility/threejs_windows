# @sudobility/threejs_windows — fetches Google's Windows build of Dawn.
#
# Run by ThreejsWindows.targets before the first compile of a configuration.
# Downloads the pinned release archive (src/core.ts DAWN_RELEASE), checks its
# SHA-256, and unpacks it into -Destination, which then holds include\ and
# lib\webgpu_dawn.lib. A `.complete` file holding the hash marks a finished
# unpack, so later builds return at once and an interrupted one starts over.
#
# Windows PowerShell 5.1 or later; uses the curl.exe and tar.exe that ship
# with Windows 10 1803 and later.

param(
  [Parameter(Mandatory = $true)][string]$Url,
  [Parameter(Mandatory = $true)][string]$Sha256,
  [Parameter(Mandatory = $true)][string]$Destination
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$Destination = [System.IO.Path]::GetFullPath($Destination)
$marker = Join-Path $Destination '.complete'
$expected = $Sha256.ToLowerInvariant()

function Test-Complete {
  (Test-Path $marker) -and ((Get-Content $marker -Raw).Trim() -eq $expected)
}

if (Test-Complete) { exit 0 }

# Two builds (two projects, or Visual Studio and a command line) may want the
# same archive at once: the second waits for the first.
$mutex = New-Object System.Threading.Mutex($false, "Global\threejs_windows_dawn_$expected")
[void]$mutex.WaitOne()
try {
  if (Test-Complete) { exit 0 }

  $parent = Split-Path $Destination -Parent
  New-Item -ItemType Directory -Force -Path $parent | Out-Null
  $archive = Join-Path $parent ("dawn-" + $expected.Substring(0, 12) + ".tar.gz")
  $staging = "$Destination.partial"

  Write-Host "threejs_windows: downloading Dawn from $Url"
  if (Test-Path $archive) { Remove-Item -Force $archive }
  $curl = Join-Path $env:SystemRoot 'System32\curl.exe'
  if (Test-Path $curl) {
    & $curl -fL --retry 3 --retry-delay 5 -o $archive $Url
    if ($LASTEXITCODE -ne 0) { throw "curl failed ($LASTEXITCODE) downloading $Url" }
  } else {
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    Invoke-WebRequest -UseBasicParsing -Uri $Url -OutFile $archive
  }

  $actual = (Get-FileHash -Algorithm SHA256 $archive).Hash.ToLowerInvariant()
  if ($actual -ne $expected) {
    Remove-Item -Force $archive
    throw "Dawn archive has SHA-256 $actual, expected $expected. Not using it."
  }

  Write-Host "threejs_windows: unpacking Dawn to $Destination"
  if (Test-Path $staging) { Remove-Item -Recurse -Force $staging }
  New-Item -ItemType Directory -Force -Path $staging | Out-Null
  $tar = Join-Path $env:SystemRoot 'System32\tar.exe'
  & $tar -xzf $archive -C $staging
  if ($LASTEXITCODE -ne 0) { throw "tar failed ($LASTEXITCODE) unpacking $archive" }

  # The archive holds one folder, Dawn-<commit>-windows-latest-<config>.
  $root = Get-ChildItem -Directory $staging | Select-Object -First 1
  if (-not $root -or -not (Test-Path (Join-Path $root.FullName 'lib\webgpu_dawn.lib'))) {
    throw "Dawn archive does not have the expected layout (lib\webgpu_dawn.lib)"
  }

  if (Test-Path $Destination) { Remove-Item -Recurse -Force $Destination }
  Move-Item $root.FullName $Destination
  Remove-Item -Recurse -Force $staging
  Remove-Item -Force $archive
  Set-Content -Path $marker -Value $expected -NoNewline
  Write-Host "threejs_windows: Dawn is ready"
} finally {
  $mutex.ReleaseMutex()
  $mutex.Dispose()
}
