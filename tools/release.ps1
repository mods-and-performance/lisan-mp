<#
.SYNOPSIS
  Build, package, locally verify, and optionally publish a lisan-mp Windows release.

.EXAMPLE
  # Build and package locally into dist/ (with local-api.json for offline update testing):
  .\tools\release.ps1

.EXAMPLE
  # Build, package, and publish to GitHub Releases on mods-and-performance/lisan-mp:
  .\tools\release.ps1 -Publish -Notes "First launcher release with auto-update."
#>
param(
    [string]$Version = "",
    [string]$ViceHookDir = "",
    [switch]$SkipClientBuild,
    [switch]$SkipRustBuild,
    [switch]$Publish,
    [switch]$Prerelease,
    [string]$Notes = ""
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$RepoSlug = "mods-and-performance/lisan-mp"

# Read version from cli/Cargo.toml if not explicitly supplied.
$CliCargo = Join-Path $RepoRoot "cli\Cargo.toml"
if (-not $Version) {
    $m = Select-String -Path $CliCargo -Pattern '^\s*version\s*=\s*"([^"]+)"' | Select-Object -First 1
    if (-not $m) { throw "Could not find version in $CliCargo" }
    $Version = $m.Matches[0].Groups[1].Value
}
$Tag = "v$Version"
Write-Host "=== lisan-mp release $Tag ===" -ForegroundColor Cyan

# Locate ViceHook directory (either bundled ../vicehook or ./vicehook or C:\vicehook).
if (-not $ViceHookDir) {
    $candidates = @(
        (Join-Path $RepoRoot "..\vicehook"),
        (Join-Path $RepoRoot "vicehook"),
        "C:\vicehook"
    )
    foreach ($c in $candidates) {
        if (Test-Path (Join-Path $c "build\Release\ViceHook.dll")) {
            $ViceHookDir = (Resolve-Path $c).Path
            break
        }
    }
}
if (-not $ViceHookDir) {
    throw "Could not find ViceHook.dll. Pass -ViceHookDir <path>."
}
$ViceHookDll = Join-Path $ViceHookDir "build\Release\ViceHook.dll"
if (-not (Test-Path $ViceHookDll)) {
    throw "Missing $ViceHookDll"
}

# Locate CMake if we need to build client/vimp.asi.
function Find-CMake {
    $cmd = Get-Command cmake -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $cache = Join-Path $RepoRoot "build\client\CMakeCache.txt"
    if (Test-Path $cache) {
        $line = Select-String -Path $cache -Pattern '^CMAKE_COMMAND:INTERNAL=(.+)$' | Select-Object -First 1
        if ($line -and (Test-Path $line.Matches[0].Groups[1].Value)) {
            return $line.Matches[0].Groups[1].Value
        }
    }
    $py = Get-Command python -ErrorAction SilentlyContinue
    if ($py) {
        $p = & python -c "import cmake, os; print(os.path.join(cmake.CMAKE_BIN_DIR, 'cmake.exe'))" 2>$null
        if ($p -and (Test-Path $p)) { return $p }
    }
    return $null
}

Push-Location $RepoRoot
try {
    if (-not $SkipRustBuild) {
        Write-Host "[1/4] Building Rust workspace (release)..." -ForegroundColor Yellow
        cargo build --release
        if ($LASTEXITCODE -ne 0) { throw "cargo build --release failed" }
        Write-Host "[1/4] Running vimp CLI/updater tests..." -ForegroundColor Yellow
        cargo test --release -p vimp -q
        if ($LASTEXITCODE -ne 0) { throw "cargo test -p vimp failed" }
    }

    if (-not $SkipClientBuild) {
        $cmake = Find-CMake
        if (-not $cmake) {
            throw "Could not find cmake.exe. Install cmake or pass -SkipClientBuild."
        }
        Write-Host "[2/4] Building client (vimp.asi) with $cmake..." -ForegroundColor Yellow
        & $cmake -S client -B build\client -A x64 "-DVICEHOOK_DIR=$ViceHookDir"
        if ($LASTEXITCODE -ne 0) { throw "cmake configure failed" }
        & $cmake --build build\client --config Release --target vimp
        if ($LASTEXITCODE -ne 0) { throw "cmake build vimp failed" }
    }

    $VimpExe = Join-Path $RepoRoot "target\release\vimp.exe"
    $SetupExe = Join-Path $RepoRoot "target\release\lisan-mp-setup.exe"
    $ServerExe = Join-Path $RepoRoot "target\release\vimp-server.exe"
    $VimpAsi = Join-Path $RepoRoot "build\client\Release\vimp.asi"

    foreach ($req in @($VimpExe, $SetupExe, $ServerExe, $VimpAsi, $ViceHookDll)) {
        if (-not (Test-Path $req)) { throw "Required artifact missing: $req" }
    }

    Write-Host "[3/4] Packaging release archive..." -ForegroundColor Yellow
    $DistDir = Join-Path $RepoRoot "dist"
    $FolderName = "lisan-mp-$Tag-windows-x64"
    $StageDir = Join-Path $DistDir $FolderName
    $ZipPath = Join-Path $DistDir "$FolderName.zip"
    $SetupDist = Join-Path $DistDir "lisan-mp-setup.exe"

    if (Test-Path $StageDir) { Remove-Item -Recurse -Force $StageDir }
    if (Test-Path $ZipPath) { Remove-Item -Force $ZipPath }
    New-Item -ItemType Directory -Force -Path $StageDir | Out-Null

    Copy-Item $VimpExe $StageDir
    Copy-Item $ServerExe $StageDir
    Copy-Item $VimpAsi $StageDir
    Copy-Item $ViceHookDll $StageDir
    Copy-Item (Join-Path $RepoRoot "client\vimp.ini.example") $StageDir
    Copy-Item (Join-Path $RepoRoot "LICENSE") $StageDir
    Copy-Item (Join-Path $RepoRoot "THIRD_PARTY.md") $StageDir

    # Create zip using tar.exe (matches what update.rs extracts with).
    $tar = Join-Path $env:SystemRoot "System32\tar.exe"
    Push-Location $DistDir
    try {
        & $tar -a -cf "$FolderName.zip" $FolderName
        if ($LASTEXITCODE -ne 0) { throw "tar zip creation failed" }
    } finally {
        Pop-Location
    }

    Copy-Item $SetupExe $SetupDist -Force

    $ZipInfo = Get-Item $ZipPath
    $ZipHash = (Get-FileHash $ZipPath -Algorithm SHA256).Hash.ToLowerInvariant()
    $SetupHash = (Get-FileHash $SetupDist -Algorithm SHA256).Hash.ToLowerInvariant()

    # Write a local GitHub-API-compatible JSON file for offline testing with VIMP_UPDATE_URL.
    $ZipFileUrl = "file:///" + ($ZipPath -replace '\\', '/')
    $LocalApiPath = Join-Path $DistDir "local-api.json"
    $ApiObj = @{
        tag_name   = $Tag
        draft      = $false
        prerelease = [bool]$Prerelease
        html_url   = "https://github.com/$RepoSlug/releases/tag/$Tag"
        body       = if ($Notes) { $Notes } else { "Lisan MP $Tag" }
        assets     = @(
            @{
                name                 = "$FolderName.zip"
                size                 = $ZipInfo.Length
                digest               = "sha256:$ZipHash"
                browser_download_url = $ZipFileUrl
            }
        )
    }
    $ApiJson = $ApiObj | ConvertTo-Json -Depth 5
    [System.IO.File]::WriteAllText($LocalApiPath, $ApiJson, (New-Object System.Text.UTF8Encoding($false)))

    Write-Host ""
    Write-Host "[4/4] Package ready:" -ForegroundColor Green
    Write-Host "  Zip:       $ZipPath ($('{0:N2}' -f ($ZipInfo.Length / 1MB)) MB)"
    Write-Host "  Zip SHA:   $ZipHash"
    Write-Host "  Setup:     $SetupDist"
    Write-Host "  Setup SHA: $SetupHash"
    Write-Host "  Local API: $LocalApiPath"

    if ($Publish) {
        Write-Host ""
        Write-Host "Publishing GitHub Release $Tag to $RepoSlug..." -ForegroundColor Cyan
        $ghArgs = @("release", "create", $Tag, $ZipPath, $SetupDist, "--repo", $RepoSlug, "--title", "Lisan MP $Tag")
        if ($Prerelease) { $ghArgs += "--prerelease" }
        if ($Notes) {
            $ghArgs += @("--notes", $Notes)
        } else {
            $ghArgs += "--generate-notes"
        }
        & gh @ghArgs
        if ($LASTEXITCODE -ne 0) { throw "gh release create failed" }
        Write-Host "Published: https://github.com/$RepoSlug/releases/tag/$Tag" -ForegroundColor Green
    } else {
        Write-Host ""
        Write-Host "To test locally without GitHub:" -ForegroundColor Cyan
        Write-Host "  `$env:VIMP_UPDATE_URL = 'file:///$($LocalApiPath -replace '\\', '/')'"
        Write-Host "  & '$SetupDist' --dir `"$env:TEMP\lisan-mp-test`" --no-shortcuts"
        Write-Host ""
        Write-Host "To publish to GitHub when ready:" -ForegroundColor Cyan
        Write-Host "  .\tools\release.ps1 -SkipRustBuild -SkipClientBuild -Publish"
    }
} finally {
    Pop-Location
}
