# Puts ccache on a Windows runner's PATH before the ccache action runs, so the action finds it and
# installs none. The action unpacks its own Windows download with Git's unzip, which the
# windows-2022 images from 20261207 on no longer have (hendrikmuhs/ccache-action#487). This is the
# release the action installs, checked against the SHA-256 its release page gives.

$ErrorActionPreference = 'Stop'

$version = '4.13.6'
$sha256 = '3d7cebb05850ad704e197b3f1d3f0f924ab6c9fdfc561578e146184fe9d89380'
$name = "ccache-$version-windows-x86_64"
$zip = Join-Path $env:RUNNER_TEMP "$name.zip"

curl.exe --fail --location --retry 5 --output $zip `
    "https://github.com/ccache/ccache/releases/download/v$version/$name.zip"
if ($LASTEXITCODE -ne 0) {
    throw "ccache $version could not be downloaded"
}
$actual = (Get-FileHash -Algorithm SHA256 -Path $zip).Hash.ToLowerInvariant()
if ($actual -ne $sha256) {
    throw "the ccache download's SHA-256 is $actual, not $sha256"
}
Expand-Archive -Path $zip -DestinationPath $env:RUNNER_TEMP -Force
$folder = Join-Path $env:RUNNER_TEMP $name
if (-not (Test-Path (Join-Path $folder 'ccache.exe'))) {
    throw "the ccache download has no $name\ccache.exe"
}
Add-Content -Path $env:GITHUB_PATH -Value $folder -Encoding utf8
