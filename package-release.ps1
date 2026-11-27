param([string]$VcpkgRoot = (Join-Path $HOME 'vcpkg'))
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$install = Join-Path $VcpkgRoot 'installed\x64-windows'
$toolchain = Join-Path $VcpkgRoot 'scripts\buildsystems\vcpkg.cmake'
$deploy = Join-Path $install 'tools\Qt6\bin\windeployqt.exe'
if (-not (Test-Path -LiteralPath $deploy)) { $deploy = Join-Path $install 'tools\Qt6\bin\windeployqt6.exe' }
foreach ($required in @($toolchain)) {
    if (-not (Test-Path -LiteralPath $required)) { throw "Required tool not found: $required" }
}
$tag = (Get-Date -Format 'yyyyMMdd-HHmmss') + '-' + [guid]::NewGuid().ToString('N').Substring(0, 8)
$staging = Join-Path $root 'temp'
$releaseDir = Join-Path $root 'releases'
$envDir = Join-Path $root 'builds'
foreach ($dir in @($staging, $releaseDir, $envDir)) {
    if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir | Out-Null }
}
$build = Join-Path $envDir ("build-package-" + $tag)
$package = Join-Path $staging ("Bh3_Scanner-" + $tag)
$archive = Join-Path $releaseDir ("Bh3_Scanner-" + $tag + ".zip")
if (Test-Path -LiteralPath $deploy) {
    $env:PATH = (Join-Path $install 'bin') + ';' + (Join-Path $install 'tools\Qt6\bin') + ';' + $env:PATH
}
Write-Host 'Configuring Release build...'
& cmake -S $root -B $build -A x64 "-DCMAKE_TOOLCHAIN_FILE=$toolchain" '-DVCPKG_TARGET_TRIPLET=x64-windows' '-DBUILD_DESKTOP_APP=ON'
if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed.' }
Write-Host 'Building Bh3_Scanner...'
& cmake --build $build --config Release --target Bh3_Scanner
if ($LASTEXITCODE -ne 0) { throw 'CMake build failed.' }
$bin = Join-Path $build 'Release'
$app = Join-Path $bin 'Bh3_Scanner.exe'
foreach ($required in @($app)) {
    if (-not (Test-Path -LiteralPath $required)) { throw "Build output missing: $required" }
}
if (-not (Test-Path -LiteralPath (Join-Path $bin 'platforms\qwindows.dll'))) {
    throw 'Qt Windows platform plugin qwindows.dll was not deployed by the build.'
}
if (-not (Get-ChildItem -LiteralPath $bin -Filter 'opencv_core*.dll' -File)) {
    throw 'OpenCV runtime DLL not found in the build output.'
}
foreach ($dll in @('Qt6Core.dll', 'Qt6Widgets.dll')) {
    if (-not (Test-Path -LiteralPath (Join-Path $bin $dll))) { throw "Qt runtime DLL missing: $dll" }
}
# vcpkg deploys the Qt/OpenCV DLLs into the build output, and the CMake post-build
# step copies the platform plugins. Verify that here instead of running windeployqt,
# which needs to spawn helper processes and fails in restricted environments.
New-Item -ItemType Directory -Path $package | Out-Null
Copy-Item -LiteralPath $app -Destination $package
Get-ChildItem -LiteralPath $bin -Filter '*.dll' -File | Copy-Item -Destination $package
foreach ($name in @('platforms', 'imageformats', 'styles', 'iconengines', 'networkinformation', 'tls', 'ScanModel', 'fixtures')) {
    $dir = Join-Path $bin $name
    if (Test-Path -LiteralPath $dir) { Copy-Item -LiteralPath $dir -Destination $package -Recurse }
}
foreach ($name in @('ScanModel', 'fixtures')) {
    $dir = Join-Path $bin $name
    if (Test-Path -LiteralPath $dir) { Copy-Item -LiteralPath $dir -Destination $package -Recurse -Force }
    else {
        $sourceDir = Join-Path $root $name
        if (Test-Path -LiteralPath $sourceDir) { Copy-Item -LiteralPath $sourceDir -Destination $package -Recurse }
    }
}
foreach ($name in @('ScanModel\detect.prototxt', 'ScanModel\detect.caffemodel', 'ScanModel\sr.prototxt', 'ScanModel\sr.caffemodel')) {
    if (-not (Test-Path -LiteralPath (Join-Path $package $name))) { throw "Package content missing: $name" }
}
$source = Join-Path $package 'source'
New-Item -ItemType Directory -Path $source | Out-Null
foreach ($name in @('app', 'src', 'tests', 'tools', 'ScanModel', 'fixtures')) {
    $dir = Join-Path $root $name
    if (Test-Path -LiteralPath $dir) { Copy-Item -LiteralPath $dir -Destination $source -Recurse }
}
foreach ($name in @('DESIGN.md', 'QR_PROBE.md', 'TEST_PLAN.md')) {
    $path = Join-Path $root "docs\$name"
    if (Test-Path -LiteralPath $path) {
        New-Item -ItemType Directory -Path (Join-Path $source 'docs') -Force | Out-Null
        Copy-Item -LiteralPath $path -Destination (Join-Path $source 'docs')
    }
}
foreach ($name in @('CMakeLists.txt', 'LICENSE', 'package-release.ps1', 'UI_DESIGN.md')) {
    $path = Join-Path $root $name
    if (Test-Path -LiteralPath $path) { Copy-Item -LiteralPath $path -Destination $source }
}
Copy-Item -LiteralPath (Join-Path $root 'README.md') -Destination $source
$licenses = Join-Path $package 'dependency-licenses'
New-Item -ItemType Directory -Path $licenses | Out-Null
$share = Join-Path $install 'share'
if (Test-Path -LiteralPath $share) {
    foreach ($port in (Get-ChildItem -LiteralPath $share -Directory)) {
        $copyright = Join-Path $port.FullName 'copyright'
        if (Test-Path -LiteralPath $copyright) {
            $dest = Join-Path $licenses $port.Name
            New-Item -ItemType Directory -Path $dest | Out-Null
            Copy-Item -LiteralPath $copyright -Destination (Join-Path $dest 'copyright.txt')
        }
    }
}
Copy-Item -LiteralPath (Join-Path $root 'RELEASE_README.txt') -Destination (Join-Path $package 'README.txt')
Compress-Archive -Path (Join-Path $package '*') -DestinationPath $archive
Write-Host ''
Write-Host "Package folder: $package"
Write-Host "Release ZIP: $archive"
Write-Host 'Done. Extract to a new folder and start Bh3_Scanner.exe.'
