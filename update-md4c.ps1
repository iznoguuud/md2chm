# Replaces the copy of md4c in third_party\md4c by another release, builds md2chm and runs all tests.
#   .\update-md4c.ps1                  the newest release
#   .\update-md4c.ps1 -Version 0.5.2   this release
#   .\update-md4c.ps1 -Check           only says whether there is a newer one
# If the build or a test fails, the old files are put back and the program is built from them again.
# Nothing is committed. The viewer tests open windows for some seconds.
param([string]$Version, [switch]$Check)
$ErrorActionPreference = 'Stop'
$repo = 'mity/md4c'
$files = 'md4c.c', 'md4c.h', 'md4c-html.c', 'md4c-html.h', 'entity.c', 'entity.h'
$target = Join-Path $PSScriptRoot 'third_party\md4c'
$documents = 'README.md', 'CLAUDE.md' | ForEach-Object { Join-Path $PSScriptRoot $_ }
[Net.ServicePointManager]::SecurityProtocol = 'Tls12'
$ProgressPreference = 'SilentlyContinue'            # the progress bar slows downloads down

# the version is written in the documents only, once in each
$pattern = '(?<=md4c[^\r\n]{0,60}?)\b\d+\.\d+\.\d+\b'
$current = @($documents | ForEach-Object {
    $found = @([regex]::Matches([IO.File]::ReadAllText($_), $pattern))
    if ($found.Count -ne 1) { throw "$_ names md4c's version $($found.Count) times instead of once" }
    $found[0].Value
} | Select-Object -Unique)
if ($current.Count -ne 1) { throw "the documents name different versions of md4c: $($current -join ', ')" }
$current = $current[0]

if (-not $Version) {
    # md4c marks its releases with tags only
    $tags = Invoke-RestMethod -UseBasicParsing "https://api.github.com/repos/$repo/tags?per_page=100"
    $Version = @($tags | ForEach-Object { $_.name } | Where-Object { $_ -match '^release-\d+\.\d+\.\d+$' } |
        ForEach-Object { $_ -replace '^release-' } | Sort-Object { [version]$_ })[-1]
    if (-not $Version) { throw 'no release of md4c was found' }
}
if ($Version -notmatch '^\d+\.\d+\.\d+$') { throw "not a version: $Version" }
Write-Host "md4c here: $current, $(if ($PSBoundParameters.ContainsKey('Version')) { 'wanted' } else { 'newest release' }): $Version"
if ($Check -or $Version -eq $current) {
    if ($Version -eq $current) { Write-Host 'Nothing to do' }
    exit 0
}

$changes = @(git -C $PSScriptRoot status --porcelain -- third_party README.md CLAUDE.md)
if ($LASTEXITCODE) { throw 'git status failed' }
if ($changes) { throw "commit or undo these changes first:`n$($changes -join "`n")" }

$work = Join-Path $env:TEMP "update-md4c-$PID"
New-Item -ItemType Directory -Force "$work\new", "$work\old" | Out-Null
$replaced = $false

function Invoke-Script([string]$Path) {
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot $Path) | Out-Host
    if ($LASTEXITCODE) { throw "$Path failed" }
}

try {
    $zip = "$work\md4c.zip"
    Invoke-WebRequest -UseBasicParsing "https://github.com/$repo/archive/refs/tags/release-$Version.zip" -OutFile $zip
    Expand-Archive $zip "$work\new"
    $source = "$work\new\md4c-release-$Version"
    $new = @($files | ForEach-Object { "$source\src\$_" }) + "$source\LICENSE.md"
    $missing = @($new | Where-Object { -not (Test-Path $_) })
    if ($missing) { throw "release $Version lacks: $(($missing | Split-Path -Leaf) -join ', ')" }

    Copy-Item "$target\*" "$work\old"
    $texts = @{}
    foreach ($d in $documents) { $texts[$d] = [IO.File]::ReadAllBytes($d) }
    $replaced = $true
    Copy-Item $new $target -Force
    foreach ($d in $documents) {
        $text = [regex]::Replace([IO.File]::ReadAllText($d), $pattern, $Version)
        [IO.File]::WriteAllText($d, $text, (New-Object Text.UTF8Encoding $false))
    }

    Invoke-Script 'build.ps1'
    Invoke-Script 'tests\run-tests.ps1'
    Invoke-Script 'tests\viewer-tests.ps1'
    $replaced = $false                              # everything works: keep the new files
    Write-Host "md4c $current -> $Version. Look at the changes and commit them:"
    git -C $PSScriptRoot -c core.safecrlf=false diff --stat
}
finally {
    if ($replaced) {
        Write-Host "Putting md4c $current back" -ForegroundColor Yellow
        Copy-Item "$work\old\*" $target -Force
        foreach ($d in $documents) { [IO.File]::WriteAllBytes($d, $texts[$d]) }
        Invoke-Script 'build.ps1'
    }
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}
