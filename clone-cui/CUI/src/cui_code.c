/* Code block with syntax highlighting, and a JSON viewer. */
#include "cui_internal.h"


/* ------------------------------------------------------------------------ */
/* Tokenizer                                                                */
/* ------------------------------------------------------------------------ */

enum { TK_TEXT, TK_KEYWORD, TK_TYPE, TK_STRING, TK_NUMBER, TK_COMMENT, TK_FUNC, TK_PREPROC, TK_PUNCT, TK_CONST, TK_COUNT };

typedef char cui__tk_count_check[TK_COUNT == CUI__TK_COUNT ? 1 : -1];   /* cui__lang and cui__tok are in cui_internal.h */

static const char *const kw_c[] = { "if", "else", "for", "while", "do", "switch", "case", "default", "break", "continue", "return", "goto",
                                    "typedef", "struct", "union", "enum", "static", "const", "extern", "volatile", "inline", "sizeof",
                                    "class", "public", "private", "protected", "namespace", "template", "typename", "new", "delete",
                                    "using", "virtual", "override", "auto", "constexpr", "nullptr", "this", "operator", "try", "catch", "throw", NULL };
static const char *const ty_c[] = { "void", "char", "short", "int", "long", "float", "double", "bool", "unsigned", "signed", "size_t",
                                    "uint8_t", "uint16_t", "uint32_t", "uint64_t", "int8_t", "int16_t", "int32_t", "int64_t", "FILE", NULL };
static const char *const kw_js[] = { "if", "else", "for", "while", "do", "switch", "case", "default", "break", "continue", "return",
                                     "function", "const", "let", "var", "new", "class", "extends", "import", "export", "from", "async",
                                     "await", "try", "catch", "throw", "typeof", "instanceof", "in", "of", "this", "yield", "interface",
                                     "type", "implements", "public", "private", "readonly", "as", NULL };
static const char *const ty_js[] = { "string", "number", "boolean", "any", "unknown", "never", "void", "Promise", "Array", "Record", NULL };
static const char *const kw_py[] = { "if", "elif", "else", "for", "while", "def", "class", "return", "import", "from", "as", "with",
                                     "try", "except", "finally", "raise", "lambda", "yield", "pass", "break", "continue", "in", "is",
                                     "not", "and", "or", "global", "nonlocal", "async", "await", "del", "assert", NULL };
static const char *const ty_py[] = { "int", "float", "str", "bool", "list", "dict", "tuple", "set", "bytes", "self", NULL };
static const char *const kw_rs[] = { "fn", "let", "mut", "if", "else", "match", "for", "while", "loop", "return", "struct", "enum",
                                     "impl", "trait", "pub", "use", "mod", "crate", "self", "Self", "where", "as", "ref", "move",
                                     "async", "await", "const", "static", "unsafe", "dyn", "in", "break", "continue", NULL };
static const char *const ty_rs[] = { "i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", "f32", "f64", "usize", "isize", "bool",
                                     "char", "str", "String", "Vec", "Option", "Result", "Box", NULL };
static const char *const kw_go[] = { "func", "package", "import", "var", "const", "type", "struct", "interface", "map", "chan", "if",
                                     "else", "for", "range", "switch", "case", "default", "return", "break", "continue", "go", "defer",
                                     "select", "fallthrough", "goto", NULL };
static const char *const ty_go[] = { "int", "int64", "int32", "uint", "uint64", "float64", "float32", "string", "bool", "byte", "rune", "error", NULL };
static const char *const kw_sh[] = { "if", "then", "else", "elif", "fi", "for", "in", "do", "done", "while", "case", "esac", "function",
                                     "return", "export", "local", "echo", "cd", "sudo", "cmake", "make", "git", "apt", "brew", NULL };
static const char *const kw_sql[] = { "select", "from", "where", "and", "or", "not", "in", "is", "as", "on", "join", "inner", "left",
                                      "right", "full", "outer", "cross", "natural", "using", "group", "by", "order", "having", "limit",
                                      "offset", "fetch", "first", "next", "rows", "only", "union", "all", "intersect", "except",
                                      "distinct", "insert", "into", "values", "update", "set", "delete", "create", "table", "view",
                                      "index", "unique", "primary", "key", "foreign", "references", "constraint", "check", "default",
                                      "alter", "add", "drop", "column", "rename", "to", "if", "exists", "cascade", "restrict",
                                      "truncate", "begin", "commit", "rollback", "transaction", "savepoint", "with", "recursive",
                                      "case", "when", "then", "else", "end", "like", "ilike", "between", "asc", "desc", "nulls",
                                      "over", "partition", "window", "filter", "within", "returning", "conflict", "do", "nothing",
                                      "replace", "explain", "analyze", "grant", "revoke", "materialized", "temporary", "temp",
                                      "schema", "database", "trigger", "function", "procedure", "returns", "language", "declare",
                                      "lateral", "cast", "any", "some", "qualify", "pivot", "unpivot", "summarize", "pragma",
                                      "vacuum", "attach", "detach", "copy", "show", "describe", NULL };
static const char *const ty_sql[] = { "integer", "int", "smallint", "bigint", "tinyint", "hugeint", "decimal", "numeric", "real",
                                      "float", "double", "precision", "boolean", "bool", "char", "varchar", "text", "string", "date",
                                      "time", "timestamp", "timestamptz", "interval", "uuid", "json", "jsonb", "blob", "bytea",
                                      "serial", "bigserial", "money", "xml", "array", "map", "struct", NULL };
static const char *const const_sql[] = { "null", "true", "false", NULL };
static const char *const none[] = { NULL };

cui__lang cui__lang_for(const char *lang) {
    cui__lang l = { none, none, NULL, NULL, false, false, false, false };
    if (!lang) return l;
    if (!strcmp(lang, "c") || !strcmp(lang, "cpp") || !strcmp(lang, "c++") || !strcmp(lang, "h")) {
        l.kw = kw_c; l.types = ty_c; l.line_comment = "//"; l.block_comments = true; l.hash_preproc = true;
    } else if (!strcmp(lang, "js") || !strcmp(lang, "ts") || !strcmp(lang, "javascript") || !strcmp(lang, "typescript")) {
        l.kw = kw_js; l.types = ty_js; l.line_comment = "//"; l.block_comments = true; l.backtick = true;
    } else if (!strcmp(lang, "python") || !strcmp(lang, "py")) {
        l.kw = kw_py; l.types = ty_py; l.line_comment = "#";
    } else if (!strcmp(lang, "rust") || !strcmp(lang, "rs")) {
        l.kw = kw_rs; l.types = ty_rs; l.line_comment = "//"; l.block_comments = true;
    } else if (!strcmp(lang, "go")) {
        l.kw = kw_go; l.types = ty_go; l.line_comment = "//"; l.block_comments = true; l.backtick = true;
    } else if (!strcmp(lang, "shell") || !strcmp(lang, "sh") || !strcmp(lang, "bash")) {
        l.kw = kw_sh; l.line_comment = "#"; l.no_caps_types = true;
    } else if (!strcmp(lang, "sql")) {
        l.kw = kw_sql; l.types = ty_sql; l.consts = const_sql; l.line_comment = "--"; l.block_comments = true;
        l.no_caps_types = true; l.fold_case = true;
    } else if (!strcmp(lang, "text") || !strcmp(lang, "plain")) {
        l.plain = true;
    }
    return l;
}

/* fold: the word matches in any case (the lists are lowercase) */
static bool cui__in_list(const char *const *list, const char *s, int n, bool fold) {
    for (int k = 0; list[k]; k++) {
        if ((int)strlen(list[k]) != n) continue;
        int j = 0;
        while (j < n) {
            char c = s[j];
            if (fold && c >= 'A' && c <= 'Z') c = (char)(c + 32);
            if (list[k][j] != c) break;
            j++;
        }
        if (j == n) return true;
    }
    return false;
}
static bool cui__ident_start(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (unsigned char)c >= 0x80; }
static bool cui__ident_char(char c) { return cui__ident_start(c) || (c >= '0' && c <= '9'); }

/* Tokenize one line. *in_block carries an open block comment between lines. */
int cui__tokenize(const cui__lang *L, bool json, const char *s, int n, bool *in_block, cui__tok *out, int cap) {
    int count = 0, i = 0;
#define EMIT(st, ln, k) do { if (count < cap) { out[count].start = (st); out[count].len = (ln); out[count].kind = (uint8_t)(k); count++; } } while (0)
    if (L->plain) { if (n > 0) EMIT(0, n, TK_TEXT); return count; }
    while (i < n) {
        if (*in_block) {
            int st = i;
            while (i < n && !(s[i] == '*' && i + 1 < n && s[i + 1] == '/')) i++;
            if (i < n) { i += 2; *in_block = false; }
            EMIT(st, i - st, TK_COMMENT);
            continue;
        }
        char c = s[i];
        if (c == ' ' || c == '\t') { int st = i; while (i < n && (s[i] == ' ' || s[i] == '\t')) i++; EMIT(st, i - st, TK_TEXT); continue; }
        if (L->line_comment && strncmp(s + i, L->line_comment, strlen(L->line_comment)) == 0) { EMIT(i, n - i, TK_COMMENT); break; }
        if (L->block_comments && c == '/' && i + 1 < n && s[i + 1] == '*') { *in_block = true; continue; }
        if (L->hash_preproc && c == '#') {
            int st = i;
            i++;
            while (i < n && cui__ident_char(s[i])) i++;
            EMIT(st, i - st, TK_PREPROC);
            continue;
        }
        if (c == '"' || c == '\'' || (c == '`' && L->backtick)) {
            int st = i;
            i++;
            while (i < n && s[i] != c) { if (s[i] == '\\' && i + 1 < n) i++; i++; }
            if (i < n) i++;
            /* JSON keys are strings followed by a colon */
            int k = i;
            while (k < n && s[k] == ' ') k++;
            EMIT(st, i - st, json && k < n && s[k] == ':' ? TK_FUNC : TK_STRING);
            continue;
        }
        if ((c >= '0' && c <= '9') || (c == '-' && json && i + 1 < n && s[i + 1] >= '0' && s[i + 1] <= '9')) {
            int st = i;
            i++;
            while (i < n && (cui__ident_char(s[i]) || s[i] == '.')) i++;
            EMIT(st, i - st, TK_NUMBER);
            continue;
        }
        if (cui__ident_start(c)) {
            int st = i;
            while (i < n && cui__ident_char(s[i])) i++;
            int len = i - st;
            int kind = TK_TEXT;
            if (json) kind = TK_CONST;
            else if (cui__in_list(L->kw, s + st, len, L->fold_case)) kind = TK_KEYWORD;
            else if (cui__in_list(L->types, s + st, len, L->fold_case)) kind = TK_TYPE;
            else if (L->consts && cui__in_list(L->consts, s + st, len, L->fold_case)) kind = TK_CONST;
            else if ((len == 4 && (!strncmp(s + st, "true", 4) || !strncmp(s + st, "NULL", 4) || !strncmp(s + st, "None", 4) || !strncmp(s + st, "null", 4))) ||
                     (len == 5 && (!strncmp(s + st, "false", 5) || !strncmp(s + st, "False", 5))) || (len == 4 && !strncmp(s + st, "True", 4)))
                kind = TK_CONST;
            else {
                int k = i;
                while (k < n && s[k] == ' ') k++;
                if (k < n && s[k] == '(') kind = TK_FUNC;
                else if (!L->no_caps_types && s[st] >= 'A' && s[st] <= 'Z' && len > 1) kind = TK_TYPE;
            }
            EMIT(st, len, kind);
            continue;
        }
        EMIT(i, 1, TK_PUNCT);
        i++;
    }
#undef EMIT
    return count;
}

void cui__syntax_colors(cui_ctx *ui, cui_color *c) {
    bool dark = ui->mode == CUI_THEME_DARK;
    c[TK_TEXT] = CUI_C(ui, FOREGROUND);
    c[TK_KEYWORD] = dark ? cui_oklch(0.76f, 0.14f, 305, 1) : cui_oklch(0.52f, 0.20f, 305, 1);
    c[TK_TYPE] = dark ? cui_oklch(0.80f, 0.11f, 195, 1) : cui_oklch(0.52f, 0.11f, 200, 1);
    c[TK_STRING] = dark ? cui_oklch(0.80f, 0.13f, 145, 1) : cui_oklch(0.52f, 0.14f, 150, 1);
    c[TK_NUMBER] = dark ? cui_oklch(0.80f, 0.13f, 60, 1) : cui_oklch(0.58f, 0.16f, 50, 1);
    c[TK_COMMENT] = CUI_C(ui, TEXT_MUTED);
    c[TK_FUNC] = dark ? cui_oklch(0.78f, 0.12f, 250, 1) : cui_oklch(0.50f, 0.17f, 255, 1);
    c[TK_PREPROC] = dark ? cui_oklch(0.76f, 0.12f, 350, 1) : cui_oklch(0.52f, 0.18f, 355, 1);
    c[TK_PUNCT] = CUI_C(ui, TEXT_SECONDARY);
    c[TK_CONST] = dark ? cui_oklch(0.80f, 0.13f, 60, 1) : cui_oklch(0.58f, 0.16f, 50, 1);
}

/* the highlighter by language name, for other components (the diff viewer) */
int cui__tokenize_lang(const char *lang, const char *s, int n, bool *in_block, cui__tok *out, int cap) {
    bool json = lang && !strcmp(lang, "json");
    cui__lang L = cui__lang_for(json ? NULL : lang);
    return cui__tokenize(&L, json, s, n, in_block, out, cap < 256 ? cap : 256);
}

float cui__draw_code_line(cui_ctx *ui, const char *lang, const char *s, int n, bool *in_block, float x, float y, float size, const cui_color *colors, float max_x) {
    if (!lang) {
        cui__draw_text_line(ui, CUI_FONT_MONO, size, x, y, colors[TK_TEXT], s, n, true);
        return x + cui__text_width(ui, CUI_FONT_MONO, size, s, n, true);
    }
    cui__tok tk[256];
    int nt = cui__tokenize_lang(lang, s, n, in_block, tk, 256), pos = 0;
    for (int t = 0; t < nt && x <= max_x; t++) {
        if (tk[t].start > pos) x += cui__text_width(ui, CUI_FONT_MONO, size, s + pos, tk[t].start - pos, true);
        cui__draw_text_line(ui, CUI_FONT_MONO, size, x, y, colors[tk[t].kind], s + tk[t].start, tk[t].len, true);
        x += cui__text_width(ui, CUI_FONT_MONO, size, s + tk[t].start, tk[t].len, true);
        pos = tk[t].start + tk[t].len;
    }
    return x;
}

/* ------------------------------------------------------------------------ */
/* Code block                                                               */
/* ------------------------------------------------------------------------ */

typedef struct {
    const char *code;
    int len;
    cui__lang lang;
    bool json;
    bool line_numbers;
    int hl_from, hl_to;
    float size, lh, gutter, pad;
    cui_color colors[TK_COUNT], gutter_c, hl_c;
} cui__code_paint;

static void cui__paint_code(cui_ctx *ui, cui_node *n, void *data) {
    cui__code_paint *p = data;
    cui_rect r = n->rect;
    float fh = cui__font_line_height(ui, CUI_FONT_MONO, p->size);
    float x0 = r.x + p->pad + p->gutter, y = r.y + p->pad;
    bool block = false;
    int line = 1, i = 0;
    cui__tok toks[256];
    while (i <= p->len) {
        if (i == p->len && p->len > 0 && p->code[p->len - 1] == '\n') break;   /* no phantom line after a final newline */
        int e = i;
        while (e < p->len && p->code[e] != '\n') e++;
        if (line >= p->hl_from && line <= p->hl_to && p->hl_from > 0)
            cui_draw_rect(ui, (cui_rect){ r.x, y - 1, r.w, p->lh }, CUI_CORNERS(0), p->hl_c);
        float ty = y + (p->lh - fh) * 0.5f - 1;
        if (p->line_numbers) {
            const char *ln = cui__frame_printf(ui, "%d", line);
            float w = cui__text_width(ui, CUI_FONT_MONO, p->size, ln, -1, true);
            cui__draw_text_line(ui, CUI_FONT_MONO, p->size, r.x + p->pad + p->gutter - 16 - w, ty, p->gutter_c, ln, -1, true);
        }
        int nt = cui__tokenize(&p->lang, p->json, p->code + i, e - i, &block, toks, 256);
        float x = x0;
        for (int k = 0; k < nt; k++) {
            const char *s = p->code + i + toks[k].start;
            int len = toks[k].len;
            /* tabs become four spaces */
            if (len > 0 && s[0] == '\t') { x += cui__text_width(ui, CUI_FONT_MONO, p->size, "    ", 4, true) * (float)len; continue; }
            if (toks[k].kind != TK_TEXT || s[0] != ' ')
                cui__draw_text_line(ui, CUI_FONT_MONO, p->size, x, ty, p->colors[toks[k].kind], s, len, true);
            x += cui__text_width(ui, CUI_FONT_MONO, p->size, s, len, true);
        }
        y += p->lh;
        line++;
        if (e >= p->len) break;
        i = e + 1;
    }
}

static void cui__code_block_ex_body(cui_ctx *ui, const char *id_str, const char *code, const cui_code_opts *o);

/* left to right in any interface: see cui__keep_ltr */
void cui_code_block_ex(cui_ctx *ui, const char *id_str, const char *code, const cui_code_opts *o) {
    int first = ui->node_count;
    cui__code_block_ex_body(ui, id_str, code, o);
    cui__keep_ltr(ui, first);
}

static void cui__code_block_ex_body(cui_ctx *ui, const char *id_str, const char *code, const cui_code_opts *o) {
    cui_code_opts d;
    memset(&d, 0, sizeof d);
    if (!o) o = &d;
    if (!code) code = "";
    cui_id id = cui_make_id(ui, id_str);
    float size = cui__fs(ui, o->size > 0 ? o->size : 13);
    float lh = size * 1.6f;
    int len = (int)strlen(code);
    int lines = 1;
    float maxw = 0;
    {
        int i = 0;
        while (i <= len) {
            int e = i;
            while (e < len && code[e] != '\n') e++;
            int tabs = 0;
            for (int k = i; k < e; k++) if (code[k] == '\t') tabs++;
            float w = cui__text_width(ui, CUI_FONT_MONO, size, code + i, e - i, true) + tabs * cui__text_width(ui, CUI_FONT_MONO, size, "   ", 3, true);
            if (w > maxw) maxw = w;
            if (e >= len) break;
            i = e + 1;
            lines++;
        }
        if (len > 0 && code[len - 1] == '\n') lines--;
    }
    float pad = 16;
    float gutter = o->line_numbers ? 16 + cui__text_width(ui, CUI_FONT_MONO, size, "000", lines >= 100 ? 3 : 2, true) + 4 : 0;
    float content_h = lines * lh + pad * 2;
    int outer = cui__node_new(ui, id);
    cui_node *on = &ui->nodes[outer];
    on->w = CUI_FILL;
    on->radius = CUI_CORNERS(ui->theme.radius_control);
    on->bg = ui->mode == CUI_THEME_DARK ? cui_mix(CUI_C(ui, SURFACE), CUI_C(ui, BACKGROUND), 0.4f) : CUI_C(ui, SURFACE_MUTED);
    on->border = 1; on->border_color = CUI_C(ui, BORDER);
    on->flags |= CUI_NF_CLIP;   /* the outline is drawn over the title bar */
    cui__open(ui, outer);
    if ((o->title || o->lang) && !o->no_header) {
        int head = cui__node_new(ui, 0);
        cui_node *hn = &ui->nodes[head];
        hn->dir = CUI_ROW; hn->align = CUI_ALIGN_CENTER; hn->gap = 8;
        hn->w = CUI_FILL; hn->h = CUI_PX(40);
        hn->pad[1] = 6; hn->pad[3] = 14;
        hn->bg = CUI_C(ui, SURFACE);
        hn->radius = (cui_corners){ ui->theme.radius_control, ui->theme.radius_control, 0, 0 };
        cui__open(ui, head);
        cui__icon_node(ui, o->title ? CUI_ICON_FILE_TEXT : CUI_ICON_CODE, 14, CUI_C(ui, TEXT_MUTED));
        int t = cui__text_node(ui, o->title ? o->title : o->lang, -1, CUI_FONT_MEDIUM, cui__fs(ui, ui->theme.text_sm), CUI_C(ui, TEXT_SECONDARY), false);
        ui->nodes[t].line_height = 1.3f;
        ui->nodes[t].w = CUI_FILL;
        if (o->title && o->lang) {
            cui_badge_opts bo;
            memset(&bo, 0, sizeof bo);
            bo.size = CUI_SIZE_SM;
            cui_badge_ex(ui, o->lang, &bo);
        }
        cui_push_id(ui, id_str);
        cui_copy_button(ui, "copy", code);
        cui_pop_id(ui);
        cui__close(ui);
        int line = cui__leaf(ui, 0, CUI_FILL, CUI_PX(1));
        ui->nodes[line].bg = CUI_C(ui, BORDER);
    }
    cui_box sb;
    memset(&sb, 0, sizeof sb);
    sb.width = CUI_FILL;
    if (o->max_height > 0 && content_h > o->max_height) sb.height = CUI_PX(o->max_height);
    cui_scroll_state *ss = cui_state(ui, id ^ 0x5C0Du, sizeof *ss);
    ss->fade = cui__backdrop(ui);   /* long lines fade out at the edge */
    cui__scroll_begin_ex(ui, id ^ 0x5C0Du, &sb, true);
    if (!(o->max_height > 0 && content_h > o->max_height)) { ui->nodes[cui__current(ui)].h = CUI_FIT; ui->nodes[cui__current(ui)].min_h = 0; }
    int canvas = cui__leaf(ui, 0, CUI_FILL, CUI_PX(content_h));
    cui_node *cn = &ui->nodes[canvas];
    cn->min_w = maxw + gutter + pad * 2 + 8;   /* at least as wide as the code; the band spans the block */
    cui__code_paint *p = cui__frame_alloc(ui, sizeof *p);
    p->code = cui__frame_strdup(ui, code, len);
    p->len = len;
    p->json = o->lang && !strcmp(o->lang, "json");
    p->lang = cui__lang_for(p->json ? NULL : o->lang);
    p->line_numbers = o->line_numbers;
    p->hl_from = o->highlight_from; p->hl_to = o->highlight_to > 0 ? o->highlight_to : o->highlight_from;
    p->size = size; p->lh = lh; p->gutter = gutter; p->pad = pad;
    cui__syntax_colors(ui, p->colors);
    p->gutter_c = cui_alpha(CUI_C(ui, TEXT_MUTED), 0.7f);
    p->hl_c = cui_alpha(cui__emphasis(ui), ui->mode == CUI_THEME_DARK ? 0.12f : 0.08f);
    cn->paint = cui__paint_code;
    cn->paint_data = p;
    cui__scroll_end_ex(ui);
    cui__close(ui);
    ui->last_id = id;
}

/* ------------------------------------------------------------------------ */
/* JSON                                                                     */
/* ------------------------------------------------------------------------ */

enum { JV_NULL, JV_BOOL, JV_NUM, JV_STR, JV_ARR, JV_OBJ };
typedef struct { uint8_t type; int key_start, key_len; int val_start, val_len; int parent, first, next, count, depth; } cui__jnode;

typedef struct { const char *s; int n, i; cui__jnode *nodes; int count, cap; const char *err; int err_at; } cui__jparse;

static void cui__jws(cui__jparse *p) { while (p->i < p->n && (p->s[p->i] == ' ' || p->s[p->i] == '\t' || p->s[p->i] == '\n' || p->s[p->i] == '\r')) p->i++; }
static bool cui__jfail(cui__jparse *p, const char *msg) { if (!p->err) { p->err = msg; p->err_at = p->i; } return false; }

/** Consume a JSON escape, including the four digits of a Unicode escape. */
static bool cui__jescape(cui__jparse *p) {
    if (++p->i >= p->n) return cui__jfail(p, "incomplete string escape");
    char escape = p->s[p->i];
    if (escape != 'u' && !strchr("\"\\/bfnrt", escape)) return cui__jfail(p, "invalid string escape");
    p->i++;
    if (escape != 'u') return true;
    for (int k = 0; k < 4; k++, p->i++) {
        if (p->i >= p->n || !strchr("0123456789abcdefABCDEF", p->s[p->i]))
            return cui__jfail(p, "expected four hexadecimal digits in Unicode escape");
    }
    return true;
}

/** Scan a JSON string and return its original byte range without the quotes. */
static bool cui__jstring(cui__jparse *p, int *start, int *len) {
    if (p->i >= p->n || p->s[p->i] != '"') return cui__jfail(p, "expected a string");
    int st = ++p->i;
    while (p->i < p->n && p->s[p->i] != '"') {
        if (p->s[p->i] == '\\') {
            if (!cui__jescape(p)) return false;
        } else {
            if ((unsigned char)p->s[p->i] < 0x20) return cui__jfail(p, "control character in string");
            p->i++;
        }
    }
    if (p->i >= p->n) return cui__jfail(p, "unterminated string");
    *start = st; *len = p->i - st;
    p->i++;
    return true;
}

/** JSON numbers use ASCII digits regardless of the current locale. */
static bool cui__jdigit(const cui__jparse *p) {
    return p->i < p->n && p->s[p->i] >= '0' && p->s[p->i] <= '9';
}

/** Validate the integer, optional fraction, and optional exponent in a JSON number. */
static bool cui__jnumber(cui__jparse *p) {
    if (p->s[p->i] == '-') p->i++;
    if (!cui__jdigit(p)) return cui__jfail(p, "expected an integer digit");
    if (p->s[p->i] == '0') {
        p->i++;
        if (cui__jdigit(p)) return cui__jfail(p, "leading zero in number");
    } else {
        do { p->i++; } while (cui__jdigit(p));
    }
    if (p->i < p->n && p->s[p->i] == '.') {
        p->i++;
        if (!cui__jdigit(p)) return cui__jfail(p, "expected a fractional digit");
        do { p->i++; } while (cui__jdigit(p));
    }
    if (p->i < p->n && (p->s[p->i] == 'e' || p->s[p->i] == 'E')) {
        p->i++;
        if (p->i < p->n && (p->s[p->i] == '+' || p->s[p->i] == '-')) p->i++;
        if (!cui__jdigit(p)) return cui__jfail(p, "expected an exponent digit");
        do { p->i++; } while (cui__jdigit(p));
    }
    return true;
}

static int cui__jvalue(cui__jparse *p, int parent, int depth, int key_start, int key_len);

static int cui__jnew(cui__jparse *p, int parent, int depth, int key_start, int key_len) {
    if (p->count >= p->cap) { cui__jfail(p, "too large"); return -1; }
    cui__jnode *nd = &p->nodes[p->count];
    memset(nd, 0, sizeof *nd);
    nd->parent = parent; nd->first = -1; nd->next = -1; nd->depth = depth;
    nd->key_start = key_start; nd->key_len = key_len;
    return p->count++;
}

/** Parse one JSON value and attach its children and original token ranges. */
static int cui__jvalue(cui__jparse *p, int parent, int depth, int key_start, int key_len) {
    if (depth > 64) { cui__jfail(p, "nested too deeply"); return -1; }
    cui__jws(p);
    if (p->i >= p->n) { cui__jfail(p, "unexpected end"); return -1; }
    int me = cui__jnew(p, parent, depth, key_start, key_len);
    if (me < 0) return -1;
    char c = p->s[p->i];
    int st = p->i;
    if (c == '{' || c == '[') {
        bool obj = c == '{';
        p->nodes[me].type = obj ? JV_OBJ : JV_ARR;
        p->i++;
        cui__jws(p);
        int last = -1;
        p->nodes[me].val_start = st;   /* an object or array keeps its whole text, for a selection */
        if (p->i < p->n && p->s[p->i] == (obj ? '}' : ']')) { p->i++; p->nodes[me].val_len = p->i - st; return me; }
        for (;;) {
            int ks = 0, kl = -1;
            cui__jws(p);
            if (obj) {
                if (!cui__jstring(p, &ks, &kl)) return -1;
                cui__jws(p);
                if (p->i >= p->n || p->s[p->i] != ':') { cui__jfail(p, "expected ':'"); return -1; }
                p->i++;
            }
            int child = cui__jvalue(p, me, depth + 1, ks, kl);
            if (child < 0) return -1;
            if (last < 0) p->nodes[me].first = child; else p->nodes[last].next = child;
            last = child;
            p->nodes[me].count++;
            cui__jws(p);
            if (p->i < p->n && p->s[p->i] == ',') { p->i++; continue; }
            if (p->i < p->n && p->s[p->i] == (obj ? '}' : ']')) { p->i++; break; }
            cui__jfail(p, obj ? "expected ',' or '}'" : "expected ',' or ']'");
            return -1;
        }
        p->nodes[me].val_len = p->i - st;
        return me;
    }
    if (c == '"') {
        int s0, l0;
        if (!cui__jstring(p, &s0, &l0)) return -1;
        p->nodes[me].type = JV_STR;
        p->nodes[me].val_start = s0 - 1; p->nodes[me].val_len = l0 + 2;
        return me;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        if (!cui__jnumber(p)) return -1;
        p->nodes[me].type = JV_NUM;
    } else if (!strncmp(p->s + p->i, "true", 4) || !strncmp(p->s + p->i, "null", 4)) {
        p->nodes[me].type = p->s[p->i] == 't' ? JV_BOOL : JV_NULL;
        p->i += 4;
    } else if (!strncmp(p->s + p->i, "false", 5)) {
        p->nodes[me].type = JV_BOOL;
        p->i += 5;
    } else {
        cui__jfail(p, "unexpected character");
        return -1;
    }
    p->nodes[me].val_start = st; p->nodes[me].val_len = p->i - st;
    return me;
}

typedef struct { bool init; } cui__json_state;
#define CUI__JSON_FOLDS 0xF01D5u   /* the folded bitmap's state, a bit per node by index */

/** The bitmap of folded objects and arrays, grown to hold `nodes` bits; growing keeps the bits there. */
static uint8_t *cui__json_folds(cui_ctx *ui, cui_id id, int nodes) {
    return cui_state(ui, id ^ CUI__JSON_FOLDS, (size_t)(nodes + 7) / 8);
}


/* The selected node, in a state entry of its own: node + 1 (0 for none), and its path and
 * value kept as text in two more entries, so a reader sees them before or after the view. */
typedef struct { int node; bool has; } cui__json_sel;
#define CUI__JSON_SEL 0x5E1EC7u
#define CUI__JSON_SEL_PATH 0x5E1A7Bu
#define CUI__JSON_SEL_VALUE 0x5E1FA1u

/** Four hexadecimal digits as a number; the parser has already checked them. */
static uint32_t cui__jhex4(const char *s) {
    uint32_t v = 0;
    for (int k = 0; k < 4; k++) {
        char c = s[k];
        v = v * 16 + (uint32_t)(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
    }
    return v;
}

/** The body of a JSON string (already validated) with its escapes decoded, in frame memory.
 *  A \u escape pair for a surrogate becomes one UTF-8 sequence. Decoding never lengthens it. */
static char *cui__jdecode(cui_ctx *ui, const char *s, int n) {
    char *out = cui__frame_alloc(ui, (size_t)n + 1);
    int o = 0;
    for (int i = 0; i < n; i++) {
        if (s[i] != '\\') { out[o++] = s[i]; continue; }
        char e = s[++i];
        switch (e) {
        case 'b': out[o++] = '\b'; break;
        case 'f': out[o++] = '\f'; break;
        case 'n': out[o++] = '\n'; break;
        case 'r': out[o++] = '\r'; break;
        case 't': out[o++] = '\t'; break;
        case 'u': {
            uint32_t cp = cui__jhex4(s + i + 1);
            i += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 < n && s[i + 1] == '\\' && s[i + 2] == 'u') {
                uint32_t lo = cui__jhex4(s + i + 3);
                if (lo >= 0xDC00 && lo <= 0xDFFF) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); i += 6; }
            }
            o += cui__utf8_encode(cp, out + o);
            break;
        }
        default: out[o++] = e; break;   /* \" \\ \/ */
        }
    }
    out[o] = 0;
    return out;
}

/** A key as a path step: .name for a plain identifier, ["..."] (the key's JSON text) for any other. */
static bool cui__jplain_key(const char *s, int n) {
    if (n <= 0) return false;
    for (int k = 0; k < n; k++) {
        char c = s[k];
        bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$';
        if (!letter && !(k > 0 && c >= '0' && c <= '9')) return false;
    }
    return true;
}

/** The path of node from the root: "items[2].name", ["two words"] for other keys, "" for the root. */
static char *cui__jpath(cui_ctx *ui, cui__jparse *p, int node) {
    int chain[66], depth = 0;
    for (int k = node; k > 0 && p->nodes[k].parent >= 0 && depth < 66; k = p->nodes[k].parent) chain[depth++] = k;
    size_t cap = 1;
    for (int d = 0; d < depth; d++) cap += (size_t)(p->nodes[chain[d]].key_len > 0 ? p->nodes[chain[d]].key_len : 0) + 16;
    char *out = cui__frame_alloc(ui, cap), *w = out;
    for (int d = depth - 1; d >= 0; d--) {
        cui__jnode *nd = &p->nodes[chain[d]], *parent = &p->nodes[nd->parent];
        if (parent->type == JV_ARR) {
            int idx = 0;
            for (int c = parent->first; c >= 0 && c != chain[d]; c = p->nodes[c].next) idx++;
            w += sprintf(w, "[%d]", idx);
        } else if (cui__jplain_key(p->s + nd->key_start, nd->key_len)) {
            w += sprintf(w, "%s%.*s", w == out ? "" : ".", nd->key_len, p->s + nd->key_start);
        } else {
            w += sprintf(w, "[\"%.*s\"]", nd->key_len, p->s + nd->key_start);
        }
    }
    *w = 0;
    return out;
}

/** Copies text into the state entry key, grown to fit, and answers it. */
static const char *cui__json_keep(cui_ctx *ui, cui_id key, const char *text) {
    size_t n = strlen(text);
    char *b = cui_state(ui, key, n + 1);
    memcpy(b, text, n + 1);
    return b;
}

static void cui__json_rows(cui_ctx *ui, cui_id id, cui__jparse *p, uint8_t *folds, cui__json_sel *sel, int node, const cui_color *col, bool last) {
    cui__jnode *nd = &p->nodes[node];
    bool container = nd->type == JV_ARR || nd->type == JV_OBJ;
    bool collapsed = folds[node >> 3] >> (node & 7) & 1;
    cui_id rid = cui__hash(&node, sizeof node, id);
    cui_interact r = cui__interact(ui, rid, 0);
    if (r.clicked && container) { folds[node >> 3] ^= (uint8_t)(1 << (node & 7)); collapsed = !collapsed; }
    if (r.clicked) sel->node = node + 1;   /* any row selects; an object or array row still folds */
    bool selected = sel->node == node + 1;
    float hv_v = cui__hover_fade(ui, rid, r.hovered, CUI__T_HIGHLIGHT), *hv = &hv_v;
    float fs = cui__fs(ui, 13);
    int row = cui__node_new(ui, rid);
    cui_node *rn = &ui->nodes[row];
    rn->dir = CUI_ROW; rn->align = CUI_ALIGN_CENTER; rn->gap = 0;
    rn->h = CUI_PX(24); rn->w = CUI_FILL;
    rn->pad[3] = 8 + 16.0f * (float)nd->depth;
    rn->radius = CUI_CORNERS(6);
    rn->bg = selected ? CUI_C(ui, ACTIVE) : cui_alpha(CUI_C(ui, HOVER), *hv);
    cui__mark_interactive(ui, row, 0);
    if (r.hovered) cui__set_cursor(ui, CUI_CURSOR_HAND);
    cui__open(ui, row);
    if (container) cui__chevron_node(ui, collapsed ? -CUI_PI * 0.5f : 0, 12, CUI_C(ui, TEXT_MUTED));
    else cui_gap(ui, 12);
    cui_gap(ui, 4);
    if (nd->key_len >= 0 && nd->parent >= 0 && p->nodes[nd->parent].type == JV_OBJ) {
        int k = cui__text_node(ui, cui__frame_printf(ui, "\"%.*s\"", nd->key_len, p->s + nd->key_start), -1, CUI_FONT_MONO, fs, col[TK_FUNC], false);
        ui->nodes[k].line_height = 1.3f;
        int c = cui__text_node(ui, ": ", 2, CUI_FONT_MONO, fs, col[TK_PUNCT], false);
        ui->nodes[c].line_height = 1.3f;
    }
    const char *val;
    cui_color vc = col[TK_TEXT];
    switch (nd->type) {
    case JV_OBJ: val = collapsed ? cui__frame_printf(ui, "{ %d key%s }", nd->count, nd->count == 1 ? "" : "s") : "{"; vc = col[TK_PUNCT]; break;
    case JV_ARR: val = collapsed ? cui__frame_printf(ui, "[ %d item%s ]", nd->count, nd->count == 1 ? "" : "s") : "["; vc = col[TK_PUNCT]; break;
    case JV_STR: val = cui__frame_strdup(ui, p->s + nd->val_start, nd->val_len); vc = col[TK_STRING]; break;
    case JV_NUM: val = cui__frame_strdup(ui, p->s + nd->val_start, nd->val_len); vc = col[TK_NUMBER]; break;
    default: val = cui__frame_strdup(ui, p->s + nd->val_start, nd->val_len); vc = col[TK_CONST]; break;
    }
    int v = cui__text_node(ui, val, -1, CUI_FONT_MONO, fs, vc, false);
    ui->nodes[v].line_height = 1.3f;
    if (!container || collapsed) {
        if (!last) { int c = cui__text_node(ui, ",", 1, CUI_FONT_MONO, fs, col[TK_PUNCT], false); ui->nodes[c].line_height = 1.3f; }
    }
    cui__close(ui);
    if (container && !collapsed) {
        for (int c = nd->first; c >= 0; c = p->nodes[c].next) cui__json_rows(ui, id, p, folds, sel, c, col, p->nodes[c].next < 0);
        int close = cui__node_new(ui, 0);
        cui_node *cn = &ui->nodes[close];
        cn->dir = CUI_ROW; cn->align = CUI_ALIGN_CENTER;
        cn->h = CUI_PX(24); cn->pad[3] = 8 + 16.0f * (float)nd->depth + 16;
        cui__open(ui, close);
        int t = cui__text_node(ui, nd->type == JV_OBJ ? (last ? "}" : "},") : (last ? "]" : "],"), -1, CUI_FONT_MONO, fs, col[TK_PUNCT], false);
        ui->nodes[t].line_height = 1.3f;
        cui__close(ui);
    }
}

static bool cui__json_view_ex_body(cui_ctx *ui, const char *id_str, const char *json, const cui_json_opts *o);

/* left to right in any interface: see cui__keep_ltr */
bool cui_json_view_ex(cui_ctx *ui, const char *id_str, const char *json, const cui_json_opts *o) {
    int first = ui->node_count;
    bool r = cui__json_view_ex_body(ui, id_str, json, o);
    cui__keep_ltr(ui, first);
    return r;
}

static bool cui__json_view_ex_body(cui_ctx *ui, const char *id_str, const char *json, const cui_json_opts *o) {
    cui_json_opts d;
    memset(&d, 0, sizeof d);
    if (!o) o = &d;
    cui_id id = cui_make_id(ui, id_str);
    cui__json_state *st = cui_state(ui, id, sizeof *st);
    cui__json_sel *sel = cui_state(ui, id ^ CUI__JSON_SEL, sizeof *sel);
    cui__jparse p;
    memset(&p, 0, sizeof p);
    p.s = json ? json : "";
    p.n = (int)strlen(p.s);
    p.cap = o->max_nodes > 0 ? o->max_nodes : 4096;
    p.nodes = cui__frame_alloc(ui, sizeof(cui__jnode) * (size_t)p.cap);
    if (!p.nodes) p.cap = 0;   /* no memory for that many: report it as too large */
    int root = cui__jvalue(&p, -1, 0, 0, -1);
    if (root >= 0) { cui__jws(&p); if (p.i < p.n) cui__jfail(&p, "unexpected text after the value"); }
    bool ok = root >= 0 && !p.err;
    uint8_t *folds = cui__json_folds(ui, id, ok ? p.count : 1);
    if (ok && !st->init) {
        int depth = o->expand_depth > 0 ? o->expand_depth : 2;
        for (int k = 0; k < p.count; k++)
            if ((p.nodes[k].type == JV_ARR || p.nodes[k].type == JV_OBJ) && p.nodes[k].depth >= depth) folds[k >> 3] |= (uint8_t)(1 << (k & 7));
        st->init = true;
    }
    cui_color col[TK_COUNT];
    cui__syntax_colors(ui, col);
    int outer = cui__node_new(ui, id);
    cui_node *on = &ui->nodes[outer];
    on->w = CUI_FILL;
    if (!o->plain) {   /* plain: the app draws what is behind the tree */
        on->radius = CUI_CORNERS(ui->theme.radius_control);
        on->bg = ui->mode == CUI_THEME_DARK ? cui_mix(CUI_C(ui, SURFACE), CUI_C(ui, BACKGROUND), 0.4f) : CUI_C(ui, SURFACE_MUTED);
        on->border = 1; on->border_color = CUI_C(ui, BORDER);
    }
    on->flags |= CUI_NF_CLIP;   /* the outline is drawn over the title bar */
    cui__open(ui, outer);
    cui_box sb;
    memset(&sb, 0, sizeof sb);
    sb.width = CUI_FILL;
    sb.pad = 8;
    if (o->max_height > 0) sb.max_height = o->max_height;
    cui__scroll_begin_ex(ui, id ^ 0x15011u, &sb, false);
    ui->nodes[cui__current(ui)].h = CUI_FIT;
    ui->nodes[cui__current(ui)].min_h = 0;
    if (o->max_height > 0) ui->nodes[cui__current(ui)].max_h = o->max_height;
    if (ok) {
        cui_push_id(ui, id_str);
        cui__json_rows(ui, id, &p, folds, sel, root, col, true);
        cui_pop_id(ui);
    } else {
        int line = 1, colno = 1;
        for (int k = 0; k < p.err_at && k < p.n; k++) { if (p.s[k] == '\n') { line++; colno = 1; } else colno++; }
        int row = cui__node_new(ui, 0);
        ui->nodes[row].dir = CUI_ROW; ui->nodes[row].gap = 8; ui->nodes[row].align = CUI_ALIGN_CENTER;
        ui->nodes[row].pad[0] = ui->nodes[row].pad[2] = 6; ui->nodes[row].pad[3] = 6;
        cui__open(ui, row);
        cui__icon_node(ui, CUI_ICON_CIRCLE_ALERT, 16, CUI_C(ui, DANGER));
        int t = cui__text_node(ui, cui__frame_printf(ui, "Invalid JSON: %s (line %d, column %d)", p.err ? p.err : "error", line, colno), -1,
                               CUI_FONT_BODY, cui__fs(ui, ui->theme.text_sm), CUI_C(ui, DANGER), true);
        ui->nodes[t].line_height = 1.4f;
        cui__close(ui);
    }
    cui__scroll_end_ex(ui);
    cui__close(ui);
    if (ok && sel->node > 0 && sel->node <= p.count) {   /* a document that shrank past it drops it */
        cui__jnode *nd = &p.nodes[sel->node - 1];
        const char *value = nd->type == JV_STR ? cui__jdecode(ui, p.s + nd->val_start + 1, nd->val_len - 2)
                                               : cui__frame_strdup(ui, p.s + nd->val_start, nd->val_len);
        cui__json_keep(ui, id ^ CUI__JSON_SEL_PATH, cui__jpath(ui, &p, sel->node - 1));
        cui__json_keep(ui, id ^ CUI__JSON_SEL_VALUE, value);
        sel->has = true;
    } else {   /* no selection, or no tree to select in */
        sel->node = 0; sel->has = false;
    }
    ui->last_id = id;
    return ok;
}

/** The selected node's path, or NULL when nothing is selected; see the header. */
const char *cui_json_view_selected_path(cui_ctx *ui, const char *id_str) {
    cui_id id = cui_make_id(ui, id_str);
    cui__json_sel *sel = cui_state(ui, id ^ CUI__JSON_SEL, sizeof *sel);
    return sel->has ? cui_state(ui, id ^ CUI__JSON_SEL_PATH, 1) : NULL;
}

/** The selected node's value as text, or NULL when nothing is selected; see the header. */
const char *cui_json_view_selected_value(cui_ctx *ui, const char *id_str) {
    cui_id id = cui_make_id(ui, id_str);
    cui__json_sel *sel = cui_state(ui, id ^ CUI__JSON_SEL, sizeof *sel);
    return sel->has ? cui_state(ui, id ^ CUI__JSON_SEL_VALUE, 1) : NULL;
}
