#include "style.h"

#define STYLE_EXT ".css"

static char *styles_folder(void)
{
    wchar_t path[2048];
    DWORD n = GetModuleFileNameW(NULL, path, COUNT_OF(path));
    if (!n || n >= COUNT_OF(path)) die("the program's folder is not known");
    char *program = from_wide(path, (int)n), *folder = parent_path(program), *styles = join_path(folder, "styles");
    free(program);
    free(folder);
    return styles;
}

/* The style's file, or NULL if the name is not a plain name. */
static char *style_path(const char *name)
{
    if (!*name || strpbrk(name, "\\/:*?\"<>|")) return NULL;
    Buf file = {0};
    buf_printf(&file, "%s" STYLE_EXT, name);
    char *folder = styles_folder(), *path = join_path(folder, buf_cstr(&file));
    free(folder);
    buf_free(&file);
    return path;
}

int style_exists(const char *name)
{
    char *path = style_path(name);
    int found = path && is_file(path);
    free(path);
    return found || !_stricmp(name, DEFAULT_STYLE);
}

/* The default style is also a resource of the program, which so works without the folder. */
static void built_in_css(Buf *out)
{
    HRSRC found = FindResourceW(NULL, L"DEFAULT_CSS", (LPCWSTR)RT_RCDATA);
    HGLOBAL data = found ? LoadResource(NULL, found) : NULL;
    if (!data) die("the built-in style is missing");
    buf_put(out, LockResource(data), SizeofResource(NULL, found));
}

void style_css(const char *name, Buf *out)
{
    char *path = style_path(name);
    if (path && is_file(path)) {
        if (!read_file(path, out)) die("cannot read %s", path);
    } else {
        built_in_css(out);
    }
    free(path);
}
