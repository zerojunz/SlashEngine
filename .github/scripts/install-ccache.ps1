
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
