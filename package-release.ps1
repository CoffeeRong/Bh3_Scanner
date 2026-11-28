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
# Qt 插件目录只收 *.dll：vcpkg 的插件目录带 .pdb 调试符号，不是运行库。
$qtPluginDirs = @('platforms', 'imageformats', 'styles', 'iconengines', 'networkinformation', 'tls')
foreach ($name in $qtPluginDirs) {
    $dir = Join-Path $bin $name
    if (Test-Path -LiteralPath $dir) {
        New-Item -ItemType Directory -Path (Join-Path $package $name) -Force | Out-Null
        Get-ChildItem -LiteralPath $dir -Filter '*.dll' -File | Copy-Item -Destination (Join-Path $package $name)
    }
}
# v0.5.0 打包清单整改：vcpkg app-local 部署只携带 platforms，清单要求 exe 旁具备标准 Qt 插件目录
# （imageformats/styles/tls 等）。构建输出缺的目录从 vcpkg 同版本 Qt6 插件目录补齐，同样只收 *.dll。
$qtPlugins = Join-Path $install 'Qt6\plugins'
foreach ($name in $qtPluginDirs) {
    $srcDir = Join-Path $qtPlugins $name
    $dstDir = Join-Path $package $name
    if ((Test-Path -LiteralPath $srcDir) -and (-not (Test-Path -LiteralPath $dstDir))) {
        New-Item -ItemType Directory -Path $dstDir | Out-Null
        Get-ChildItem -LiteralPath $srcDir -Filter '*.dll' -File | Copy-Item -Destination $dstDir
    }
}
# app-local 部署只带主程序的依赖；插件自身引用的第三方运行库要单独带上
# （imageformats\qjpeg → jpeg62，tls\qopensslbackend → libssl），否则该插件加载失败。
foreach ($dll in @('jpeg62.dll', 'libssl-3-x64.dll')) {
    $src = Join-Path $install "bin\$dll"
    if ((Test-Path -LiteralPath $src) -and (-not (Test-Path -LiteralPath (Join-Path $package $dll)))) {
        Copy-Item -LiteralPath $src -Destination $package
    }
}
# MSVC x64 运行库（msvcp140 / vcruntime140 / vcruntime140_1）：干净的 Windows 不预装
# VC++ Redistributable，缺了双击就起不来。从 Visual Studio 官方重分发目录（在微软允许
# 重分发的清单内）取与本次编译器同版本的一套，随包携带即免装。
$vsRoots = @()
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (Test-Path -LiteralPath $vswhere) {
    $vsRoots += (& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath) | Where-Object { $_ }
}
if ($env:VSINSTALLDIR) { $vsRoots += $env:VSINSTALLDIR }
if (Test-Path -LiteralPath (Join-Path ${env:ProgramFiles} 'Microsoft Visual Studio')) {
    $vsRoots += (Get-ChildItem -LiteralPath (Join-Path ${env:ProgramFiles} 'Microsoft Visual Studio') -Directory | ForEach-Object { $_.FullName })
}
$redistVersions = @()
foreach ($vsRoot in ($vsRoots | Select-Object -Unique)) {
    $redistRoot = Join-Path $vsRoot 'VC\Redist\MSVC'
    if (Test-Path -LiteralPath $redistRoot) {
        $redistVersions += Get-ChildItem -LiteralPath $redistRoot -Directory -ErrorAction SilentlyContinue
    }
}
$crtSource = $null
foreach ($ver in ($redistVersions | Sort-Object Name -Descending)) {
    $crt = Get-ChildItem -Path (Join-Path $ver.FullName 'x64') -Directory -Filter 'Microsoft.VC*.CRT' -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($crt -and (Test-Path -LiteralPath (Join-Path $crt.FullName 'msvcp140.dll'))) { $crtSource = $crt.FullName; break }
}
if ($crtSource) {
    foreach ($dll in @('msvcp140.dll', 'vcruntime140.dll', 'vcruntime140_1.dll', 'concrt140.dll')) {
        $src = Join-Path $crtSource $dll
        if ((Test-Path -LiteralPath $src) -and (-not (Test-Path -LiteralPath (Join-Path $package $dll)))) {
            Copy-Item -LiteralPath $src -Destination $package
        }
    }
    Write-Host "Bundled MSVC runtime from $crtSource"
}
else {
    Write-Warning 'MSVC redistributable not found; package relies on the system VC++ Redistributable.'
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
