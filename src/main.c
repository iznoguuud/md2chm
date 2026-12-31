#include "project.h"
#include "style.h"
#include "version.h"

static const char usage[] =
    "md2chm " VERSION " - converts Markdown files to a Windows help file (.chm)\n"
    COPYRIGHT ", " HOMEPAGE "\n"
    "\n"
    "usage: md2chm [options] <file.md | folder | pattern> ...\n"
    "\n"
    "  -o, --output FILE     the .chm file (default: named after the first input,\n"
    "                        in the current folder)\n"
    "  -t, --title TEXT      window title (default: the home page's title)\n"
    "      --home FILE       first page shown (default: the first page)\n"
    "      --style NAME      look of the pages: a .css file of the folder \"styles\"\n"
    "                        next to the program (default: default)\n"
    "      --css FILE        any other style sheet, instead of --style\n"
    "      --lang LANG       language such as en-US, el-GR or 0x408 (default: detected)\n"
    "      --toc-depth N     heading levels in contents and index, 0-6 (default: 3)\n"
    "  -j, --jobs N          number of threads (default: one per processor)\n"
    "  -q, --quiet           print errors only\n"
    "  -h, --help            show this text\n"
    "      --version         show the version\n"
    "\n"
    "A folder is converted with its subfolders; index.md or README.md is its first page.\n"
    "Markdown files that the pages link to are converted too.\n"
    "Exit code: 0 done, 1 failed, 2 wrong usage.";

static __declspec(noreturn) void usage_error(const char *what, const char *arg)
{
    Buf b = {0};
    DWORD done;
    buf_printf(&b, "error: %s%s\r\nTry: md2chm --help\r\n", what, arg);
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), b.p, (DWORD)b.n, &done, NULL);
    ExitProcess(2);
}

static int parse_number(const char *option, const char *s, int least, int most)
{
    char *end;
    long v = strtol(s, &end, 10);
    if (end == s || *end || v < least || v > most) usage_error("invalid number for ", option);
    return (int)v;
}

int wmain(int argc, wchar_t **argv)
{
    Options o = {0};
    int only_inputs = 0;
    o.toc_depth = 3;
    o.workers = (int)MIN_OF(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS), MAXIMUM_WAIT_OBJECTS);
    o.inputs = xmalloc((size_t)argc * sizeof(char *));

    for (int i = 1; i < argc; i++) {
        char *arg = from_wide(argv[i], -1), *value = NULL, *equals;
        if (only_inputs || arg[0] != '-' || !arg[1]) {
            o.inputs[o.input_count++] = arg;
            continue;
        }
        if (!strcmp(arg, "--")) {
            only_inputs = 1;
            continue;
        }
        if (arg[1] == '-' && (equals = strchr(arg, '=')) != NULL) {
            *equals = 0;
            value = equals + 1;
        }
#define IS(short_name, long_name) (!strcmp(arg, short_name) || !strcmp(arg, long_name))
        if (IS("", "--version")) {
            say("md2chm %s", VERSION);
            return 0;
        }
        if (IS("-h", "--help") || IS("-?", "/?")) {
            say("%s", usage);
            return 0;
        }
        if (IS("-q", "--quiet")) {
            o.quiet = 1;
            continue;
        }
        const char **text = IS("-o", "--output") ? &o.output : IS("-t", "--title") ? &o.title : IS("", "--home") ? &o.home :
                            IS("", "--style") ? &o.style : IS("", "--css") ? &o.css : IS("", "--lang") ? &o.language : NULL;
        int is_depth = IS("", "--toc-depth"), is_jobs = IS("-j", "--jobs");
#undef IS
        if (!text && !is_depth && !is_jobs) usage_error("unknown option ", arg);
        if (!value) {
            if (i + 1 >= argc) usage_error("missing value for ", arg);
            value = from_wide(argv[++i], -1);
        }
        if (text) *text = value;
        else if (is_depth) o.toc_depth = parse_number(arg, value, 0, 6);
        else o.workers = parse_number(arg, value, 1, MAXIMUM_WAIT_OBJECTS);
    }
    if (!o.input_count) usage_error("no input files", "");
    if (o.style && o.css) usage_error("--style and --css cannot be used together", "");
    if (!o.style) o.style = DEFAULT_STYLE;
    if (!style_exists(o.style)) usage_error("unknown style ", o.style);
    project_run(&o);
    ExitProcess(0);                             /* leaves freeing the memory to the system */
}
