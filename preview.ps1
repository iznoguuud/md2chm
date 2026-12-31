# Shows the styles: converts a page with each of them, photographs it in the HTML Help viewer and
# opens all pictures as one page in the browser.
#   .\preview.ps1 [-Style dark,book] [-Source page.md] [-Exe bin\md2chm.exe] [-NoOpen]
# -Style: only these are photographed again; the others keep their last pictures. The page is
# %TEMP%\md2chm-styles\all-styles.html. Viewer windows appear for some seconds.
param(
    [string[]]$Style,
    [string]$Source = (Join-Path $PSScriptRoot 'tests\preview.md'),
    [string]$Exe = (Join-Path $PSScriptRoot 'bin\md2chm.exe'),
    [switch]$NoOpen,
    [string]$Chm,
    [string]$Picture
)
$ErrorActionPreference = 'Stop'

if ($Chm) {
    # child process: photographs one file
    Add-Type -Path (Join-Path $PSScriptRoot 'tests\HelpViewer.cs') -ReferencedAssemblies System.Drawing
    $window = [HelpViewer]::Open($Chm)
    Start-Sleep -Milliseconds 2500                  # for the page and the contents to be drawn
    [HelpViewer]::Photograph($window, $Picture)
    [Environment]::Exit(0)
}

if (-not (Test-Path $Exe)) { throw "$Exe not found: run build.ps1 first" }
$Exe = (Resolve-Path $Exe).Path
$Source = (Resolve-Path $Source).Path
$out = Join-Path $env:TEMP 'md2chm-styles'
New-Item -ItemType Directory -Force $out | Out-Null

# a style's name is that of its file, its description the first comment in it
$styles = @(Get-ChildItem (Join-Path (Split-Path $Exe) 'styles\*.css') | ForEach-Object {
    $comment = [regex]::Match([IO.File]::ReadAllText($_.FullName), '/\*\s*(.*?)\s*\*/').Groups[1].Value
    [pscustomobject]@{ Name = $_.BaseName; Description = $comment }
} | Sort-Object { $_.Name -ne 'default' }, Name)
if (-not $styles) { throw "no styles next to $Exe" }
$wanted = @($Style | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$unknown = @($wanted | Where-Object { $styles.Name -notcontains $_ })
if ($unknown) { throw "unknown style: $($unknown -join ', '); there are: $($styles.Name -join ', ')" }

$jobs = foreach ($s in $styles) {
    $png = Join-Path $out "$($s.Name).png"
    if ($wanted -and $wanted -notcontains $s.Name -and (Test-Path $png)) { continue }
    $file = Join-Path $out "$($s.Name).chm"
    & $Exe -q --style $s.Name -t "Style: $($s.Name)" -o $file $Source
    if ($LASTEXITCODE) { throw "the conversion with style $($s.Name) failed" }
    if (Test-Path $png) { Remove-Item $png }
    # not hidden: the viewer's window would be hidden too
    $process = Start-Process powershell.exe -NoNewWindow -PassThru -ArgumentList '-NoProfile', '-STA', '-ExecutionPolicy', 'Bypass',
        '-File', "`"$PSCommandPath`"", '-Chm', "`"$file`"", '-Picture', "`"$png`""
    [pscustomobject]@{ Name = $s.Name; Picture = $png; Process = $process }
}
$jobs.Process | Wait-Process -Timeout 60 -ErrorAction SilentlyContinue
$jobs.Process | Where-Object { -not $_.HasExited } | Stop-Process -Force
$failed = @($jobs | Where-Object { -not (Test-Path $_.Picture) })
if ($failed) { throw "no picture of: $($failed.Name -join ', ')" }

$stamp = Get-Date -Format yyyyMMddHHmmss            # makes the browser load the new pictures
$links = ($styles | ForEach-Object { "<a href=`"#$($_.Name)`">$($_.Name)</a>" }) -join "`n"
$sections = ($styles | ForEach-Object {
    "<section id=`"$($_.Name)`"><h2>$($_.Name)</h2><p>$([Net.WebUtility]::HtmlEncode($_.Description)) &mdash; " +
    "<code>md2chm --style $($_.Name)</code></p><img src=`"$($_.Name).png?$stamp`" alt=`"$($_.Name)`"></section>"
}) -join "`n"
$page = Join-Path $out 'all-styles.html'
[IO.File]::WriteAllText($page, @"
<!DOCTYPE html>
<html><head><meta charset="utf-8"><title>md2chm styles</title><style>
body { font: 16px 'Segoe UI', sans-serif; background: #ddd; color: #222; margin: 0; }
nav { position: sticky; top: 0; background: #fff; padding: 12px 24px; border-bottom: 1px solid #aaa; }
nav a { margin-right: 14px; color: #0969da; }
section { max-width: 1100px; margin: 24px auto; scroll-margin-top: 60px; }
h2 { margin: 0; }
p { margin: 4px 0 10px; }
img { max-width: 100%; display: block; }
</style></head><body>
<nav>$links</nav>
$sections
</body></html>
"@, (New-Object Text.UTF8Encoding $false))
Write-Host "$($styles.Count) styles, $(@($jobs).Count) photographed: $page"
if (-not $NoOpen) { Start-Process ([Uri]$page).AbsoluteUri }
