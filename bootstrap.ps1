# bootstrap.ps1 - set up Fermi Data Platform Tools on Windows 11.
# Dependencies come from vcpkg (manifest-free classic mode); the Python venv is venv\.
# Usage: powershell -ExecutionPolicy Bypass -File bootstrap.ps1 [-InstallDeps] [-Debug] [-NoTests]
param(
    [switch]$InstallDeps,
    [switch]$Debug,
    [switch]$NoBuild,
    [switch]$NoTests,
    [string]$BuildDir = "build",
    [string]$Vcpkg = $env:VCPKG_ROOT,
    [string]$HtgettokenSrc = ""
)
$ErrorActionPreference = "Stop"
# "Stop" does not cover native programs: check their exit status explicitly.
function Assert-Native([string]$What) {
    # Not Write-Error: with "Stop" it would end the script with exit 1, not the program's status.
    if ($LASTEXITCODE -ne 0) { [Console]::Error.WriteLine("$What failed (exit $LASTEXITCODE)"); exit $LASTEXITCODE }
}
Set-Location $PSScriptRoot

if (-not $Vcpkg) { $Vcpkg = "C:\vcpkg" }
$triplet = "x64-windows"

if ($InstallDeps) {
    if (-not (Test-Path "$Vcpkg\vcpkg.exe")) {
        git clone https://github.com/microsoft/vcpkg $Vcpkg; Assert-Native "git clone vcpkg"
        & "$Vcpkg\bootstrap-vcpkg.bat" -disableMetrics; Assert-Native "bootstrap-vcpkg"
    }
    # No pybind11 here: it is taken from pip below (-Dpybind11_DIR). The vcpkg
    # port would also pull in vcpkg's own python3, whose cmake wrapper pins
    # Python3_INCLUDE_DIR/LIBRARY to that interpreter with NO_DEFAULT_PATH and
    # makes find_package(Python3 COMPONENTS Development.Module) fail here.
    $pkgs = @("curl", "openssl", "boost-json", "boost-program-options", "boost-property-tree", "yaml-cpp", "cppunit")
    & "$Vcpkg\vcpkg.exe" install --triplet $triplet @pkgs; Assert-Native "vcpkg install"
}

# Python virtual environment
if (-not (Test-Path "venv\Scripts\python.exe")) { py -3 -m venv venv; Assert-Native "python -m venv" }
& venv\Scripts\python.exe -m pip install -q --upgrade pip; Assert-Native "pip install pip"
# The upstream distribution "htgettoken" installs the same files as ours.
$installed = & venv\Scripts\python.exe -m pip list --format=freeze
if ($installed -match "^htgettoken==") { & venv\Scripts\python.exe -m pip uninstall -q -y htgettoken Fermi-Data-Platform-htgettoken; Assert-Native "pip uninstall htgettoken" }
& venv\Scripts\python.exe -m pip install -q --upgrade -r requirements.txt; Assert-Native "pip install -r requirements.txt"
if ($HtgettokenSrc) { & venv\Scripts\python.exe -m pip install -q --upgrade $HtgettokenSrc; Assert-Native "pip install htgettoken" }
if ($NoBuild) { exit 0 }

$type = if ($Debug) { "Debug" } else { "RelWithDebInfo" }
$pybind = & venv\Scripts\python.exe -m pybind11 --cmakedir; Assert-Native "pybind11 --cmakedir"
cmake -S . -B $BuildDir -A x64 `
    "-DCMAKE_TOOLCHAIN_FILE=$Vcpkg\scripts\buildsystems\vcpkg.cmake" `
    "-DFDP_WITH_XROOTD=OFF" "-DFDP_BUILD_PYTHON=ON" `
    "-DPython3_EXECUTABLE=$PWD\venv\Scripts\python.exe" "-Dpybind11_DIR=$pybind"
Assert-Native "cmake configure"
cmake --build $BuildDir --config $type --parallel; Assert-Native "cmake --build"
if (-not $NoTests) { ctest --test-dir $BuildDir -C $type --output-on-failure; Assert-Native "ctest" }
Write-Host "Done. Try: $BuildDir\$type\fdp-ls.exe -l /amsc/public"
