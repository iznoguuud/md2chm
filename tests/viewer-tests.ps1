# Opens converted files in the HTML Help viewer, runs searches and compares the hits.
#   .\tests\viewer-tests.ps1 [-Exe bin\md2chm.exe]
# Viewer windows appear for some seconds; they belong to child processes of this script. The viewer's
# buttons are found by their English captions. run-tests.ps1 covers what needs no window.
param([string]$Exe = (Join-Path $PSScriptRoot '..\bin\md2chm.exe'), [string]$Chm, [string]$Report)
$ErrorActionPreference = 'Stop'
$utf8 = New-Object Text.UTF8Encoding $false

if ($Chm) {
    # child process: hosts the viewer for one file and answers the queries in <report>.queries
    Add-Type -Path (Join-Path $PSScriptRoot 'HelpViewer.cs') -ReferencedAssemblies System.Drawing
    $zero = [IntPtr]::Zero
    $answers = New-Object Collections.Generic.List[string]
    $window = [HelpViewer]::Open($Chm)
    Start-Sleep -Milliseconds 1200
    $tree = [HelpViewer]::Child($window, 'SysTreeView32', '')
    $answers.Add([string][int][HelpViewer]::SendMessageW($tree, 0x1105, $zero, $zero))
    $queries = [IO.File]::ReadAllLines("$Report.queries")
    if ($queries.Count) {
        $search = [Runtime.InteropServices.Marshal]::AllocHGlobal(40)     # an empty HH_FTS_QUERY shows the Search tab
        0..9 | ForEach-Object { [Runtime.InteropServices.Marshal]::WriteInt32($search, $_ * 4, 0) }
        [Runtime.InteropServices.Marshal]::WriteInt32($search, 40)
        [void][HelpViewer]::HtmlHelpW($zero, $Chm, 3, $search)
        Start-Sleep -Milliseconds 700
        $edit = [HelpViewer]::Child($window, 'Edit', ''); $list = [HelpViewer]::Child($window, 'SysListView32', '')
        $go = [HelpViewer]::Child($window, 'Button', 'List Topics')
        if ($edit -eq $zero -or $list -eq $zero -or $go -eq $zero) { throw 'the controls of the Search tab were not found' }
        foreach ($query in $queries) {
            [void][HelpViewer]::SendMessageW($list, 0x1009, $zero, $zero)     # the viewer keeps old hits when it finds none
            [void][HelpViewer]::SendMessageW($edit, 0x000C, $zero, $query)
            [void][HelpViewer]::PostMessageW($go, 0x00F5, $zero, $zero)
            $box = $zero
            for ($i = 0; $i -lt 40 -and -not [HelpViewer]::Count($list) -and $box -eq $zero; $i++) { Start-Sleep -Milliseconds 50; $box = [HelpViewer]::MessageBox() }
            if ($box -ne $zero) { [void][HelpViewer]::PostMessageW($box, 0x0010, $zero, $zero); Start-Sleep -Milliseconds 200 }
            Start-Sleep -Milliseconds 100
            $n = [HelpViewer]::Count($list)
            $first = if ($n) { [HelpViewer]::Item($list, 0) } else { '' }
            $answers.Add("$n`t$first")
        }
    }
    [IO.File]::WriteAllLines($Report, $answers, $utf8)
    [Environment]::Exit(0)
}

$work = Join-Path $env:TEMP "md2chm-viewer-$PID"
$random = New-Object Random 5
function Get-Text([int[]]$Codes) { -join [char[]]$Codes }
function New-Words([int]$First, [int]$Last) {
    (1..60 | ForEach-Object { -join (1..$random.Next(5, 10) | ForEach-Object { [char]$random.Next($First, $Last + 1) }) }) -join ' '
}
# 150 pages: words on all of them have counts of two bytes, and the index needs several nodes.
function New-Pages([string]$Name, [string]$Title, [int]$First, [int]$Last, [string]$Special) {
    New-Item -ItemType Directory -Force "$work\$Name" | Out-Null
    foreach ($i in 1..150) {
        $text = "# $Title $i`n`n$(if ($i -eq 77) { $Special }) $(New-Words $First $Last)`n`nshared`n"
        [IO.File]::WriteAllText("$work\$Name\p$i.md", $text, $utf8)
    }
}
$failed = $passed = 0
function Assert-That([bool]$Ok, [string]$What) {
    if ($Ok) { $script:passed++ } else { $script:failed++; Write-Host "FAILED: $What" -ForegroundColor Red }
}

try {
    $people = Get-Text 0x386, 0x3BD, 0x3B8, 0x3C1, 0x3C9, 0x3C0, 0x3BF, 0x3C2             # capital and accent first, final sigma
    $plain = Get-Text 0x3B1, 0x3BD, 0x3B8, 0x3C1, 0x3C9, 0x3C0, 0x3BF, 0x3C3
    $upper = Get-Text 0x391, 0x39D, 0x398, 0x3A1, 0x3A9, 0x3A0, 0x39F, 0x3A3
    $page = Get-Text 0x3A3, 0x3B5, 0x3BB, 0x3AF, 0x3B4, 0x3B1
    $russian = Get-Text 0x41F, 0x440, 0x438, 0x432, 0x435, 0x442
    $cafe = 'caf' + [char]0xE9
    New-Pages 'greek' $page 0x3C3 0x3C9 "$people xyz"
    New-Pages 'russian' $russian 0x440 0x44F "$russian xyz"
    New-Pages 'latin' 'Page' 0x67 0x7A "$cafe don't it$([char]0x2019)s 3.14.15 1,000 foo_bar well-known a.b xyz"
    New-Item -ItemType Directory -Force "$work\japanese" | Out-Null
    [IO.File]::WriteAllText("$work\japanese\a.md", "# $(Get-Text 0x65E5, 0x672C, 0x8A9E)`n`n$(Get-Text 0x3053, 0x3093, 0x306B, 0x3061, 0x306F)`n", $utf8)

    # query, number of hits
    $sets = [ordered]@{
        greek    = @(@($people, 1), @($plain, 1), @($upper, 1), @("`"$people xyz`"", 1), @("`"xyz $people`"", 0), @('shared', 150), @($page, 150), @('missing', 0))
        russian  = @(@($russian.ToUpper(), 150), @('xyz', 1), @('shared', 150))
        latin    = @(@($cafe, 1), @('cafe', 1), @("don't", 1), @('dont', 1), @("it's", 1), @('3.14.15', 1), @('1,000', 1), @('1000', 1), @('foo_bar', 1), @('well-known', 1), @('sha*', 150), @('PAGE', 150), @('missing', 0))
        japanese = @()
    }
    $children = foreach ($name in $sets.Keys) {
        & $Exe -q -o "$work\$name.chm" "$work\$name"
        Assert-That ($LASTEXITCODE -eq 0) "conversion of $name"
        [IO.File]::WriteAllLines("$work\$name.txt.queries", [string[]]@($sets[$name] | ForEach-Object { $_[0] }), $utf8)
        Start-Process powershell.exe -NoNewWindow -PassThru -ArgumentList '-NoProfile', '-STA', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"", '-Chm', "`"$work\$name.chm`"", '-Report', "`"$work\$name.txt`""
    }
    $children | Wait-Process -Timeout 50 -ErrorAction SilentlyContinue
    $children | Where-Object { -not $_.HasExited } | Stop-Process -Force
    foreach ($name in $sets.Keys) {
        if (-not (Test-Path "$work\$name.txt")) { Assert-That $false "the viewer gave no answer for $name"; continue }
        $answers = [IO.File]::ReadAllLines("$work\$name.txt")
        Assert-That ([int]$answers[0] -eq $(if ($name -eq 'japanese') { 1 } else { 150 })) "contents of $name : $($answers[0]) entries"
        for ($i = 0; $i -lt $sets[$name].Count; $i++) {
            $query, $want = $sets[$name][$i]
            $got, $first = $answers[$i + 1] -split "`t"
            Assert-That ([int]$got -eq $want) "$name, search for [$query]: $got hits, expected $want"
            if ($want -eq 1) { Assert-That ($first -match ' 77$') "$name, search for [$query] found '$first'" }
        }
    }
}
finally { Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue }
Write-Host "$passed passed, $failed failed"
exit [int]($failed -gt 0)
