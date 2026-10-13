# bootstrap.ps1 - set up Fermi Data Platform Tools on Windows 11.
# Dependencies come from vcpkg (manifest-free classic mode); the Python venv is venv\.
# Usage: powershell -ExecutionPolicy Bypass -File bootstrap.ps1 [-InstallDeps] [-WithQt] [-Debug] [-NoTests]
param(
    [switch]$InstallDeps,
    [switch]$WithQt,
    [switch]$Debug,
    [switch]$NoBuild,
    [switch]$NoTests,
    [string]$BuildDir = "build",
    [string]$Vcpkg = $env:VCPKG_ROOT,
    [string]$HtgettokenSrc = ""
)
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

if (-not $Vcpkg) { $Vcpkg = "C:\vcpkg" }
$triplet = "x64-windows"

if ($InstallDeps) {
    if (-not (Test-Path "$Vcpkg\vcpkg.exe")) {
        git clone https://github.com/microsoft/vcpkg $Vcpkg
        & "$Vcpkg\bootstrap-vcpkg.bat" -disableMetrics
    }
    $pkgs = @("curl", "openssl", "boost-json", "boost-program-options", "boost-property-tree", "yaml-cpp", "cppunit", "pybind11")
    if ($WithQt) { $pkgs += "qtbase" }
    & "$Vcpkg\vcpkg.exe" install --triplet $triplet @pkgs
}

# Python virtual environment
if (-not (Test-Path "venv\Scripts\python.exe")) { py -3 -m venv venv }
& venv\Scripts\python.exe -m pip install -q --upgrade pip
& venv\Scripts\python.exe -m pip install -q --upgrade -r requirements.txt
if ($HtgettokenSrc) { & venv\Scripts\python.exe -m pip install -q --upgrade $HtgettokenSrc }
if ($NoBuild) { exit 0 }

$type = if ($Debug) { "Debug" } else { "RelWithDebInfo" }
$qt = if ($WithQt) { "ON" } else { "OFF" }
$pybind = & venv\Scripts\python.exe -m pybind11 --cmakedir
cmake -S . -B $BuildDir -A x64 `
    "-DCMAKE_TOOLCHAIN_FILE=$Vcpkg\scripts\buildsystems\vcpkg.cmake" `
    "-DFDP_WITH_XROOTD=OFF" "-DFDP_BUILD_QT=$qt" "-DFDP_BUILD_PYTHON=ON" `
    "-DPython3_EXECUTABLE=$PWD\venv\Scripts\python.exe" "-Dpybind11_DIR=$pybind"
cmake --build $BuildDir --config $type --parallel
if (-not $NoTests) { ctest --test-dir $BuildDir -C $type --output-on-failure }
Write-Host "Done. Try: $BuildDir\$type\fdp-ls.exe -l /amsc/public"
