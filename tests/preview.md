# Getting started

Install the program and run it from the **command line**. See [the options](#options) or press `F1` for *help*.

## Example

```delphi
procedure TMainForm.OpenHelp(const Topic: string);
begin
  { shows one topic of the help file }
  if not FileExists(HelpFile) then
    raise Exception.Create('No help: ' + Topic);  // $2A
  HtmlHelp(Handle, PChar(HelpFile), HH_DISPLAY_TOPIC, 0);
end;
```

```json
{ "title": "My manual", "depth": 3, "search": true }
```

## Options

| Option | Meaning | Default |
|---|---|---|
| `--output` | the file to write | `help.chm` |
| `--jobs` | number of threads | all |

> **Note:** links to missing pages are reported.

- [x] contents and index
- [ ] printing
