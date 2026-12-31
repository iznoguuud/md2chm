# Copies styles\ to bin\styles and builds bin\md2chm.exe (x64, no runtime DLLs needed) with the newest Visual Studio C++ compiler.
#   .\build.ps1 [-Configuration Release|Debug]
# Debug adds the address sanitizer and writes bin\md2chm-debug.exe.
param([ValidateSet('Release', 'Debug')][string]$Configuration = 'Release')
$ErrorActionPreference = 'Stop'

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path $vswhere)) { throw 'Visual Studio with the C++ tools is needed' }
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'The Visual Studio C++ tools are not installed' }

$env:PATH += ';' + (Split-Path $vswhere)   # vcvars64.bat calls vswhere by name

$obj = Join-Path $PSScriptRoot "obj\$Configuration"
$bin = Join-Path $PSScriptRoot 'bin'
New-Item -ItemType Directory -Force $obj, $bin | Out-Null
$common = '/nologo /std:c17 /utf-8 /MP /GF /Gy /DMD4C_USE_UTF8 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS'
if ($Configuration -eq 'Release') {
    $exe = "$bin\md2chm.exe"
    $flags = "$common /O2 /GL /MT /DNDEBUG"
    $link = '/LTCG /OPT:REF /OPT:ICF'
} else {
    $exe = "$bin\md2chm-debug.exe"
    $flags = "$common /Od /Zi /MT /fsanitize=address /Fd`"$obj\\`""
    $link = '/DEBUG /INCREMENTAL:NO'
}
# worker threads keep an interval's output on the stack
$script = @"
@call "$vs\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
@cl $flags /c /W4 /Fo"$obj\\" "$PSScriptRoot\src\*.c" || exit /b 1
@cl $flags /c /W0 /Fo"$obj\\" "$PSScriptRoot\third_party\md4c\*.c" || exit /b 1
@rc /nologo /i "$PSScriptRoot\styles" /i "$PSScriptRoot\src" /fo "$obj\program.res" "$PSScriptRoot\src\program.rc" || exit /b 1
@cl $flags /Fe"$exe" "$obj\*.obj" "$obj\program.res" /link $link /STACK:4194304 kernel32.lib user32.lib
"@
$cmd = Join-Path $obj 'build.cmd'
[IO.File]::WriteAllText($cmd, $script, [Text.Encoding]::Default)
& $env:ComSpec /d /c "`"$cmd`""
if ($LASTEXITCODE) { throw "The compiler failed with exit code $LASTEXITCODE" }
# the program reads its styles from here; files of other names in the folder are kept
New-Item -ItemType Directory -Force "$bin\styles" | Out-Null
Copy-Item "$PSScriptRoot\styles\*.css" "$bin\styles" -Force
Get-Item $exe | Select-Object Length, FullName | Format-Table -AutoSize -Wrap
