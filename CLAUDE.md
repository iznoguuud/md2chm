# md2chm

Markdown to CHM converter: a command-line program in C, optimized for speed. See `README.md` for usage.

## Decisions (2026-12-25)
- Commits: author iznoguuud with GitHub’s no-reply address (set in this repository’s git config), no Co-Authored-By line.
- C, command line only.
- Native CHM writer; HTML Help Workshop's `hhc.exe` is not used.
- Show style previews always in `%TEMP%\md2chm-styles\all-styles.html`: all styles at full size, screenshots from the real
  viewer; no other images or sheets. `.\preview.ps1` makes and opens it.
- Styles are external, complete CSS files in `styles\` (`--style NAME`), each including everything, the colours of code too:
  their common rules are repeated on purpose. A change of a common rule goes into all of them. `default.css` is also a
  resource of the program.
- `--help` does not list the styles.
- Code is highlighted at conversion time, with one colour scheme for all styles (lighter shades in dark ones);
  only `github` has colours of its own.
- Page frame of every style but `github`: an outer border on the edges of the pane, a 10px gap, a single inner border.
  `github` has the outer border only, and the space of the extension around the text: 30px, 80px at the sides, 40px.
  Its text always fills the width of the pane, without a maximum.
- `delphi` follows the WinHelp pages of Delphi 7 (`d7vcl.hlp`): white header; grey was tried and rejected.
- `wiki` replicates the article pages of https://en.lfsmanual.net/wiki/Commands (MediaWiki 1.35, MonoBook skin) with their
  metrics, colours and icons; inline code looks like the commands there, `<kbd>` like the keys (2026-12-28).
- `styles\github.css` is not in git (2026-12-31): a local file, ignored, and in no release or README. Pack releases from a clean clone.
- `github` replicates the pages of the Chrome extension Markdown Reader (md-reader 3.6.35, light theme, text font SourceSans3)
  since 2026-12-31: values from the extension's `dist\content\style.css`, colours of code too. Before that it replicated the
  README pages of github.com. Bullets, checkboxes and underlines are drawn, since the viewer's look different.
  The font, Source Sans 3 regular and italic, is embedded as WOFF, reduced with fontTools to European letters and renamed
  `Page Sans`, since its license reserves the name "Source". Its bold is the regular with every outline moved outwards, by
  .020em for small text (weight 600) and .017em for headings (700), widths unchanged: so Chrome makes bold for a font without
  one, while the viewer's own is thinner and uneven.
- Links to Markdown files are followed: the files become pages.
- md4c parses the Markdown (`third_party\md4c`, release 0.5.3, unmodified: `update-md4c.ps1` replaces it by another release).

## Commands
- `.\build.ps1 [-Configuration Debug]`: Debug has the address sanitizer; to run it, put the folder of
  `clang_rt.asan_dynamic-x86_64.dll` (MSVC's `bin\Hostx64\x64`) on the PATH.
- `.\preview.ps1 [-Style a,b]`: after a change of a style run `build.ps1` first, the program reads `bin\styles`.
- `.\tests\run-tests.ps1 [-Exe bin\md2chm-debug.exe]`, `.\tests\viewer-tests.ps1` (opens viewer windows).
- `tests\HelpViewer.cs` hosts the viewer for `viewer-tests.ps1` and `preview.ps1`.
- Run both after a change to `fts.c`, `charset.c` or `help.c`: files that decode without an error can still fail in the viewer.

## Sources (`src`)
| File | Content |
|---|---|
| `main.c` | command line |
| `project.c` | input files, linked files, names, links, contents, index, the order of the steps |
| `page.c` | second pass over md4c's HTML: anchors, links, headings, search words |
| `highlight.c` | syntax highlighting: a table of languages and one scanner for most of them |
| `style.c` | finding the style sheets |
| `version.h`, `program.rc` | the version (only there), file properties, the built-in default style |
| `help.c` | the viewer's system files (`#SYSTEM`, `#TOPICS`, `#URLTBL`, `#WINDOWS`...) |
| `fts.c` | full-text index `$FIftiMain` |
| `charset.c` | language detection, code pages, word breaker table `$OBJINST` |
| `chm.c`, `lzx.c` | ITSF container, LZX compressor |
| `util.c` | buffers, hash map, UTF-8, files, folders, threads, messages |

## Facts about the format that the public specification lacks or has wrong
Checked against files made by `hhc.exe` 4.74.8702.
- `#URLTBL` must be sorted by a hash of the URL (`url_hash` in `help.c`), or search results open the wrong page.
- The counts in the leaves of `$FIftiMain` are base 128 with the *lowest* digit first, unlike the container's integers.
  It shows only for words on 128 or more pages.
- `$OBJINST` holds the word breaker's character table, and the viewer uses it for queries. Classes: 1 lower, 2 upper,
  3 digit, 4 comma, 5 period, 6 apostrophe, 9 wildcard, 12 ligature. The table and `words_char` must agree. `hhc` writes
  the Western table for every single-byte language, so its search for Greek words is unreliable.
- A contents entry whose path starts with a period (`.projects/a.htm`) opens an error page, although links to the page
  work; `inner_name` replaces the period with `_`.
- The directory is sorted by lower-case ASCII names.
- The last LZX frame is padded to 32 KB in the stream; the reset table has the real length.
- Inside the frame the page body scrolls, not the window: the viewer then ignores colours for the scrollbar.
- `border-radius` on the scrolling body makes scrolling slow: the viewer draws the whole page again at every step (6 to 10
  times the processor time). A rounded border can be drawn on `html::before` instead, with the body inside it.
- The viewer draws `text-decoration: underline` across the bottom of letters such as g; the styles use a bottom border.
- A window created by a process started with a hidden window state is hidden: test drivers must not start the viewer so.
