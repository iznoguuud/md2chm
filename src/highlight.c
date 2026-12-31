#include "highlight.h"

/* ---- languages ---- */

enum {
    NO_CASE = 1 << 0,                           /* keywords in any case */
    DOUBLED = 1 << 1,                           /* a doubled quote stands for the quote */
    TRIPLE = 1 << 2,                            /* triple-quoted strings */
    MULTILINE = 1 << 3,                         /* any string can span lines */
    RAW_SINGLE = 1 << 4,                        /* no escapes in single quotes */
    LIFETIMES = 1 << 5,                         /* a single quote need not start a string */
    COMMENT_AFTER_SPACE = 1 << 6,               /* line comments start a line or follow a space */
    COMMENT_AT_LINE_START = 1 << 7,
    PREPROCESSOR = 1 << 8,                      /* lines starting with # */
    PASCAL_CODE = 1 << 9,                            /* {$directives}, $hex numbers, #13 characters */
    DOLLAR_VARS = 1 << 10,
    PERCENT_VARS = 1 << 11,
    AT_WORDS = 1 << 12,                         /* @decorator, @media */
    DASH_WORDS = 1 << 13,                       /* a hyphen is part of a name */
    DASH_OPTIONS = 1 << 14,                     /* -Name after a space */
    KEY_COLON = 1 << 15,                        /* name: inside braces */
    KEY_COLON_SPACE = 1 << 16,                  /* name: followed by a space or line end */
    KEY_EQUALS = 1 << 17,                       /* name = */
    STRING_KEYS = 1 << 18,                      /* "name": */
    SECTIONS = 1 << 19,                         /* [section] lines */
    REGEX = 1 << 20,                            /* /pattern/ */
    PHP_TAGS = 1 << 21,
    MARKUP = 1 << 22,                           /* these two have scanners of their own */
    DIFF = 1 << 23
};

typedef struct {
    const char *names;                          /* as written after ```, separated by spaces */
    const char *keywords, *types;
    const char *line[2];                        /* line comments */
    const char *block[2][2];                    /* block comments: start, end */
    const char *quotes;
    char escape;                                /* inside strings, 0 = none */
    uint32_t flags;
} Language;

#define SLASHES {"//", NULL}
#define C_BLOCK {{"/*", "*/"}}
#define C_WORDS "break case continue default do else for goto if return sizeof static struct switch while const enum extern "
#define C_TYPES "void char short int long float double signed unsigned bool size_t ssize_t ptrdiff_t wchar_t " \
                "int8_t int16_t int32_t int64_t uint8_t uint16_t uint32_t uint64_t intptr_t uintptr_t FILE NULL true false " \
                "BOOL BYTE WORD DWORD HANDLE HWND LPCSTR LPSTR LPCWSTR LPWSTR UINT LONG TRUE FALSE "
#define JS_WORDS "async await break case catch class const continue debugger default delete do else export extends finally for from " \
                 "function get if import in instanceof let new of return set static super switch this throw try typeof var void while with yield "
#define JS_TYPES "true false null undefined NaN Infinity Array Boolean Date Error JSON Map Math Number Object Promise Proxy RegExp Set " \
                 "String Symbol WeakMap console document window globalThis module require process "

static const Language languages[] = {
    {"c h", C_WORDS "auto inline register restrict typedef union volatile _Static_assert _Thread_local", C_TYPES,
     SLASHES, C_BLOCK, "\"'", '\\', PREPROCESSOR},
    {"cpp c++ cc cxx hpp hh", C_WORDS
     "auto inline register typedef union volatile alignas alignof and catch class co_await co_return co_yield concept consteval "
     "constexpr constinit const_cast decltype delete dynamic_cast explicit export final friend import module mutable namespace new "
     "noexcept not operator or override private protected public reinterpret_cast requires static_assert static_cast template this "
     "thread_local throw try typeid typename using virtual",
     C_TYPES "nullptr std string string_view vector map set unordered_map array optional variant unique_ptr shared_ptr",
     SLASHES, C_BLOCK, "\"'", '\\', PREPROCESSOR},
    {"csharp cs c#",
     "abstract as async await base break case catch checked class const continue default delegate do else enum event explicit extern "
     "finally fixed for foreach get goto if implicit in init interface internal is lock namespace new operator out override params "
     "partial private protected public readonly record ref required return sealed set sizeof stackalloc static struct switch this "
     "throw try typeof unchecked unsafe using value var virtual volatile when where while with yield",
     "bool byte char decimal double dynamic float int long nint nuint object sbyte short string uint ulong ushort void true false "
     "null Console DateTime Dictionary Exception Func Action Guid IEnumerable List String Task",
     SLASHES, C_BLOCK, "\"'", '\\', PREPROCESSOR},
    {"java kotlin kt",
     "abstract assert break case catch class const continue default do else enum exports extends final finally for fun goto if "
     "implements import in instanceof interface internal is module native new non-sealed object open override package permits "
     "private protected public record return sealed static strictfp super suspend switch synchronized this throw throws transient "
     "try val var volatile when while yield",
     "boolean byte char double float int long short void true false null Boolean Byte Character Double Exception Float Int Integer "
     "List Long Map Object Set String StringBuilder System Any Unit",
     SLASHES, C_BLOCK, "\"'", '\\', AT_WORDS | TRIPLE},
    {"javascript js jsx mjs cjs node", JS_WORDS, JS_TYPES, SLASHES, C_BLOCK, "\"'`", '\\', REGEX | AT_WORDS},
    {"typescript ts tsx", JS_WORDS "abstract as declare enum implements interface is keyof namespace override private protected public readonly satisfies type",
     JS_TYPES "any bigint boolean never number object string symbol unknown Partial Record Readonly",
     SLASHES, C_BLOCK, "\"'`", '\\', REGEX | AT_WORDS},
    {"json json5 jsonc", "true false null", "", SLASHES, C_BLOCK, "\"'", '\\', STRING_KEYS},
    {"pascal delphi objectpascal pas dpr dfm",
     "absolute abstract and array as asm assembler at automated begin case cdecl class const constructor contains default deprecated "
     "destructor dispid dispinterface div do downto dynamic else end except export exports external far file final finalization "
     "finally for forward function goto helper if implementation implements in index inherited initialization inline interface is "
     "label library message mod name near nil nodefault not object of on operator or out overload override package packed pascal "
     "platform private procedure program property protected public published raise read readonly record register reintroduce repeat "
     "requires resident resourcestring safecall sealed set shl shr static stdcall stored strict string then threadvar to try type "
     "unit until uses var virtual while with write writeonly xor",
     "AnsiChar AnsiString Boolean Byte ByteBool Cardinal Char Comp Currency Double Exception Extended Int64 Integer LongBool LongInt "
     "LongWord NativeInt NativeUInt OleVariant PAnsiChar PChar Pointer PWideChar Real Result Self ShortInt ShortString Single "
     "SmallInt String TButton TClass TComponent TDateTime TForm TList TMemo TNotifyEvent TObject TStream TStringList TStrings "
     "UInt64 UnicodeString Variant WideChar WideString Word WordBool True False",
     SLASHES, {{"{", "}"}, {"(*", "*)"}}, "'", 0, NO_CASE | DOUBLED | PASCAL_CODE},
    {"python py python3",
     "and as assert async await break case class continue def del elif else except finally for from global if import in is lambda "
     "match nonlocal not or pass raise return try while with yield",
     "True False None self cls bool bytes dict float int list object set str tuple type abs all any enumerate filter format input "
     "isinstance len map max min open print range repr reversed round sorted sum super zip Exception ValueError TypeError KeyError",
     {"#", NULL}, {{0}}, "\"'", '\\', TRIPLE | AT_WORDS},
    {"gdscript gd godot",
     "and as assert await break breakpoint class class_name const continue elif else enum export extends for func if in is match "
     "not onready or pass return self setget signal static super tool var while yield",
     "true false null void bool int float String Array Dictionary Color Node Node2D Node3D Control Object Resource Vector2 Vector3 "
     "Rect2 Transform2D Transform3D PackedScene print preload load range",
     {"#", NULL}, {{0}}, "\"'", '\\', TRIPLE | AT_WORDS | DOLLAR_VARS},
    {"php",
     "abstract and array as break callable case catch class clone const continue declare default do echo else elseif empty enddeclare "
     "endfor endforeach endif endswitch endwhile enum extends final finally fn for foreach function global goto if implements include "
     "include_once instanceof insteadof interface isset list match namespace new or print private protected public readonly require "
     "require_once return static switch throw trait try unset use var while xor yield",
     "bool float int iterable mixed never null object parent self string true false void Closure DateTime Exception PDO",
     {"//", "#"}, C_BLOCK, "\"'`", '\\', DOLLAR_VARS | MULTILINE | PHP_TAGS | NO_CASE},
    {"go golang",
     "break case chan const continue default defer else fallthrough for func go goto if import interface map package range return "
     "select struct switch type var",
     "any bool byte comparable complex64 complex128 error float32 float64 int int8 int16 int32 int64 rune string uint uint8 uint16 "
     "uint32 uint64 uintptr true false nil iota append cap close copy delete len make new panic print println recover",
     SLASHES, C_BLOCK, "\"'`", '\\', 0},
    {"rust rs",
     "as async await break const continue crate dyn else enum extern fn for if impl in let loop match mod move mut pub ref return "
     "self static struct super trait type unsafe use where while",
     "Self bool char f32 f64 i8 i16 i32 i64 i128 isize str u8 u16 u32 u64 u128 usize true false Box Err None Ok Option Rc Arc "
     "Result Some String Vec HashMap",
     SLASHES, C_BLOCK, "\"'", '\\', LIFETIMES | MULTILINE},
    {"lua luau",
     "and break do else elseif end for function goto if in local not or repeat return then until while",
     "true false nil self _G assert error ipairs math next os pairs pcall print require select setmetatable string table tonumber "
     "tostring type",
     {"--", NULL}, {{"--[[", "]]"}}, "\"'", '\\', 0},
    {"sql mysql pgsql postgres postgresql sqlite tsql plsql",
     "add all alter and any as asc auto_increment begin between by cascade case check column commit constraint create cross database "
     "declare default delete desc distinct drop each else end exec execute exists explain foreign from full function grant group "
     "having if in index inner insert intersect into is join key left like limit merge not null offset on or order outer over "
     "partition primary procedure references replace return returning returns right rollback row rows schema select set table then "
     "to top transaction trigger truncate union unique update use using values view when where while with",
     "bigint binary bit blob boolean char date datetime decimal double float int integer json money nchar numeric nvarchar real "
     "serial smallint text time timestamp tinyint uuid varbinary varchar avg cast coalesce concat convert count length lower max min "
     "now round row_number substring sum trim upper true false",
     {"--", "#"}, C_BLOCK, "'\"`", 0, NO_CASE | DOUBLED | MULTILINE},
    {"bash sh shell zsh console",
     "case do done elif else esac fi for function if in select then until while break continue exit export local readonly return set "
     "shift source trap unset",
     "alias awk cat cd chmod chown cp curl cut date echo eval exec false find git grep head kill ls mkdir mv printf ps pwd read rm "
     "sed sleep sort sudo tail tar test touch true uniq wc xargs",
     {"#", NULL}, {{0}}, "\"'", '\\', DOLLAR_VARS | RAW_SINGLE | MULTILINE | COMMENT_AFTER_SPACE | DASH_WORDS | DASH_OPTIONS},
    {"powershell ps1 pwsh posh",
     "begin break catch class continue data do dynamicparam else elseif end enum exit filter finally for foreach function if in param "
     "process return switch throw trap try until using while",
     "bool byte char datetime decimal double hashtable int long object pscustomobject regex single string switch void xml",
     {"#", NULL}, {{"<#", "#>"}}, "\"'", '`', NO_CASE | DOUBLED | DOLLAR_VARS | RAW_SINGLE | MULTILINE | COMMENT_AFTER_SPACE | DASH_WORDS | DASH_OPTIONS},
    {"bat batch cmd dos",
     "call do else endlocal exit exist for goto if in not pause popd pushd setlocal shift start",
     "assoc cd chdir cls copy del dir echo erase errorlevel find findstr md mkdir move path prompt rd ren rename rmdir set sort "
     "title type ver xcopy robocopy off on defined",
     {"rem ", "::"}, {{0}}, "\"", 0, NO_CASE | PERCENT_VARS | COMMENT_AT_LINE_START},
    {"css scss less", "important", "", {"//", NULL}, C_BLOCK, "\"'", '\\',
     AT_WORDS | DASH_WORDS | KEY_COLON | DOLLAR_VARS | COMMENT_AFTER_SPACE},
    {"yaml yml", "true false null yes no on off", "", {"#", NULL}, {{0}}, "\"'", '\\',
     DASH_WORDS | KEY_COLON_SPACE | COMMENT_AFTER_SPACE},
    {"ini toml cfg conf properties env editorconfig gitconfig", "true false", "", {";", "#"}, {{0}}, "\"", '\\',
     DASH_WORDS | KEY_EQUALS | SECTIONS | COMMENT_AFTER_SPACE},
    {"xml html htm xhtml svg xaml vue", .flags = MARKUP},
    {"diff patch", .flags = DIFF},
};

static Map language_by_name;                    /* -> index in languages[] */
static Map words[COUNT_OF(languages)];          /* keyword or type -> class */
enum { WORD_KEYWORD, WORD_TYPE };

static int is_alpha(char c) { return (uint8_t)((c | 32) - 'a') < 26 || c == '_' || (uint8_t)c >= 0x80; }
static int is_digit(char c) { return (uint8_t)(c - '0') < 10; }
static int is_word(char c) { return is_alpha(c) || is_digit(c); }
static int is_blank(char c) { return c == ' ' || c == '\t'; }

static void add_words(Map *map, const char *list, uint32_t value, int lower)
{
    for (const char *s = list; s && *s;) {
        size_t n = strcspn(s, " ");
        char *word = xstrndup(s, n);
        if (lower) _strlwr(word);
        if (!n || !map_add(map, word, value)) free(word);
        s += n;
        s += strspn(s, " ");
    }
}

void highlight_init(void)
{
    for (uint32_t i = 0; i < COUNT_OF(languages); i++) {
        int lower = (languages[i].flags & NO_CASE) != 0;
        add_words(&language_by_name, languages[i].names, i, 1);
        add_words(&words[i], languages[i].keywords, WORD_KEYWORD, lower);
        add_words(&words[i], languages[i].types, WORD_TYPE, lower);
    }
}

/* ---- output ---- */

typedef struct {
    Buf *out;
    const char *plain;                          /* start of the text not written yet */
} Writer;

static void flush_plain(Writer *w, const char *to)
{
    buf_html(w->out, w->plain, (size_t)(to - w->plain));
    w->plain = to;
}

/* Writes the text from `from` to `to` in a class, after the plain text before it. */
static void put_span(Writer *w, const char *cls, const char *from, const char *to)
{
    flush_plain(w, from);
    buf_printf(w->out, "<span class=\"%s\">", cls);
    w->plain = from;
    flush_plain(w, to);
    buf_str(w->out, "</span>");
}

/* ---- scanning ---- */

static int starts_with(const char *s, const char *end, const char *want, int no_case)
{
    size_t n = strlen(want);
    return (size_t)(end - s) >= n && !(no_case ? _strnicmp(s, want, n) : strncmp(s, want, n));
}

/* The position after the next `want`, or the end. */
static const char *skip_past(const char *s, const char *end, const char *want)
{
    for (; s < end; s++)
        if (starts_with(s, end, want, 0)) return s + strlen(want);
    return end;
}

static const char *line_end(const char *s, const char *end)
{
    const char *p = memchr(s, '\n', (size_t)(end - s));
    return p ? p : end;
}

static const char *skip_blanks(const char *s, const char *end)
{
    while (s < end && is_blank(*s)) s++;
    return s;
}

static const char *string_end(const Language *l, const char *s, const char *end)
{
    char quote = *s;
    if ((l->flags & TRIPLE) && end - s >= 3 && s[1] == quote && s[2] == quote) {
        char closing[4] = {quote, quote, quote, 0};
        return skip_past(s + 3, end, closing);
    }
    char escape = quote == '\'' && (l->flags & RAW_SINGLE) ? 0 : l->escape;
    int lines = quote == '`' || (l->flags & MULTILINE);
    for (const char *p = s + 1; p < end; p++) {
        if (escape && *p == escape) p++;
        else if (*p == quote) {
            if (!(l->flags & DOUBLED) || p + 1 >= end || p[1] != quote) return p + 1;
            p++;
        } else if (*p == '\n' && !lines) return p;
    }
    return end;
}

/* End of a regular expression that starts at s, or NULL if the slash is a division. */
static const char *regex_end(const char *s, const char *end)
{
    int in_class = 0;
    for (const char *p = s + 1; p < end && *p != '\n'; p++) {
        if (*p == '\\') p++;
        else if (*p == '[') in_class = 1;
        else if (*p == ']') in_class = 0;
        else if (*p == '/' && !in_class) {
            for (p++; p < end && is_alpha(*p); p++) {}
            return p;
        }
    }
    return NULL;
}

static const char *number_end(const char *s, const char *end)
{
    int hex = end - s > 1 && s[0] == '0' && (s[1] | 32) == 'x';
    for (s++; s < end; s++) {
        if (is_word(*s)) continue;
        if (*s == '.' && !(s + 1 < end && s[1] == '.')) continue;
        if (*s == '\'' && s + 1 < end && is_digit(s[1])) continue;      /* digit separator of C++ */
        if ((*s == '+' || *s == '-') && !hex && (s[-1] | 32) == 'e') continue;
        break;
    }
    return s[-1] == '.' ? s - 1 : s;
}

static const char *word_end(const Language *l, const char *s, const char *end)
{
    while (s < end && (is_word(*s) || (*s == '-' && (l->flags & DASH_WORDS) && s + 1 < end && is_alpha(s[1])))) s++;
    return s;
}

/* End of a $variable or %variable% that starts at s, or s if there is none. */
static const char *variable_end(const Language *l, const char *s, const char *end)
{
    const char *p = s + 1;
    if (p >= end) return s;
    if (*s == '$') {
        if (*p == '{') return skip_past(p, line_end(p, end), "}");
        if (is_word(*p)) {
            while (p < end && (is_word(*p) || (*p == ':' && p + 1 < end && is_alpha(p[1]) && p[-1] != ':'))) p++;
            return p;
        }
        return strchr("@*#?!-", *p) && !(l->flags & (KEY_COLON | PHP_TAGS)) ? p + 1 : s;
    }
    if (*p == '%') return p + 1 < end && is_alpha(p[1]) ? p + 2 : s;
    if (is_digit(*p) || *p == '*' || *p == '~') return p + 1;
    while (p < end && (is_word(*p) || *p == ':' || *p == '~' || *p == '-' || *p == ',' || *p == '=')) p++;
    return p < end && *p == '%' && p > s + 1 ? p + 1 : s;
}

static const char *word_class(const Language *l, const Map *map, const char *s, const char *e, const char *end, char prev, int depth)
{
    const char *next = skip_blanks(e, end);
    char after = next < end ? *next : '\n', follow = next + 1 < end ? next[1] : '\n';
    if ((l->flags & KEY_COLON) && depth && after == ':') return HL_TYPE;
    if ((l->flags & KEY_COLON_SPACE) && after == ':' && strchr(" \t\r\n", follow)) return HL_TYPE;
    if ((l->flags & KEY_EQUALS) && after == '=') return HL_TYPE;
    if (prev != '.') {
        char lower[64];
        size_t n = (size_t)(e - s);
        if (n < sizeof(lower)) {
            memcpy(lower, s, n);
            lower[n] = 0;
            uint32_t found = map_get(map, (l->flags & NO_CASE) ? _strlwr(lower) : lower, n);
            if (found != MAP_NONE) return found == WORD_KEYWORD ? HL_KEYWORD : HL_TYPE;
        }
    }
    if (e < end && *e == '(') return HL_FUNCTION;
    if ((l->flags & DASH_OPTIONS) && (l->flags & NO_CASE) && memchr(s, '-', (size_t)(e - s))) return HL_FUNCTION; /* Verb-Noun */
    return NULL;
}

static void scan_code(Writer *w, const Language *l, const Map *map, const char *s, const char *end)
{
    const char *begin = s;
    uint32_t f = l->flags;
    int line_start = 1, depth = 0;
    char prev = 0;                              /* last character that is not white space */
    while (s < end) {
        char c = *s;
        if (c == '\n') line_start = 1;
        if (c == '\n' || c == '\r' || is_blank(c)) {
            s++;
            continue;
        }
        const char *e = NULL, *cls = NULL;
        int first = line_start, after_space = s == begin || strchr(" \t\r\n", s[-1]) != NULL;
        line_start = 0;

        if ((f & PASCAL_CODE) && (starts_with(s, end, "{$", 0) || starts_with(s, end, "(*$", 0))) {
            e = skip_past(s, end, c == '{' ? "}" : "*)");
            cls = HL_META;
        }
        for (int i = 0; !e && i < 2 && l->block[i][0]; i++)
            if (starts_with(s, end, l->block[i][0], 0)) {
                e = skip_past(s + strlen(l->block[i][0]), end, l->block[i][1]);
                cls = HL_COMMENT;
            }
        if (!e && (first || !(f & COMMENT_AT_LINE_START)) && (after_space || !(f & COMMENT_AFTER_SPACE)))
            for (int i = 0; !e && i < 2 && l->line[i]; i++)
                if (starts_with(s, end, l->line[i], f & NO_CASE)) {
                    e = line_end(s, end);
                    cls = HL_COMMENT;
                }
        if (!e && first && c == '#' && (f & PREPROCESSOR)) {
            const char *name = skip_blanks(s + 1, end);
            e = word_end(l, name, end);
            put_span(w, HL_META, s, e);
            s = skip_blanks(e, end);
            if (s < end && *s == '<' && starts_with(name, end, "include", 0)) {
                e = skip_past(s, line_end(s, end), ">");
                put_span(w, HL_STRING, s, e);
                s = e;
            }
            continue;
        }
        if (!e && first && c == '[' && (f & SECTIONS)) {
            e = line_end(s, end);
            cls = HL_META;
        }
        if (!e && (f & PHP_TAGS) && (starts_with(s, end, "<?", 0) || starts_with(s, end, "?>", 0))) {
            e = c == '<' ? word_end(l, s + 2, end) : s + 2;
            cls = HL_META;
        }
        if (!e && l->quotes && strchr(l->quotes, c) &&
            !(c == '\'' && (f & LIFETIMES) && !(end - s > 2 && (s[1] == '\\' || s[2] == '\'')))) {
            e = string_end(l, s, end);
            cls = HL_STRING;
            if (f & STRING_KEYS) {
                const char *next = skip_blanks(e, end);
                if (next < end && *next == ':') cls = HL_TYPE;
            }
        }
        if (!e && (f & REGEX) && c == '/' && (!prev || strchr("(,=:[!&|?{};+", prev)) && (e = regex_end(s, end)) != NULL)
            cls = HL_STRING;
        if (!e && ((c == '$' && (f & DOLLAR_VARS)) || (c == '%' && (f & PERCENT_VARS))) &&
            (e = variable_end(l, s, end)) != NULL) {
            if (e == s) e = NULL;
            cls = HL_META;
        }
        if (!e && (f & PASCAL_CODE) && (c == '$' || c == '#') && s + 1 < end && (is_word(s[1]) || s[1] == '$')) {
            for (e = s + 2; e < end && is_word(*e); e++) {}
            cls = c == '$' ? HL_NUMBER : HL_STRING;
        }
        if (!e && c == '#' && (f & KEY_COLON) && s + 1 < end && is_word(s[1])) {
            e = word_end(l, s + 1, end);
            cls = depth ? HL_NUMBER : HL_KEYWORD;                       /* colour or selector */
        }
        if (!e && c == '@' && (f & AT_WORDS) && s + 1 < end && is_alpha(s[1])) {
            e = word_end(l, s + 1, end);
            cls = HL_META;
        }
        if (!e && c == '-' && (f & DASH_OPTIONS) && after_space && s + 1 < end && (is_alpha(s[1]) || s[1] == '-')) {
            for (e = s + 1; e < end && (is_word(*e) || *e == '-'); e++) {}
            cls = HL_TYPE;
        }
        if (!e && (is_digit(c) || (c == '.' && s + 1 < end && is_digit(s[1])))) {
            e = number_end(s, end);
            cls = HL_NUMBER;
        }
        if (!e && is_alpha(c)) {
            e = word_end(l, s, end);
            cls = word_class(l, map, s, e, end, prev, depth);
        }
        if (!e) {
            depth += c == '{' ? 1 : c == '}' && depth ? -1 : 0;
            e = s + 1;
        }
        if (cls) put_span(w, cls, s, e);
        prev = e[-1];
        s = e;
    }
}

static void scan_markup(Writer *w, const char *s, const char *end)
{
    while (s < end) {
        const char *e;
        if (starts_with(s, end, "<!--", 0)) {
            e = skip_past(s, end, "-->");
            put_span(w, HL_COMMENT, s, e);
        } else if (*s == '<' && s + 1 < end && (s[1] == '!' || s[1] == '?')) {
            e = skip_past(s, end, ">");
            put_span(w, HL_META, s, e);
        } else if (*s == '&') {
            for (e = s + 1; e < end && (is_word(*e) || *e == '#'); e++) {}
            if (e < end && *e == ';' && e > s + 1) put_span(w, HL_NUMBER, s, ++e);
        } else if (*s == '<' && s + 1 < end && (is_alpha(s[1]) || s[1] == '/')) {
            const char *name = s + 1 + (s[1] == '/');
#define IN_NAME(c) (is_word(c) || strchr("-:.@#*[]()", c))
            for (e = name; e < end && IN_NAME(*e); e++) {}
            put_span(w, HL_KEYWORD, name, e);
            while (e < end && *e != '>') {
                const char *from = e;
                if (*e == '"' || *e == '\'') {
                    char quote[2] = {*e, 0};
                    e = skip_past(e + 1, end, quote);
                    put_span(w, HL_STRING, from, e);
                } else if (*e && IN_NAME(*e)) {
                    while (e < end && *e && IN_NAME(*e)) e++;
                    put_span(w, HL_TYPE, from, e);
                } else {
                    e++;
                }
            }
#undef IN_NAME
        } else {
            e = s + 1;
        }
        s = e;
    }
}

static void scan_diff(Writer *w, const char *s, const char *end)
{
    while (s < end) {
        const char *e = line_end(s, end);
        const char *cls = starts_with(s, end, "+++", 0) || starts_with(s, end, "---", 0) || starts_with(s, end, "@@", 0) ||
                          starts_with(s, end, "diff ", 0) || starts_with(s, end, "index ", 0) ? HL_META :
                          *s == '+' ? HL_INSERTED : *s == '-' ? HL_DELETED : NULL;
        if (cls) put_span(w, cls, s, e);
        s = e < end ? e + 1 : end;
    }
}

int highlight(Buf *out, const char *language, size_t language_len, const char *code, size_t n)
{
    char name[32];
    if (!language_len || language_len >= sizeof(name)) return 0;
    memcpy(name, language, language_len);
    name[language_len] = 0;
    uint32_t i = map_get(&language_by_name, _strlwr(name), language_len);
    if (i == MAP_NONE) return 0;
    const Language *l = &languages[i];
    Writer w = {out, code};
    if (l->flags & MARKUP) scan_markup(&w, code, code + n);
    else if (l->flags & DIFF) scan_diff(&w, code, code + n);
    else scan_code(&w, l, &words[i], code, code + n);
    flush_plain(&w, code + n);
    return 1;
}
