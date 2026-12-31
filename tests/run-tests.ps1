# Converts generated Markdown trees and checks the .chm files with Windows' own HTML Help decoder.
#   .\tests\run-tests.ps1 [-Exe bin\md2chm.exe] [-Keep]
# hh.exe -decompile is an implementation of the format that is independent of md2chm.
param([string]$Exe = (Join-Path $PSScriptRoot '..\bin\md2chm.exe'), [switch]$Keep)
$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path
$work = Join-Path $env:TEMP "md2chm-tests-$PID"
$script:failed = 0
$script:passed = 0
$utf8 = New-Object Text.UTF8Encoding $false

function Assert-That([bool]$Ok, [string]$What) {
    if ($Ok) { $script:passed++ } else { $script:failed++; Write-Host "FAILED: $What" -ForegroundColor Red }
}
function Write-Text([string]$Path, [string]$Text) {
    New-Item -ItemType Directory -Force (Split-Path $Path) | Out-Null
    [IO.File]::WriteAllText($Path, $Text, $utf8)
}
function Write-Bytes([string]$Path, [byte[]]$Bytes) {
    New-Item -ItemType Directory -Force (Split-Path $Path) | Out-Null
    [IO.File]::WriteAllBytes($Path, $Bytes)
}
# Runs md2chm; returns its exit code and its output as one text.
function Invoke-Converter([string[]]$Arguments, [string]$Directory = $work) {
    $info = New-Object Diagnostics.ProcessStartInfo $Exe
    $info.Arguments = ($Arguments | ForEach-Object { '"' + $_ + '"' }) -join ' '
    $info.WorkingDirectory = $Directory
    $info.UseShellExecute = $false
    $info.RedirectStandardOutput = $info.RedirectStandardError = $true
    $info.StandardOutputEncoding = $info.StandardErrorEncoding = $utf8
    $p = [Diagnostics.Process]::Start($info)
    $err = $p.StandardError.ReadToEndAsync()
    $out = $p.StandardOutput.ReadToEnd()
    $p.WaitForExit()
    [pscustomobject]@{ Code = $p.ExitCode; Text = $out + $err.Result }
}
function Start-Decompile([string]$Chm, [string]$Out) {
    New-Item -ItemType Directory -Force $Out | Out-Null
    Start-Process "$env:windir\hh.exe" -ArgumentList '-decompile', $Out, $Chm -PassThru
}
function Expand-Chm([string]$Chm, [string]$Out) {
    $p = Start-Decompile $Chm $Out
    if (-not $p.WaitForExit(30000)) { $p.Kill(); throw "hh.exe hangs on $Chm" }
}
function Test-SameFile([string]$A, [string]$B) {
    (Test-Path -LiteralPath $A) -and (Test-Path -LiteralPath $B) -and
        (Get-FileHash -LiteralPath $A).Hash -eq (Get-FileHash -LiteralPath $B).Hash
}

New-Item -ItemType Directory -Force $work | Out-Null
try {
    # ---- links, names, anchors, front matter, encodings ----
    $src = "$work\docs"
    Write-Text "$src\README.md" @'
# Welcome & more

See [install](guide/install.md#step-2-run-it), [guide](guide), [no extension](guide/install),
[upper case](GUIDE/INSTALL.MD), [Greek](%CE%BF%CE%B4%CE%B7%CE%B3%CF%8C%CF%82.md#%CF%80%CF%81%CF%8E%CF%84%CE%B1-%CE%B2%CE%AE%CE%BC%CE%B1%CF%84%CE%B1),
[web](https://example.com/a?b=1&c=2), [self](#details), [missing](nowhere.md), [bad anchor](guide/install.md#nope).

![logo](img/my%20logo.png) <img src="img/my logo.png" width=10 alt='x > y'>

## Details

## Details

| a | b |
|---|--:|
| 1 | 2 |

- [x] done
- [ ] open
'@
    Write-Text "$src\guide\index.md" "---`ntitle: `"User guide`"`ndate: 2020-01-01`n---`n`nIntro text.`n"
    Write-Text "$src\guide\install.md" "Install`n=======`n`n## Step 1: get it`n`n``````c`nif (a < b && c) return;`n```````n`n## Step 2: run it`n`n[up](../README.md) [data](/data/zero.bin)`n"
    Write-Text "$src\guide\10-last.md" "# Tenth`n"
    Write-Text "$src\guide\9-ninth.md" "# Ninth`n"
    Write-Text "$src\guide\a b.md" "# Blank`n"
    Write-Text "$src\guide\a_b.md" "# Underscore`n"
    Write-Text "$src\.hidden\skip.md" "# Hidden`n"
    $greekName = -join [char[]](0x3BF, 0x3B4, 0x3B7, 0x3B3, 0x3CC, 0x3C2)
    $greekHeading = -join [char[]](0x3A0, 0x3C1, 0x3CE, 0x3C4, 0x3B1, 0x20, 0x3B2, 0x3AE, 0x3BC, 0x3B1, 0x3C4, 0x3B1)
    Write-Text "$src\$greekName.md" "# $greekHeading`n"
    Write-Bytes "$src\utf16.md" ([Text.Encoding]::Unicode.GetPreamble() + [Text.Encoding]::Unicode.GetBytes("# Wide $greekHeading`n"))
    Write-Bytes "$src\empty.md" @()
    $random = New-Object Random 1
    $noise = New-Object byte[] 200000
    $random.NextBytes($noise)
    Write-Bytes "$src\img\my logo.png" ($noise[0..999])
    Write-Bytes "$src\data\zero.bin" (New-Object byte[] 150000)

    $r = Invoke-Converter @('-o', "$work\docs.chm", '--lang', 'en-US', $src)
    Assert-That ($r.Code -eq 0) "conversion of the sample tree: $($r.Text)"
    Assert-That ($r.Text -match 'link target not found: nowhere\.md') 'a missing file is reported'
    Assert-That ($r.Text -match 'no such heading: install\.md#nope') 'a missing heading is reported'
    Assert-That ($r.Text -match '(?m)^2 warnings') "only the two bad links are reported: $($r.Text)"
    $x = "$work\docs.x"
    Expand-Chm "$work\docs.chm" $x
    $home1 = [IO.File]::ReadAllText("$x\README.htm")
    Assert-That ($home1.Contains('<title>Welcome &amp; more</title>')) 'title from the first heading'
    Assert-That ($home1.Contains('href="guide/install.htm#step-2-run-it"')) 'link to a heading of another page'
    Assert-That ($home1.Contains('<a href="guide/index.htm">guide</a>')) 'link to a folder'
    Assert-That ($home1.Contains('<a href="guide/install.htm">no extension</a>')) 'link without extension'
    Assert-That ($home1.Contains('<a href="guide/install.htm">upper case</a>')) 'link in another case'
    Assert-That ($home1.Contains('href="https://example.com/a?b=1&amp;c=2" target="_blank"')) 'web links open in the browser'
    Assert-That ($home1.Contains('<h2 id="details">') -and $home1.Contains('<h2 id="details-1">')) 'repeated headings get different anchors'
    Assert-That ($home1.Contains('<a href="nowhere.md">')) 'an unresolved link stays as it is'
    Assert-That ($home1.Contains("alt=`"x &gt; y`"")) 'attributes of raw HTML are kept'
    $greekLink = [regex]::Match($home1, '<a href="([\w.]+)#([\w-]+)">Greek</a>')
    Assert-That $greekLink.Success 'link to a file with a Greek name'
    $greekPage = [IO.File]::ReadAllText("$x\$($greekLink.Groups[1].Value)")
    Assert-That ($greekPage.Contains("<h1 id=`"$($greekLink.Groups[2].Value)`">$greekHeading</h1>")) 'Greek heading and its anchor'
    Assert-That ([IO.File]::ReadAllText("$x\utf16.htm").Contains("Wide $greekHeading")) 'UTF-16 input'
    $image = [regex]::Matches($home1, 'src="(img/[^"]+\.png)"')
    Assert-That ($image.Count -eq 2 -and $image[0].Value -eq $image[1].Value) 'both images refer to the same file'
    Assert-That (Test-SameFile "$src\img\my logo.png" "$x\$($image[0].Groups[1].Value)") 'image contents'
    Assert-That (Test-SameFile "$src\data\zero.bin" "$x\data\zero.bin") 'linked file contents'
    Assert-That (([IO.File]::ReadAllText("$x\guide\install.htm") -replace '</?span[^>]*>', '').Contains('if (a &lt; b &amp;&amp; c) return;')) 'code block'
    Assert-That ((Test-Path "$x\guide\a_b.htm") -and (Test-Path "$x\guide\a_b-2.htm")) 'names that would coincide stay apart'
    Assert-That (-not (Test-Path "$x\.hidden")) 'hidden folders are skipped'
    $toc = [Text.Encoding]::GetEncoding(1252).GetString([IO.File]::ReadAllBytes("$x\toc.hhc"))
    Assert-That ($toc.IndexOf('Welcome &amp; more') -lt $toc.IndexOf('User guide')) 'the index page comes first'
    Assert-That ($toc.IndexOf('"Ninth"') -lt $toc.IndexOf('"Tenth"')) 'numbers sort by value'
    Assert-That (([regex]::Matches($toc, '<UL>')).Count -eq ([regex]::Matches($toc, '</UL>')).Count) 'balanced contents'

    # ---- linked Markdown files become pages, also those that only a linked file links to ----
    $linked = "$work\linked"
    Write-Text "$linked\start\main.md" "# Main`n[api](api.md#calls) [again](API.md) [out](../other/guide.md) <a href='raw.md'>raw</a> [text](notes.txt) [folder](more) [short](brief) [none](gone.md) [dot](.dot/page.md)`n`n``[code](code.md)```n<!-- <a href='comment.md'>c</a> -->`n"
    Write-Text "$linked\start\api.md" "# Api`n`n## Calls`n`n[main](main.md) [deep](sub/deep.md)`n"
    Write-Text "$linked\start\sub\deep.md" "# Deep`n[api](../api.md#calls)`n"
    Write-Text "$linked\start\more\README.md" "# More`n"
    foreach ($name in 'raw', 'brief', 'code', 'comment', 'unlinked') { Write-Text "$linked\start\$name.md" "# Page $name`n" }
    Write-Text "$linked\start\notes.txt" 'notes'
    Write-Text "$linked\start\.dot\page.md" "# In a dot folder`n[back](../main.md) ![](pic.png)`n"
    Write-Bytes "$linked\start\.dot\pic.png" (1..50)
    Write-Text "$linked\other\guide.md" "# Guide`n"
    $r = Invoke-Converter @('-o', "$linked.chm", "$linked\start\main.md")
    Assert-That ($r.Code -eq 0 -and $r.Text -match '8 topics, 2 other' -and $r.Text -match 'linked Markdown files added: 7') "linked files are added: $($r.Text)"
    Assert-That ($r.Text -match '(?m)^1 warnings' -and $r.Text -match 'not found: gone\.md') "only the missing file is reported: $($r.Text)"
    Expand-Chm "$linked.chm" "$linked.x"
    $main = [IO.File]::ReadAllText("$linked.x\main.htm")
    Assert-That ($main.Contains('<a href="api.htm#calls">api</a> <a href="api.htm">again</a>')) 'links to an added page'
    Assert-That ($main -match '<a href="(ext/\w+/guide\.htm)">out</a>' -and (Test-Path "$linked.x\$($Matches[1])")) 'a linked file outside the folder'
    Assert-That ($main.Contains('<a href="more/README.htm">folder</a> <a href="brief.htm">short</a>')) 'links to a folder and without extension'
    Assert-That ([IO.File]::ReadAllText("$linked.x\sub\deep.htm").Contains('<h1 id="deep">Deep</h1>')) 'a file linked from a linked file is converted'
    Assert-That (-not (Get-ChildItem -Recurse "$linked.x" -Filter *.md)) 'no Markdown source gets into the help file'
    Assert-That (-not (Test-Path "$linked.x\unlinked.htm") -and -not (Test-Path "$linked.x\code.htm") -and -not (Test-Path "$linked.x\comment.htm")) 'files without a real link stay out'
    $toc = [IO.File]::ReadAllText("$linked.x\toc.hhc")
    Assert-That ($toc.Contains('value="_dot/page.htm"') -and $toc -notmatch 'Local" value="\.') 'no contents entry starts with a period'
    Assert-That ($main.Contains('<a href="_dot/page.htm">dot</a>') -and (Test-Path "$linked.x\_dot\page.htm")) 'a link into a folder whose name starts with a period'
    $dot = [regex]::Match([IO.File]::ReadAllText("$linked.x\_dot\page.htm"), '<a href="\.\./main\.htm">back</a> <img src="([^"]+)"')
    Assert-That ($dot.Success -and (Test-SameFile "$linked\start\.dot\pic.png" "$linked.x\_dot\$($dot.Groups[1].Value)")) 'links and images of a page in such a folder'
    Assert-That ($toc.IndexOf('"Main"') -lt $toc.IndexOf('"Api"') -and $toc.IndexOf('"Api"') -lt $toc.IndexOf('"Deep"')) 'added pages follow in the contents'

    # ---- containers of many sizes; decompiled at the same time ----
    $text = [Text.Encoding]::ASCII.GetBytes((1..9000 | ForEach-Object { "line $_ of $($_ * 7919 % 1009) words;" }) -join "`n")
    $sets = @{}
    foreach ($size in 1, 2, 3, 300, 32767, 32768, 32769, 65535, 65536, 65537, 131072, 200000) {
        $mix = New-Object byte[] $size
        for ($i = 0; $i -lt $size; $i += 5000) {
            $from = @($noise, $text)[($i / 5000) % 2]
            [Array]::Copy($from, $i % 100000, $mix, $i, [Math]::Min(5000, $size - $i))
        }
        $dir = "$work\size$size"
        Write-Bytes "$dir\mix.bin" $mix
        Write-Bytes "$dir\noise.bin" ([byte[]]($noise[0..($size - 1)]))
        Write-Bytes "$dir\text.txt" ([byte[]]($text[0..([Math]::Min($size, $text.Length) - 1)]))
        Write-Bytes "$dir\run.bin" ([byte[]](, 65 * $size))
        Write-Text "$dir\a.md" "# Size $size`n[1](mix.bin) [2](noise.bin) [3](text.txt) [4](run.bin)`n"
        $r = Invoke-Converter @('-o', "$dir.chm", $dir)
        Assert-That ($r.Code -eq 0) "conversion of size $size : $($r.Text)"
        $sets[$dir] = Start-Decompile "$dir.chm" "$dir.x"
    }
    # enough files for several levels of the directory
    $many = "$work\many"
    1..3000 | ForEach-Object { [IO.File]::WriteAllText(((New-Item -Force -ItemType Directory "$many\part$($_ % 30)").FullName + "\page-with-a-long-name-$_.md"), "# Page $_`n`nword$_ common text`n", $utf8) }
    $r = Invoke-Converter @('-o', "$many.chm", $many)
    Assert-That ($r.Code -eq 0 -and $r.Text -match '3000 topics') "conversion of 3000 files: $($r.Text)"
    $sets[$many] = Start-Decompile "$many.chm" "$many.x"
    foreach ($dir in $sets.Keys) {
        if (-not $sets[$dir].WaitForExit(60000)) { $sets[$dir].Kill(); Assert-That $false "hh.exe hangs on $dir.chm" }
        if ($dir -eq $many) { continue }
        foreach ($f in 'mix.bin', 'noise.bin', 'text.txt', 'run.bin') {
            Assert-That (Test-SameFile "$dir\$f" "$dir.x\$f") "$dir\$f survives compression"
        }
    }
    $pages = @(Get-ChildItem -Recurse "$many.x" -Filter 'page-*.htm')
    Assert-That ($pages.Count -eq 3000) "3000 files come back, got $($pages.Count)"
    $wrong = @($pages | Where-Object { -not [IO.File]::ReadAllText($_.FullName).Contains("word$($_.BaseName -replace '.*-') common") })
    Assert-That ($wrong.Count -eq 0) "every page has its own contents, $($wrong.Count) do not"

    # ---- same input, same output but for the time stamps; any number of threads ----
    foreach ($jobs in 1, 7) { [void](Invoke-Converter @('-q', '-j', "$jobs", '-o', "$work\j$jobs.chm", $many)) }
    Expand-Chm "$work\j1.chm" "$work\j1.x"
    Expand-Chm "$work\j7.chm" "$work\j7.x"
    Assert-That ((Get-Item "$work\j1.chm").Length -eq (Get-Item "$work\j7.chm").Length) 'the number of threads does not change the size'
    Assert-That (Test-SameFile "$work\j1.x\index.hhk" "$work\j7.x\index.hhk") 'the number of threads does not change the index'

    # ---- syntax highlighting: only tags are added, whatever the code looks like ----
    $source = [IO.File]::ReadAllText((Join-Path (Split-Path $PSScriptRoot) 'src\highlight.c'))
    $languages = @([regex]::Matches($source, '(?m)^    \{"([a-z][^"]*)",') | ForEach-Object { $_.Groups[1].Value -split ' ' })
    Assert-That ($languages.Count -gt 60) "language names are found, got $($languages.Count)"
    $q3 = "'" * 3
    $nasty = @(
        "#include <stdio.h>`nint main(void) { return x['a'] + 0x1Fu; } /* c <b> & `"q`" */ // end`n1..10 1.5e-3 a.b.class 'it''s'",
        "{`$IFDEF X} procedure T.Go; begin s := 'a''b' + #13#10 + `$FF; end; (* c *) { d }`n@media x { a:hover { color: #fff } } <a href=`"x`">&amp;</a>",
        "`$x = `${y}; `$env:PATH %PATH% %%i %1 `$ `$`$ % -eq --opt # c`nkey: v`n[s]`nk = 1`n<?php ?> <!-- c --> <# d #> --[[ e ]] rem z",
        "'open", "`"open`nnext", "/* open", "{ open", "<!-- open", "<a b=`"open", "$q3 open", "``open", "/re[/`"]x/g / 2", "`${open", "<", "&", "@", "#", "`$", "%", "0x", "1.", "\", "'\", "<a", "</",
        "+ added`n- removed`n@@ 1 @@`n--- a`n+++ b", "$greekHeading '$greekHeading' // $greekHeading")
    $doc = New-Object Text.StringBuilder "# Code`n"
    foreach ($language in $languages) {
        foreach ($code in $nasty) { [void]$doc.Append("`n~~~~~$language`n$code`n~~~~~`n`n~~~~~nosuchlanguage`n$code`n~~~~~`n") }
    }
    Write-Text "$work\code\a.md" $doc.ToString()
    $r = Invoke-Converter @('-o', "$work\code.chm", "$work\code")
    Assert-That ($r.Code -eq 0) "conversion of code blocks: $($r.Text)"
    Expand-Chm "$work\code.chm" "$work\code.x"
    $blocks = [regex]::Matches([IO.File]::ReadAllText("$work\code.x\a.htm"), '(?s)<pre><code class="language-([^"]*)">(.*?)</code></pre>')
    Assert-That ($blocks.Count -eq 2 * $languages.Count * $nasty.Count) "all code blocks are there, got $($blocks.Count)"
    $coloured = 0
    $changed = @(for ($i = 0; $i + 1 -lt $blocks.Count; $i += 2) {
        $text = $blocks[$i].Groups[2].Value
        $plain = $text -replace '<span class="h[a-z]">|</span>', ''
        if ($plain -cne $text) { $coloured++ }
        if ($plain -cne $blocks[$i + 1].Groups[2].Value) { "$($blocks[$i].Groups[1].Value): $plain" }
    })
    Assert-That ($changed.Count -eq 0) "highlighting keeps the code, not in $($changed.Count): $($changed | Select-Object -First 3)"
    Assert-That ($coloured -gt $languages.Count * 6) "code gets colours, in $coloured blocks"
    $samples = @(
        @('C', 'if (n) f("a"); // b', '<span class="hk">if</span> (n) <span class="hf">f</span>(<span class="hs">&quot;a&quot;</span>); <span class="hc">// b</span>'),
        @('delphi', "BEGIN s := 'it''s' + #13; END;", "<span class=`"hk`">BEGIN</span> s := <span class=`"hs`">'it''s'</span> + <span class=`"hs`">#13</span>; <span class=`"hk`">END</span>;"),
        @('json', '{"a": "b", "c": 1}', '{<span class="ht">&quot;a&quot;</span>: <span class="hs">&quot;b&quot;</span>, <span class="ht">&quot;c&quot;</span>: <span class="hn">1</span>}'),
        @('nosuchlanguage', 'if (1)', 'if (1)'))
    Write-Text "$work\samples\a.md" (($samples | ForEach-Object { "~~~~~$($_[0])`n$($_[1])`n~~~~~`n" }) -join "`n")
    [void](Invoke-Converter @('-q', '-o', "$work\samples.chm", "$work\samples"))
    Expand-Chm "$work\samples.chm" "$work\samples.x"
    $blocks = [regex]::Matches([IO.File]::ReadAllText("$work\samples.x\a.htm"), '(?s)<pre><code[^>]*>(.*?)\s*</code></pre>')
    for ($i = 0; $i -lt $samples.Count; $i++) { Assert-That ($blocks[$i].Groups[1].Value -ceq $samples[$i][2]) "$($samples[$i][0]) sample: $($blocks[$i].Groups[1].Value)" }

    $styles = @(Get-ChildItem (Join-Path (Split-Path $PSScriptRoot) 'styles\*.css') | ForEach-Object { $_.BaseName })
    Assert-That ($styles.Count -ge 12 -and $styles -contains 'default') "the styles are found, got $($styles.Count)"
    Assert-That ((Invoke-Converter @('--help')).Text -notmatch 'solarized') 'the help does not list the styles'
    $running = foreach ($style in $styles) {
        $r = Invoke-Converter @('--style', $style, '-o', "$work\style-$style.chm", "$src\guide\install.md")
        Assert-That ($r.Code -eq 0) "style $style : $($r.Text)"
        Start-Decompile "$work\style-$style.chm" "$work\style-$style.x"
    }
    $running | Wait-Process -Timeout 30
    $sheets = @($styles | ForEach-Object { [IO.File]::ReadAllText("$work\style-$_.x\md2chm.css") })
    Assert-That (@($sheets | Select-Object -Unique).Count -eq $styles.Count) 'every style has its own style sheet'
    $classes = @([regex]::Matches($source, '\bHL_[A-Z]+\b') | ForEach-Object { $_.Value } | Select-Object -Unique)
    $header = [IO.File]::ReadAllText((Join-Path (Split-Path $PSScriptRoot) 'src\highlight.h'))
    foreach ($class in $classes) {
        $selector = '\.' + [regex]::Match($header, "$class `"(\w+)`"").Groups[1].Value + '\b'
        Assert-That (@($sheets | Where-Object { $_ -notmatch $selector }).Count -eq 0) "every style colours $class"
    }
    # the program alone, then with a style of the user's own
    New-Item -ItemType Directory -Force "$work\app\styles" | Out-Null
    Copy-Item $Exe "$work\app\app.exe"
    $built, $script:Exe = $Exe, "$work\app\app.exe"
    Assert-That ((Invoke-Converter @('-o', "$work\alone.chm", "$src\guide\install.md")).Code -eq 0) 'the program works without its styles folder'
    Assert-That ((Invoke-Converter @('--style', 'dark', "$src\guide\install.md")).Code -eq 2) 'a style that is not there: exit code 2'
    Write-Text "$work\app\styles\mine.css" "/* my own look */`nbody { color: #123456; }`n"
    Assert-That ((Invoke-Converter @('--style', 'mine', '-o', "$work\mine.chm", "$src\guide\install.md")).Code -eq 0) 'an added style is used'
    Assert-That ((Invoke-Converter @('--style', 'styles/mine', "$src\guide\install.md")).Code -eq 2) 'a style is a name, not a path'
    $script:Exe = $built
    Expand-Chm "$work\alone.chm" "$work\alone.x"
    Expand-Chm "$work\mine.chm" "$work\mine.x"
    Assert-That (Test-SameFile "$work\alone.x\md2chm.css" "$work\style-default.x\md2chm.css") 'the built-in style is the default style'
    Assert-That (Test-SameFile "$work\mine.x\md2chm.css" "$work\app\styles\mine.css") 'the style sheet is the file as it is'
    Assert-That (-not ($sheets | Where-Object { $_.Split('{').Count -ne $_.Split('}').Count })) 'balanced style sheets'
    Assert-That ((Invoke-Converter @('--style', 'nope', $src)).Code -eq 2) 'unknown style: exit code 2'

    # ---- command line ----
    $version = [regex]::Match([IO.File]::ReadAllText((Join-Path (Split-Path $PSScriptRoot) 'src\version.h')), 'VERSION "([^"]+)"').Groups[1].Value
    Assert-That ((Invoke-Converter @('--version')).Text.Trim() -eq "md2chm $version") "--version shows $version"
    Assert-That ((Invoke-Converter @('--help')).Text.StartsWith("md2chm $version ")) 'the help starts with the version'
    $info = (Get-Item $Exe).VersionInfo
    Assert-That ($info.ProductVersion -eq $version -and $info.FileVersionRaw.ToString(3) -eq $version) "version of the file: $($info.ProductVersion), $($info.FileVersionRaw)"
    Assert-That ((Invoke-Converter @()).Code -eq 2) 'no input: exit code 2'
    Assert-That ((Invoke-Converter @('--nope', $src)).Code -eq 2) 'unknown option: exit code 2'
    Assert-That ((Invoke-Converter @('--toc-depth', '9', $src)).Code -eq 2) 'number out of range: exit code 2'
    Assert-That ((Invoke-Converter @("$work\none.md")).Code -eq 1) 'missing input: exit code 1'
    Assert-That ((Invoke-Converter @('-o', "$work\no\such\dir.chm", $src)).Code -eq 1) 'unwritable output: exit code 1'
    $r = Invoke-Converter @("$src\guide\*.md")
    Assert-That ($r.Code -eq 0 -and (Test-Path "$work\help.chm")) "file pattern and default name: $($r.Text)"
    $r = Invoke-Converter @("$src\guide\install.md")
    Assert-That ($r.Code -eq 0 -and (Test-Path "$work\install.chm")) "single file: $($r.Text)"
}
finally {
    if ($Keep) { Write-Host "Files kept in $work" } else { Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue }
}
Write-Host "$script:passed passed, $script:failed failed"
exit [int]($script:failed -gt 0)
