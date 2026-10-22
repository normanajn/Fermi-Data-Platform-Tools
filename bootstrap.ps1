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

# $ErrorActionPreference does not cover native commands, so a failing cmake,
# vcpkg or ctest would otherwise fall through to the "Done" line below and the
# script would report success with exit 0 (which is what CI reads).
function Invoke-Checked {
    param([Parameter(Mandatory)][scriptblock]$Command, [string]$What)
    & $Command
    if ($LASTEXITCODE -ne 0) {
        Write-Error "$What failed with exit code $LASTEXITCODE"
        exit $LASTEXITCODE
    }
}

if (-not $Vcpkg) { $Vcpkg = "C:\vcpkg" }
$triplet = "x64-windows"

if ($InstallDeps) {
    if (-not (Test-Path "$Vcpkg\vcpkg.exe")) {
        Invoke-Checked { git clone https://github.com/microsoft/vcpkg $Vcpkg } "git clone vcpkg"
        Invoke-Checked { & "$Vcpkg\bootstrap-vcpkg.bat" -disableMetrics } "bootstrap-vcpkg"
    }
    # No pybind11 here: it is taken from pip below (-Dpybind11_DIR). The vcpkg
    # port would also pull in vcpkg's own python3, whose cmake wrapper pins
    # Python3_INCLUDE_DIR/LIBRARY to that interpreter with NO_DEFAULT_PATH and
    # makes find_package(Python3 COMPONENTS Development.Module) fail here.
    $pkgs = @("curl", "openssl", "boost-json", "boost-program-options", "boost-property-tree", "yaml-cpp", "cppunit")
    if ($WithQt) { $pkgs += "qtbase" }
    Invoke-Checked { & "$Vcpkg\vcpkg.exe" install --triplet $triplet @pkgs } "vcpkg install"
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
Invoke-Checked { cmake -S . -B $BuildDir -A x64 `
    "-DCMAKE_TOOLCHAIN_FILE=$Vcpkg\scripts\buildsystems\vcpkg.cmake" `
    "-DFDP_WITH_XROOTD=OFF" "-DFDP_BUILD_QT=$qt" "-DFDP_BUILD_PYTHON=ON" `
    "-DPython3_EXECUTABLE=$PWD\venv\Scripts\python.exe" "-Dpybind11_DIR=$pybind" } "cmake configure"
Invoke-Checked { cmake --build $BuildDir --config $type --parallel } "cmake build"
if (-not $NoTests) {
    Invoke-Checked { ctest --test-dir $BuildDir -C $type --output-on-failure } "ctest"
}
Write-Host "Done. Try: $BuildDir\$type\fdp-ls.exe -l /amsc/public"
