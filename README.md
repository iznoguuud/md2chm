# md2chm

Converts Markdown files to a Windows help file (`.chm`), from the command line.

One small native program: it writes the CHM format itself and needs neither HTML Help Workshop nor any other tool. It uses all processor cores and converts thousands of files in seconds.

```
md2chm -o manual.chm docs
```

- Contents, index and full-text search, made from your files and their headings
- [22 styles](#styles), or your own style sheet
- [Syntax highlighting](#code) for about 25 languages
- Links between files and to headings keep working; linked files and images are included

## Getting it

For 64-bit Windows: download the zip file from the [latest release](https://github.com/iznoguuud/md2chm/releases/latest) and unpack it. There is no setup. The program is not signed, so Windows may ask before it runs it for the first time.

Or build it with Visual Studio's C++ tools (tested with Visual Studio 2026):

```
git clone https://github.com/iznoguuud/md2chm.git
cd md2chm
powershell -ExecutionPolicy Bypass -File build.ps1
```

This makes `bin\md2chm.exe` and `bin\styles`. Keep the folder `styles` next to the program; without it only the default style works. Nothing else is needed on the computer.

## Usage

```
md2chm [options] <file.md | folder | pattern> ...

md2chm README.md                              README.chm in the current folder
md2chm -o manual.chm -t "My manual" docs      a folder with its subfolders
md2chm -o manual.chm intro.md usage.md        these pages, in this order
md2chm -o manual.chm --style book docs\*.md   with another look
```

| Option | Meaning |
|---|---|
| `-o`, `--output FILE` | the `.chm` file; default: named after the first input, in the current folder |
| `-t`, `--title TEXT` | window title; default: the title of the home page |
| `--home FILE` | the page shown first; default: the first page |
| `--style NAME` | look of the pages, see [Styles](#styles); default: `default` |
| `--css FILE` | any other style sheet, instead of `--style` |
| `--lang LANG` | `en-US`, `el-GR`, `0x408`...; default: detected from the text |
| `--toc-depth N` | heading levels in contents and index, 0 to 6; default: 3 |
| `-j`, `--jobs N` | number of threads; default: one per processor |
| `-q`, `--quiet` | print errors only |
| `-h`, `--help` | show the options |
| `--version` | show the version |

Exit codes: 0 done, 1 failed, 2 wrong usage. Broken links are reported as warnings and do not fail the conversion.

## What becomes what

- **Markdown:** CommonMark with GitHub's tables, task lists, strikethrough and automatic links. Raw HTML is kept.
- **Contents:** folders become books. `index.md` or `README.md` is the page of its folder; the rest is sorted by name, with numbers by value (`2-x` before `10-x`). Headings are listed below their page.
- **Titles:** `title:` of a front matter block, else the first heading, else the file name.
- **Index:** all page titles and headings.
- **Search:** ignores case and accents, in Greek too.
- **Links:** links to other Markdown files and to headings (GitHub's anchors) lead to the right page. Web links open in the browser.
- **Linked files:** Markdown files that a page links to are converted too, also when you did not name them, and so are those that they link to. They follow at the end of the contents. Images and other linked files are put into the help file, from wherever they are.
- **Encodings:** UTF-8, UTF-16 with a byte order mark, or the system's code page.

### Code

Code blocks that name their language are coloured:

```c
int main(void)
{
    puts("Hello");   /* prints a line */
    return 0;
}
```

C, C++, C#, Java, Kotlin, JavaScript, TypeScript, JSON, Delphi, Python, GDScript, PHP, Go, Rust, Lua, SQL, Bash, PowerShell, batch files, CSS, YAML, INI, XML, HTML and diffs. Blocks without a language stay plain. The colours are part of the page, so no script runs in the help viewer.

## Styles

| Light | |
|---|---|
| `default` | clean and light, like GitHub |
| `book` | serif type on cream paper |
| `classic` | Windows help of the nineties |
| `compact` | small and dense, for reference manuals |
| `corporate` | blue title band, coloured table heads |
| `delphi` | WinHelp pages of Delphi 7 |
| `forest` | green, with leaf-coloured section bars |
| `manual` | technical manual with numbered sections |
| `minimal` | thin headings, wide margins |
| `msdn` | developer documentation of the 2000s |
| `newspaper` | justified serif text with a masthead |
| `solarized` | Solarized light, warm and low in contrast |
| `typewriter` | Courier on aged paper |
| `wiki` | wiki article, like MediaWiki's MonoBook skin |

| Dark | |
|---|---|
| `blueprint` | white drawing lines on blue graph paper |
| `contrast` | large type, black, white and yellow |
| `dark` | light text on dark grey |
| `dracula` | purple and pink on dark violet |
| `gruvbox` | warm retro colours on dark brown |
| `nord` | cool blue-grey |
| `ocean` | pale blue on deep navy, rounded panels |
| `terminal` | green on black, fixed width |

A style is one complete style sheet, code colours included, in the folder `styles` next to `md2chm.exe`. To add one, copy a `.css` file there and change it: its name is the style's name.

`.\preview.ps1` shows all styles in the browser, as the help viewer displays them (`-Style dark,book`: only these again; `-Source page.md`: with a page of yours).

## Limits

These come from the CHM format and Windows' viewer:

- Titles, contents and index are stored in one code page. Characters outside it appear as `?` there; the pages themselves are not affected. Set `--lang` if the wrong language is detected.
- Chinese, Japanese and Korean files get no full-text search.
- If Windows' own code page is not that of the file, the window's caption can be "HTML Help" instead of the title.
- Windows blocks the pages of `.chm` files that were downloaded or lie on a network drive. *Properties > Unblock* helps for downloaded ones.

## Development

`.\build.ps1` builds the program and copies `styles` to `bin\styles`; edit the styles in `styles`, not in the copy. `-Configuration Debug` builds `bin\md2chm-debug.exe` with the address sanitizer.

- `.\tests\run-tests.ps1` decodes converted files with Windows' `hh.exe` and compares them byte by byte.
- `.\tests\viewer-tests.ps1` searches in the real help viewer; its windows appear for some seconds.

- `.\update-md4c.ps1` replaces the included copy of md4c by its newest release and runs the tests; `-Check` only looks for one.

[CLAUDE.md](CLAUDE.md) describes the source files and lists facts about the CHM format that the public specification lacks or has wrong.

## License

[MIT](LICENSE), copyright (c) 2026 iznoguuud.

`third_party\md4c` is [md4c](https://github.com/mity/md4c) 0.5.3 by Martin Mitáš, also under the [MIT license](third_party/md4c/LICENSE.md).
