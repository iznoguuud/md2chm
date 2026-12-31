#include "charset.h"

/* ---- language ---- */

enum { S_LATIN, S_CENTRAL, S_TURKISH, S_GREEK, S_CYRILLIC, S_HEBREW, S_ARABIC, S_THAI, S_KANA, S_HANGUL, S_HAN };

static const uint32_t script_language[SCRIPT_COUNT] = {
    0x409, 0x415, 0x41F, 0x408, 0x419, 0x40D, 0x401, 0x41E, 0x411, 0x412, 0x804,
};

void count_scripts(ScriptCount *sc, const char *s, size_t n)
{
    for (const char *end = s + n; s < end;) {
        if ((uint8_t)*s < 0x80) {
            sc->count[S_LATIN] += (uint8_t)((*s | 32) - 'a') < 26;
            s++;
            continue;
        }
        uint32_t c = utf8_next(&s, end);
        int script = -1;
        if (c == 0x11E || c == 0x11F || c == 0x130 || c == 0x131 || c == 0x15E || c == 0x15F) script = S_TURKISH;
        else if (c >= 0xC0 && c < 0x100) script = S_LATIN;
        else if (c >= 0x100 && c < 0x180 && c != 0x152 && c != 0x153 && c != 0x160 && c != 0x161 &&
                 c != 0x178 && c != 0x17D && c != 0x17E) script = S_CENTRAL;  /* those are in 1252 too */
        else if ((c >= 0x370 && c < 0x400) || (c >= 0x1F00 && c < 0x2000)) script = S_GREEK;
        else if (c >= 0x400 && c < 0x530) script = S_CYRILLIC;
        else if (c >= 0x590 && c < 0x600) script = S_HEBREW;
        else if (c >= 0x600 && c < 0x700) script = S_ARABIC;
        else if (c >= 0xE00 && c < 0xE80) script = S_THAI;
        else if (c >= 0x3040 && c < 0x3100) script = S_KANA;
        else if (c >= 0xAC00 && c < 0xD7A4) script = S_HANGUL;
        else if (c >= 0x4E00 && c < 0xA000) script = S_HAN;
        if (script >= 0) sc->count[script]++;
    }
}

uint32_t detect_language(const ScriptCount *sc)
{
    int best = S_GREEK;
    uint64_t latin = (uint64_t)sc->count[S_LATIN] + sc->count[S_CENTRAL] + sc->count[S_TURKISH];
    for (int i = S_GREEK; i < SCRIPT_COUNT; i++)
        if (sc->count[i] > sc->count[best]) best = i;
    /* a few foreign letters (symbols, names) do not make the language of the text */
    if (sc->count[best] && (uint64_t)sc->count[best] * 20 >= latin) {
        if (best == S_HAN && (uint64_t)sc->count[S_KANA] * 10 >= sc->count[S_HAN]) best = S_KANA;
        return script_language[best];
    }
    best = sc->count[S_TURKISH] > sc->count[S_CENTRAL] ? S_TURKISH : S_CENTRAL;
    return script_language[(uint64_t)sc->count[best] * 500 > latin ? best : S_LATIN];
}

uint32_t parse_language(const char *name)
{
    char *end;
    unsigned long v = strtoul(name, &end, 0);
    if (end != name && !*end) return v && v < 0x100000 && IsValidLocale(v, LCID_INSTALLED) ? v : 0;
    wchar_t *w = to_wide(name, strlen(name), NULL);
    LCID lcid = LocaleNameToLCID(w, LOCALE_ALLOW_NEUTRAL_NAMES);
    free(w);
    return lcid == LOCALE_CUSTOM_UNSPECIFIED ? 0 : lcid;
}

/* ---- word characters ---- */

static int wide_char_type(DWORD kind, wchar_t w)
{
    WORD t = 0;
    GetStringTypeW(kind, &w, 1, &t);
    return t;
}

/* The character a letter is indexed as: lower case, and without accents outside Cyrillic, whose
 * composed letters are letters of their own. */
static uint32_t fold_letter(uint32_t c)
{
    static const struct { uint16_t from, to; } special[] = {
        {0x3C2, 0x3C3},                         /* final sigma */
        {0x451, 0x435},                         /* io -> ie */
        {0xF8, 'o'}, {0xF0, 'd'}, {0x142, 'l'}, {0x111, 'd'}, {0x131, 'i'},
    };
    if (c < 0x400 || c >= 0x530) {
        wchar_t in = (wchar_t)c, out[8];
        if (FoldStringW(MAP_COMPOSITE, &in, 1, out, COUNT_OF(out)) > 1) c = out[0];
    }
    c = lower_cp(c);
    for (size_t i = 0; i < COUNT_OF(special); i++)
        if (special[i].from == c) return special[i].to;
    return c;
}

static int is_letter(uint32_t c)
{
    if (c == 0xAA || c == 0xB5 || c == 0xBA) return 0;  /* ordinal and micro signs */
    int t = wide_char_type(CT_CTYPE1, (wchar_t)c);
    return (t & C1_ALPHA) && ((t & (C1_UPPER | C1_LOWER)) || c >= 0x5D0);
}

static WordChar classify(const Charset *cs, uint32_t c, uint8_t self)
{
    static const struct { uint16_t from; char to[3]; } ligatures[] = {
        {0xC6, "ae"}, {0xE6, "ae"}, {0xDF, "ss"}, {0x152, "oe"}, {0x153, "oe"},
    };
    WordChar w = {CLS_BREAK, self, 0};
    if (c >= '0' && c <= '9') w.cls = CLS_DIGIT;
    else if (c == '_') w.cls = CLS_LOWER;
    else if (c == '\'' || c == 0x2019) w.cls = CLS_APOSTROPHE;
    else if (c == '.') w.cls = CLS_PERIOD;
    else if (c == ',') w.cls = CLS_COMMA;
    else if (c == '*' || c == '?') w.cls = CLS_WILDCARD;
    if (w.cls != CLS_BREAK || c < 'A') return w;
    for (size_t i = 0; i < COUNT_OF(ligatures); i++)
        if (ligatures[i].from == c) {
            w.cls = CLS_LIGATURE;
            w.fold = (uint8_t)ligatures[i].to[0];
            w.fold2 = (uint8_t)ligatures[i].to[1];
            return w;
        }
    if (is_letter(c)) {
        uint32_t folded = fold_letter(c);
        uint8_t b = folded < 0x80 ? (uint8_t)folded : cs->byte_of[folded & 0xFFFF];
        w.cls = lower_cp(c) == c ? CLS_LOWER : CLS_UPPER;
        w.fold = b ? b : self;
    }
    return w;
}

void charset_init(Charset *cs, uint32_t lcid)
{
    wchar_t wide[256] = {0};
    CPINFO info;
    memset(cs, 0, sizeof(*cs));
    cs->lcid = lcid;
    GetLocaleInfoW(lcid, LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER, (LPWSTR)&cs->codepage,
                   sizeof(cs->codepage) / sizeof(wchar_t));
    if (!cs->codepage || !GetCPInfo(cs->codepage, &info)) {
        warn("language 0x%x has no Windows code page; its titles are written in code page 1252", lcid);
        cs->codepage = 1252;
        GetCPInfo(cs->codepage, &info);
    }
    cs->double_byte = info.MaxCharSize > 1;

    int known = cs->double_byte ? 128 : 256;
    for (int b = 1; b < known; b++) {
        char ch = (char)b;
        if (MultiByteToWideChar(cs->codepage, MB_ERR_INVALID_CHARS, &ch, 1, &wide[b], 1) != 1) wide[b] = 0;
        if (wide[b]) cs->byte_of[wide[b]] = (uint8_t)b;
    }
    for (int b = 0; b < 256; b++) cs->chars[b] = classify(cs, wide[b], (uint8_t)b);

    /* letters the code page lacks are indexed as the letter they fold to, if it has that one */
    static const uint16_t ranges[][2] = {{0xC0, 0x250}, {0x370, 0x530}, {0x1E00, 0x2000}};
    for (size_t r = 0; r < COUNT_OF(ranges); r++)
        for (uint32_t c = ranges[r][0]; c < ranges[r][1]; c++)
            if (!cs->byte_of[c] && is_letter(c)) {
                uint32_t folded = fold_letter(c);
                if (folded != c) cs->byte_of[c] = cs->byte_of[folded & 0xFFFF];
            }
    if (!cs->byte_of[0x2019]) cs->byte_of[0x2019] = '\'';
}

void charset_put(const Charset *cs, Buf *out, const char *s, size_t n)
{
    size_t wn;
    wchar_t *w = to_wide(s, n, &wn);
    int len = wn ? WideCharToMultiByte(cs->codepage, 0, w, (int)wn, NULL, 0, NULL, NULL) : 0;
    if (len) {
        buf_reserve(out, (size_t)len);
        WideCharToMultiByte(cs->codepage, 0, w, (int)wn, (char *)out->p + out->n, len, NULL, NULL);
        out->n += (size_t)len;
    }
    free(w);
}

/* Rank of a word character in the breaker's sort column: digits, then letters by indexed byte. */
static uint16_t sort_rank(const WordChar *w, int b)
{
    if (w->cls == CLS_DIGIT) return (uint16_t)(0x460 + (b - '0') * 10);
    if (w->cls == CLS_LOWER || w->cls == CLS_UPPER || w->cls == CLS_LIGATURE)
        return (uint16_t)(w->fold >= 'a' ? 0x4CE + (w->fold - 'a') * 20 : b * 5);
    return (uint16_t)b;
}

void charset_write_breaker(const Charset *cs, Buf *out)
{
    /* {4662DAAF-D393-11D0-9A56-00C04FB68BF7}, {4662DAB0-D393-11D0-9A56-00C04FB68B66} */
    static const uint8_t breaker[16] = {0xAF, 0xDA, 0x62, 0x46, 0x93, 0xD3, 0xD0, 0x11,
                                        0x9A, 0x56, 0x00, 0xC0, 0x4F, 0xB6, 0x8B, 0xF7};
    static const uint8_t operators[16] = {0xB0, 0xDA, 0x62, 0x46, 0x93, 0xD3, 0xD0, 0x11,
                                          0x9A, 0x56, 0x00, 0xC0, 0x4F, 0xB6, 0x8B, 0x66};
    Buf lig = {0}, body = {0};
    for (int b = 0; b < 256; b++)
        if (cs->chars[b].cls == CLS_LIGATURE) {
            buf_u8(&lig, (uint8_t)b);
            buf_u8(&lig, cs->chars[b].fold);
            buf_u8(&lig, cs->chars[b].fold2);
        }

    buf_put(&body, breaker, 16);
    buf_u32(&body, 0x04000000);
    buf_u32(&body, 3);                          /* parts present: options and character table */
    buf_u32(&body, cs->codepage);
    buf_u32(&body, cs->lcid);
    buf_fill(&body, 0, 8);
    buf_u32(&body, 0x00145555);
    buf_u32(&body, (uint32_t)(256 * 10 + lig.n));
    buf_u16(&body, 256);
    buf_u16(&body, (uint16_t)(lig.n / 3));
    buf_u32(&body, 3);
    buf_fill(&body, 0, 24);
    for (int b = 0; b < 256; b++) {
        const WordChar *w = &cs->chars[b];
        buf_u16(&body, w->cls);
        buf_u16(&body, sort_rank(w, b));
        buf_u8(&body, w->fold);
        buf_fill(&body, (uint8_t)b, 3);
        buf_u16(&body, 0);
    }
    buf_put(&body, lig.p, lig.n);
    uint32_t first = (uint32_t)body.n;
    buf_put(&body, operators, 16);
    buf_u32(&body, 666);
    buf_u32(&body, cs->codepage);
    buf_u32(&body, cs->lcid);
    buf_u32(&body, 10031);
    buf_u32(&body, 0);

    buf_u32(out, 0x04000000);
    buf_u32(out, 2);
    buf_u32(out, 24);
    buf_u32(out, first);
    buf_u32(out, 24 + first);
    buf_u32(out, (uint32_t)body.n - first);
    buf_put(out, body.p, body.n);
    buf_free(&lig);
    buf_free(&body);
}
