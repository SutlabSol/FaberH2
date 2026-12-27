param(
    [ValidateSet("Release", "Debug", "RelWithDebInfo")]
    [string]$Config = "Release",
    [string]$Target = ""
)

$ErrorActionPreference = "Stop"

$PortDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$BuildDir = Join-Path $PortDir ("build\win32-" + $Config.ToLower())
$Vcvars = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat"
$Cmake = "C:\Users\LeviB\AppData\Roaming\Python\Python314\site-packages\cmake\data\bin\cmake.exe"
$Ninja = "C:\Users\LeviB\AppData\Local\Programs\Python\Python314\Scripts\ninja.exe"

if (-not (Test-Path $Vcvars)) { throw "vcvars32.bat not found at $Vcvars" }
if (-not (Test-Path $Cmake)) { throw "cmake.exe not found at $Cmake" }
if (-not (Test-Path $Ninja)) { throw "ninja.exe not found at $Ninja" }

$TargetArg = ""
if ($Target -ne "") {
    $TargetArg = "--target $Target"
}

$Cmd = "`"$Vcvars`" && `"$Cmake`" -G Ninja -S `"$PortDir`" -B `"$BuildDir`" -DCMAKE_BUILD_TYPE=$Config -DCMAKE_MAKE_PROGRAM=`"$Ninja`" && `"$Cmake`" --build `"$BuildDir`" $TargetArg"
cmd /c $Cmd
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}
