param(
    [string]$VcVars = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
New-Item -ItemType Directory -Force (Join-Path $root "build") | Out-Null

$cmd = "`"$VcVars`" && cl /nologo /std:c++17 /O2 /MT /W4 /WX /EHsc- /LD `"$root\src\heap_adjuster.cpp`" /Fo`"$root\build\heap_adjuster.obj`" /Fe`"$root\build\HeapAdjuster.ghmod.dll`" /link /OPT:REF /OPT:ICF /INCREMENTAL:NO /DEBUG:NONE /IMPLIB:`"$root\build\HeapAdjuster.lib`" kernel32.lib"
cmd.exe /c $cmd
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}
Write-Host "Built $root\build\HeapAdjuster.ghmod.dll"
