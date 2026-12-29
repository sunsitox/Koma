/* A small backtracking regular expression engine for the regex tester, and for
 * apps that want one (cui_regex_search). The syntax is the common subset of
 * JavaScript, PCRE and Python: literals and escapes, . [] [^] with ranges,
 * \d \w \s and their negations, \b \B, ^ $, groups ( ) and (?: ), named groups
 * (?<name> ) and (?P<name> ), alternation |, and the quantifiers * + ? {n}
 * {n,} {n,m} with a lazy ? after them. Flags: ignore case (ASCII), multi-line
 * ^ $, and dot matches newline. Text is bytes; . steps over a whole UTF-8
 * character.
 *
 * A pattern compiles into a small tree on the stack (bounded in nesting depth
 * and node count) and then into flat bytecode executed by an iterative
 * backtracking VM, so non-backtracking group repeats never hit C stack or depth
 * limits. A single-character repeat still runs in a loop with O(1) choice
 * stack space, and an input-scaled step budget stops catastrophic backtracking. */
#include "cui_internal.h"

#define CUI__RX_NODES       512
#define CUI__RX_KIDS        1024
#define CUI__RX_SETS        96
#define CUI__RX_PARSE_DEPTH 64
#define CUI__RX_CODE        2048
#define CUI__RX_REPS        128
#define CUI__RX_STEPS       2000000

enum { RX_CHAR, RX_ANY, RX_SET, RX_BOL, RX_EOL, RX_WORDB, RX_NWORDB, RX_SEQ, RX_ALT, RX_GROUP, RX_REPEAT };

typedef struct {
    uint8_t type, lazy;
    int16_t group;              /* RX_GROUP: capture index, or -1 for (?: ) */
    int16_t set;                /* RX_SET: index of its byte set */
    int ch;                     /* RX_CHAR: the byte */
    int min, max;               /* RX_REPEAT: max -1 for no limit */
    int kid, nkid;              /* children: a run in the kid pool */
} cui__rx_node;

enum {
    OP_MATCH,
    OP_CHAR,
    OP_ANY,
    OP_SET,
    OP_BOL,
    OP_EOL,
    OP_WORDB,
    OP_NWORDB,
    OP_JMP,
    OP_SPLIT,
    OP_SAVE_START,
    OP_SAVE_END,
    OP_REP_SINGLE,
    OP_REP_ENTER,
    OP_REP_STEP,
    OP_REP_ADVANCE
};

typedef struct {
    uint8_t op;
    int16_t a, b, c;
} cui__rx_inst;

typedef struct {
    cui__rx_node node[CUI__RX_NODES]; int nn;
    int kid[CUI__RX_KIDS]; int nk;
    uint8_t set[CUI__RX_SETS][32]; int ns;
    int groups;                 /* captures, not counting the whole match */
    char names[CUI_REGEX_GROUPS][24];
    int flags;
    const char *p, *end;        /* the pattern while parsing */
    const char *error;
    int root;
    int parse_depth;
    cui__rx_inst code[CUI__RX_CODE]; int nc;
    int nreps;
} cui__rx;

/* ---- parsing ---- */

static int cui__rx_new(cui__rx *R, int type) {
    if (R->nn >= CUI__RX_NODES) { R->error = "Pattern is too long"; return -1; }
    cui__rx_node *n = &R->node[R->nn];
    memset(n, 0, sizeof *n);
    n->type = (uint8_t)type; n->group = -1; n->set = -1;
    return R->nn++;
}
static int cui__rx_newset(cui__rx *R) {
    if (R->ns >= CUI__RX_SETS) { R->error = "Too many character classes"; return -1; }
    memset(R->set[R->ns], 0, 32);
    return R->ns++;
}
static void cui__rx_add(uint8_t *s, int c) { s[(c & 255) >> 3] |= (uint8_t)(1u << (c & 7)); }
static bool cui__rx_has(const uint8_t *s, int c) { return (s[(c & 255) >> 3] >> (c & 7)) & 1; }
static void cui__rx_range(uint8_t *s, int a, int b) { for (int c = a; c <= b; c++) cui__rx_add(s, c); }
static bool cui__rx_word(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }

/* \d \w \s and friends into a set; false when `c` is not one of them */
static bool cui__rx_class_escape(uint8_t *s, int c) {
    uint8_t t[32];
    memset(t, 0, sizeof t);
    switch (c | 32) {
    case 'd': cui__rx_range(t, '0', '9'); break;
    case 'w': cui__rx_range(t, 'a', 'z'); cui__rx_range(t, 'A', 'Z'); cui__rx_range(t, '0', '9'); cui__rx_add(t, '_'); break;
    case 's': cui__rx_add(t, ' '); cui__rx_range(t, '\t', '\r'); break;
    default: return false;
    }
    bool neg = c >= 'A' && c <= 'Z';
    for (int i = 0; i < 32; i++) s[i] |= neg ? (uint8_t)~t[i] : t[i];
    return true;
}

static int cui__rx_hex(int c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }

/* the byte an escape stands for (\n, \x41, \.), or -1 for a class escape */
static int cui__rx_escape(cui__rx *R, bool in_class) {
    if (R->p >= R->end) { R->error = "Pattern ends with a backslash"; return -2; }
    int c = (unsigned char)*R->p++;
    switch (c) {
    case 'b':
        if (in_class) return '\b';
        R->error = "Unknown escape";
        return -2;
    case 'n': return '\n';
    case 't': return '\t';
    case 'r': return '\r';
    case 'f': return '\f';
    case 'v': return '\v';
    case '0': return 0;
    case 'x': {
        int h = R->p + 1 < R->end ? cui__rx_hex((unsigned char)R->p[0]) : -1, l = h >= 0 ? cui__rx_hex((unsigned char)R->p[1]) : -1;
        if (h < 0 || l < 0) { R->error = "\\x needs two hex digits"; return -2; }
        R->p += 2;
        return h * 16 + l;
    }
    default:
        if ((c | 32) == 'd' || (c | 32) == 'w' || (c | 32) == 's') { R->p--; return -1; }
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '1' && c <= '9')) {
            R->error = "Unknown escape";
            return -2;
        }
        return c;
    }
}

static int cui__rx_alt(cui__rx *R);

static int cui__rx_class(cui__rx *R) {
    int si = cui__rx_newset(R);
    if (si < 0) return -1;
    uint8_t *s = R->set[si];
    bool neg = R->p < R->end && *R->p == '^';
    if (neg) R->p++;
    bool first = true;
    while (R->p < R->end && (*R->p != ']' || first)) {
        first = false;
        int a = (unsigned char)*R->p++;
        if (a == '\\') {
            a = cui__rx_escape(R, true);
            if (a == -2) return -1;
            if (a == -1) { cui__rx_class_escape(s, (unsigned char)*R->p++); continue; }
        }
        if (R->p + 1 < R->end && *R->p == '-' && R->p[1] != ']') {
            R->p++;
            int b = (unsigned char)*R->p++;
            if (b == '\\') {
                b = cui__rx_escape(R, true);
                if (b < 0) { if (b == -1) R->error = "A range cannot end in a class"; return -1; }
            }
            if (b < a) { R->error = "Range out of order"; return -1; }
            cui__rx_range(s, a, b);
        } else cui__rx_add(s, a);
    }
    if (R->p >= R->end) { R->error = "Missing ]"; return -1; }
    R->p++;
    if (R->flags & CUI_REGEX_ICASE)
        for (int c = 'a'; c <= 'z'; c++)
            if (cui__rx_has(s, c) || cui__rx_has(s, c - 32)) { cui__rx_add(s, c); cui__rx_add(s, c - 32); }
    if (neg) for (int i = 0; i < 32; i++) s[i] = (uint8_t)~s[i];
    int n = cui__rx_new(R, RX_SET);
    if (n >= 0) R->node[n].set = (int16_t)si;
    return n;
}

/* a literal byte: a two-letter set when case is ignored */
static int cui__rx_literal(cui__rx *R, int c) {
    if ((R->flags & CUI_REGEX_ICASE) && ((c | 32) >= 'a' && (c | 32) <= 'z')) {
        int si = cui__rx_newset(R);
        if (si < 0) return -1;
        cui__rx_add(R->set[si], c | 32); cui__rx_add(R->set[si], (c | 32) - 32);
        int n = cui__rx_new(R, RX_SET);
        if (n >= 0) R->node[n].set = (int16_t)si;
        return n;
    }
    int n = cui__rx_new(R, RX_CHAR);
    if (n >= 0) R->node[n].ch = c;
    return n;
}

static int cui__rx_atom(cui__rx *R) {
    int c = (unsigned char)*R->p++;
    switch (c) {
    case '(': {
        int g = -1;
        if (R->p < R->end && *R->p == '?') {
            if (R->p + 1 < R->end && R->p[1] == ':') R->p += 2;
            else if (R->p + 2 < R->end && ((R->p[1] == '<' && R->p[2] != '=' && R->p[2] != '!') || (R->p[1] == 'P' && R->p[2] == '<'))) {
                R->p += R->p[1] == 'P' ? 3 : 2;   /* (?<name> or (?P<name> */
                const char *nm = R->p;
                while (R->p < R->end && *R->p != '>') R->p++;
                if (R->p >= R->end || R->p == nm) { R->error = "Group name needs a closing >"; return -1; }
                if (R->groups >= CUI_REGEX_GROUPS - 1) { R->error = "Too many groups"; return -1; }
                g = ++R->groups;
                int len = (int)CUI_MIN((size_t)(R->p - nm), sizeof R->names[0] - 1);
                memcpy(R->names[g], nm, (size_t)len); R->names[g][len] = 0;
                R->p++;
            } else { R->error = "Lookaround is not supported"; return -1; }
        } else {
            if (R->groups >= CUI_REGEX_GROUPS - 1) { R->error = "Too many groups"; return -1; }
            g = ++R->groups;
        }
        int body = cui__rx_alt(R);
        if (body < 0) return -1;
        if (R->p >= R->end || *R->p != ')') { R->error = "Missing )"; return -1; }
        R->p++;
        int n = cui__rx_new(R, RX_GROUP);
        if (n < 0 || R->nk >= CUI__RX_KIDS) { if (!R->error) R->error = "Pattern is too long"; return -1; }
        R->node[n].group = (int16_t)g; R->node[n].kid = R->nk; R->node[n].nkid = 1;
        R->kid[R->nk++] = body;
        return n;
    }
    case '[': return cui__rx_class(R);
    case '.': return cui__rx_new(R, RX_ANY);
    case '^': return cui__rx_new(R, RX_BOL);
    case '$': return cui__rx_new(R, RX_EOL);
    case ')': R->error = "Unmatched )"; return -1;
    case '*': case '+': case '?': R->error = "Nothing to repeat"; return -1;
    case '\\': {
        if (R->p < R->end && (*R->p == 'b' || *R->p == 'B')) return cui__rx_new(R, *R->p++ == 'b' ? RX_WORDB : RX_NWORDB);
        int e = cui__rx_escape(R, false);
        if (e == -2) return -1;
        if (e == -1) {
            int si = cui__rx_newset(R);
            if (si < 0) return -1;
            cui__rx_class_escape(R->set[si], (unsigned char)*R->p++);
            int n = cui__rx_new(R, RX_SET);
            if (n >= 0) R->node[n].set = (int16_t)si;
            return n;
        }
        return cui__rx_literal(R, e);
    }
    default: return cui__rx_literal(R, c);
    }
}

static bool cui__rx_num(cui__rx *R, int *v) {
    if (R->p >= R->end || *R->p < '0' || *R->p > '9') return false;
    int x = 0;
    while (R->p < R->end && *R->p >= '0' && *R->p <= '9') { x = x * 10 + (*R->p++ - '0'); if (x > 100000) x = 100000; }
    *v = x;
    return true;
}

static int cui__rx_quant(cui__rx *R) {
    int a = cui__rx_atom(R);
    if (a < 0) return -1;
    while (R->p < R->end) {
        int mn, mx;
        const char *save = R->p;
        char q = *R->p;
        if (q == '*') { mn = 0; mx = -1; R->p++; }
        else if (q == '+') { mn = 1; mx = -1; R->p++; }
        else if (q == '?') { mn = 0; mx = 1; R->p++; }
        else if (q == '{') {
            R->p++;
            if (!cui__rx_num(R, &mn)) { R->p = save; break; }   /* a literal { */
            mx = mn;
            if (R->p < R->end && *R->p == ',') { R->p++; if (!cui__rx_num(R, &mx)) mx = -1; }
            if (R->p >= R->end || *R->p != '}') { R->p = save; break; }
            R->p++;
            if (mx >= 0 && mx < mn) { R->error = "Repeat range out of order"; return -1; }
        } else break;
        uint8_t t = R->node[a].type;
        if (t == RX_BOL || t == RX_EOL || t == RX_WORDB || t == RX_NWORDB || t == RX_REPEAT) { R->error = "Nothing to repeat"; return -1; }
        int n = cui__rx_new(R, RX_REPEAT);
        if (n < 0 || R->nk >= CUI__RX_KIDS) { if (!R->error) R->error = "Pattern is too long"; return -1; }
        R->node[n].min = mn; R->node[n].max = mx;
        if (R->p < R->end && *R->p == '?') { R->node[n].lazy = 1; R->p++; }
        else if (R->p < R->end && *R->p == '+') { R->error = "Possessive repeats are not supported"; return -1; }
        R->node[n].kid = R->nk; R->node[n].nkid = 1;
        R->kid[R->nk++] = a;
        a = n;
    }
    return a;
}

/* a sequence: atoms until | or ) or the end; its kids are contiguous in the pool */
static int cui__rx_seq(cui__rx *R) {
    int items[256], ni = 0;
    while (R->p < R->end && *R->p != '|' && *R->p != ')') {
        int q = cui__rx_quant(R);
        if (q < 0) return -1;
        if (ni >= 256) { R->error = "Pattern is too long"; return -1; }
        items[ni++] = q;
    }
    if (ni == 1) return items[0];
    int n = cui__rx_new(R, RX_SEQ);
    if (n < 0 || R->nk + ni > CUI__RX_KIDS) { if (!R->error) R->error = "Pattern is too long"; return -1; }
    R->node[n].kid = R->nk; R->node[n].nkid = ni;
    memcpy(R->kid + R->nk, items, sizeof(int) * (size_t)ni);
    R->nk += ni;
    return n;
}

static int cui__rx_alt(cui__rx *R) {
    if (R->parse_depth >= CUI__RX_PARSE_DEPTH) { R->error = "Pattern is too deeply nested"; return -1; }
    R->parse_depth++;
    int res = -1;
    int alts[64], na = 0;
    for (;;) {
        int s = cui__rx_seq(R);
        if (s < 0) goto out;
        if (na >= 64) { R->error = "Too many alternatives"; goto out; }
        alts[na++] = s;
        if (R->p < R->end && *R->p == '|') { R->p++; continue; }
        break;
    }
    if (na == 1) { res = alts[0]; goto out; }
    int n = cui__rx_new(R, RX_ALT);
    if (n < 0 || R->nk + na > CUI__RX_KIDS) { if (!R->error) R->error = "Pattern is too long"; goto out; }
    R->node[n].kid = R->nk; R->node[n].nkid = na;
    memcpy(R->kid + R->nk, alts, sizeof(int) * (size_t)na);
    R->nk += na;
    res = n;
out:
    R->parse_depth--;
    return res;
}

/* ---- compilation to flat bytecode ---- */

static bool cui__rx_single(const cui__rx_node *n) { return n->type == RX_CHAR || n->type == RX_SET || n->type == RX_ANY; }

static int cui__rx_emit_inst(cui__rx *R, uint8_t op, int a, int b, int c) {
    if (R->nc >= CUI__RX_CODE) { R->error = "Pattern is too long"; return -1; }
    int pc = R->nc++;
    R->code[pc].op = op;
    R->code[pc].a = (int16_t)a;
    R->code[pc].b = (int16_t)b;
    R->code[pc].c = (int16_t)c;
    return pc;
}

static bool cui__rx_emit(cui__rx *R, int node) {
    const cui__rx_node *n = &R->node[node];
    switch (n->type) {
    case RX_CHAR: return cui__rx_emit_inst(R, OP_CHAR, n->ch, 0, 0) >= 0;
    case RX_ANY:  return cui__rx_emit_inst(R, OP_ANY, 0, 0, 0) >= 0;
    case RX_SET:  return cui__rx_emit_inst(R, OP_SET, n->set, 0, 0) >= 0;
    case RX_BOL:  return cui__rx_emit_inst(R, OP_BOL, 0, 0, 0) >= 0;
    case RX_EOL:  return cui__rx_emit_inst(R, OP_EOL, 0, 0, 0) >= 0;
    case RX_WORDB:  return cui__rx_emit_inst(R, OP_WORDB, 0, 0, 0) >= 0;
    case RX_NWORDB: return cui__rx_emit_inst(R, OP_NWORDB, 0, 0, 0) >= 0;
    case RX_SEQ:
        for (int k = 0; k < n->nkid; k++)
            if (!cui__rx_emit(R, R->kid[n->kid + k])) return false;
        return true;
    case RX_GROUP: {
        int g = n->group;
        if (g >= 0 && cui__rx_emit_inst(R, OP_SAVE_START, g, 0, 0) < 0) return false;
        if (!cui__rx_emit(R, R->kid[n->kid])) return false;
        if (g >= 0 && cui__rx_emit_inst(R, OP_SAVE_END, g, 0, 0) < 0) return false;
        return true;
    }
    case RX_ALT: {
        int jmps[64];
        for (int k = 0; k < n->nkid - 1; k++) {
            int split_pc = cui__rx_emit_inst(R, OP_SPLIT, 0, 0, 0);
            if (split_pc < 0) return false;
            if (!cui__rx_emit(R, R->kid[n->kid + k])) return false;
            int jmp_pc = cui__rx_emit_inst(R, OP_JMP, 0, 0, 0);
            if (jmp_pc < 0) return false;
            jmps[k] = jmp_pc;
            R->code[split_pc].a = (int16_t)(split_pc + 1);
            R->code[split_pc].b = (int16_t)R->nc;
        }
        if (!cui__rx_emit(R, R->kid[n->kid + n->nkid - 1])) return false;
        int end_pc = R->nc;
        for (int k = 0; k < n->nkid - 1; k++) R->code[jmps[k]].a = (int16_t)end_pc;
        return true;
    }
    case RX_REPEAT: {
        int child = R->kid[n->kid];
        if (cui__rx_single(&R->node[child])) return cui__rx_emit_inst(R, OP_REP_SINGLE, node, 0, 0) >= 0;
        if (R->nreps >= CUI__RX_REPS) { R->error = "Pattern is too complex"; return false; }
        int slot = R->nreps++;
        if (cui__rx_emit_inst(R, OP_REP_ENTER, slot, 0, 0) < 0) return false;
        int loop_pc = R->nc;
        int step_pc = cui__rx_emit_inst(R, OP_REP_STEP, slot, node, 0);
        if (step_pc < 0) return false;
        if (cui__rx_emit_inst(R, OP_REP_ADVANCE, slot, 0, 0) < 0) return false;
        if (!cui__rx_emit(R, child)) return false;
        if (cui__rx_emit_inst(R, OP_JMP, loop_pc, 0, 0) < 0) return false;
        R->code[step_pc].c = (int16_t)R->nc;
        return true;
    }
    default: return false;
    }
}

static bool cui__rx_compile(cui__rx *R, const char *pattern, int flags) {
    memset(R->names, 0, sizeof R->names);
    R->nn = R->nk = R->ns = R->groups = R->parse_depth = R->nc = R->nreps = 0;
    R->flags = flags;
    R->error = NULL;
    R->p = pattern; R->end = pattern + strlen(pattern);
    R->root = cui__rx_alt(R);
    if (R->root >= 0 && R->p < R->end) { R->error = "Unmatched )"; R->root = -1; }
    if (R->root >= 0 && (!cui__rx_emit(R, R->root) || cui__rx_emit_inst(R, OP_MATCH, 0, 0, 0) < 0)) R->root = -1;
    if (R->root < 0 && !R->error) R->error = "Invalid pattern";
    return R->root >= 0;
}

/* ---- matching ---- */

enum { BT_PC, BT_SINGLE_GREEDY, BT_SINGLE_LAZY };
typedef struct {
    uint8_t type;
    int16_t node;
    int pc, i, count, min_i, undo_len;
} cui__rx_choice;

enum { UNDO_CAP0, UNDO_CAP1, UNDO_REP_CNT, UNDO_REP_FROM };
typedef struct {
    uint8_t kind;
    int16_t idx;
    int val;
} cui__rx_undo;

typedef struct {
    const cui__rx *R;
    const char *s; int len;
    int cap[CUI_REGEX_GROUPS][2];
    int rep_cnt[CUI__RX_REPS];
    int rep_from[CUI__RX_REPS];
    int64_t steps, step_limit;
    bool abort;
    int end;

    cui__rx_choice choice_buf[256];
    cui__rx_choice *choices;
    int choice_len, choice_cap;

    cui__rx_undo undo_buf[512];
    cui__rx_undo *undos;
    int undo_len, undo_cap;
} cui__rx_m;

/* the bytes . takes at i: a whole UTF-8 character, at most four bytes so that one step of the
 * budget is never a long run of continuation bytes; 0 at the end or at a newline it skips */
static int cui__rx_any(const cui__rx_m *M, int i) {
    if (i < 0 || i >= M->len) return 0;
    int c = (unsigned char)M->s[i];
    if (c == '\n' && !(M->R->flags & CUI_REGEX_DOTALL)) return 0;
    int j = i + 1;
    if (c >= 0xC0) while (j < M->len && j < i + 4 && ((unsigned char)M->s[j] & 0xC0) == 0x80) j++;
    return j - i;
}

/* one character at i for a single-character node: the byte count it takes, or 0 */
static int cui__rx_one(const cui__rx_m *M, const cui__rx_node *n, int i) {
    if (i < 0 || i >= M->len) return 0;
    int c = (unsigned char)M->s[i];
    switch (n->type) {
    case RX_CHAR: return c == n->ch ? 1 : 0;
    case RX_SET: return cui__rx_has(M->R->set[n->set], c) ? 1 : 0;
    case RX_ANY: return cui__rx_any(M, i);
    default: return 0;
    }
}

static bool cui__rx_budget(cui__rx_m *M) {
    if (M->abort) return false;
    if (++M->steps > M->step_limit) { M->abort = true; return false; }
    return true;
}

static bool cui__rx_push_choice(cui__rx_m *M, uint8_t type, int pc, int i, int16_t node, int count, int min_i) {
    if (M->choice_len >= M->choice_cap) {
        int ncap = M->choice_cap * 2;
        if (ncap > 2000000) { M->abort = true; return false; }
        cui__rx_choice *nb;
        if (M->choices == M->choice_buf) {
            nb = malloc((size_t)ncap * sizeof *nb);
            if (!nb) { M->abort = true; return false; }
            memcpy(nb, M->choice_buf, (size_t)M->choice_len * sizeof *nb);
        } else {
            nb = realloc(M->choices, (size_t)ncap * sizeof *nb);
            if (!nb) { M->abort = true; return false; }
        }
        M->choices = nb;
        M->choice_cap = ncap;
    }
    M->choices[M->choice_len++] = (cui__rx_choice){ type, node, pc, i, count, min_i, M->undo_len };
    return true;
}

static bool cui__rx_push_undo(cui__rx_m *M, uint8_t kind, int idx, int val) {
    if (M->choice_len == 0) return true;   /* no active choice point can ever roll back to this */
    if (M->undo_len >= M->undo_cap) {
        int ncap = M->undo_cap * 2;
        if (ncap > 4000000) { M->abort = true; return false; }
        cui__rx_undo *nb;
        if (M->undos == M->undo_buf) {
            nb = malloc((size_t)ncap * sizeof *nb);
            if (!nb) { M->abort = true; return false; }
            memcpy(nb, M->undo_buf, (size_t)M->undo_len * sizeof *nb);
        } else {
            nb = realloc(M->undos, (size_t)ncap * sizeof *nb);
            if (!nb) { M->abort = true; return false; }
        }
        M->undos = nb;
        M->undo_cap = ncap;
    }
    M->undos[M->undo_len++] = (cui__rx_undo){ kind, (int16_t)idx, val };
    return true;
}

static void cui__rx_rewind(cui__rx_m *M, int target_undo) {
    while (M->undo_len > target_undo) {
        cui__rx_undo u = M->undos[--M->undo_len];
        if (u.kind == UNDO_CAP0) M->cap[u.idx][0] = u.val;
        else if (u.kind == UNDO_CAP1) M->cap[u.idx][1] = u.val;
        else if (u.kind == UNDO_REP_CNT) M->rep_cnt[u.idx] = u.val;
        else M->rep_from[u.idx] = u.val;
    }
}

static int cui__rx_exec(cui__rx_m *M, int start_i) {
    const cui__rx *R = M->R;
    bool ml = (R->flags & CUI_REGEX_MULTILINE) != 0;
    int pc = 0, i = start_i;
    M->choice_len = 0;
    M->undo_len = 0;

    for (;;) {
        if (!cui__rx_budget(M)) return 0;
        const cui__rx_inst *ins = &R->code[pc];
        switch (ins->op) {
        case OP_MATCH:
            M->end = i;
            return 1;
        case OP_CHAR:
            if (i < M->len && (unsigned char)M->s[i] == ins->a) { i++; pc++; continue; }
            break;
        case OP_ANY: {
            int w = cui__rx_any(M, i);
            if (w) { i += w; pc++; continue; }
            break;
        }
        case OP_SET:
            if (i < M->len && cui__rx_has(R->set[ins->a], (unsigned char)M->s[i])) { i++; pc++; continue; }
            break;
        case OP_BOL:
            if (i == 0 || (ml && i > 0 && M->s[i - 1] == '\n')) { pc++; continue; }
            break;
        case OP_EOL:
            if (i == M->len || (ml && i < M->len && M->s[i] == '\n')) { pc++; continue; }
            break;
        case OP_WORDB:
        case OP_NWORDB: {
            bool a = i > 0 && cui__rx_word((unsigned char)M->s[i - 1]);
            bool b = i < M->len && cui__rx_word((unsigned char)M->s[i]);
            if ((a != b) == (ins->op == OP_WORDB)) { pc++; continue; }
            break;
        }
        case OP_JMP:
            pc = ins->a;
            continue;
        case OP_SPLIT:
            if (!cui__rx_push_choice(M, BT_PC, ins->b, i, 0, 0, 0)) return 0;
            pc = ins->a;
            continue;
        case OP_SAVE_START: {
            int g = ins->a;
            if (!cui__rx_push_undo(M, UNDO_CAP0, g, M->cap[g][0]) ||
                !cui__rx_push_undo(M, UNDO_CAP1, g, M->cap[g][1])) return 0;
            M->cap[g][0] = i;
            pc++;
            continue;
        }
        case OP_SAVE_END: {
            int g = ins->a;
            if (!cui__rx_push_undo(M, UNDO_CAP1, g, M->cap[g][1])) return 0;
            M->cap[g][1] = i;
            pc++;
            continue;
        }
        case OP_REP_ENTER: {
            int slot = ins->a;
            if (!cui__rx_push_undo(M, UNDO_REP_CNT, slot, M->rep_cnt[slot]) ||
                !cui__rx_push_undo(M, UNDO_REP_FROM, slot, M->rep_from[slot])) return 0;
            M->rep_cnt[slot] = 0;
            M->rep_from[slot] = -1;
            pc++;
            continue;
        }
        case OP_REP_STEP: {
            int slot = ins->a;
            const cui__rx_node *rp = &R->node[ins->b];
            int turns = M->rep_cnt[slot];
            if (i == M->rep_from[slot] && turns > rp->min) break;   /* stop empty loops */
            bool more = rp->max < 0 || turns < rp->max;
            bool done = turns >= rp->min;
            if (rp->lazy) {
                if (done) {
                    if (more && !cui__rx_push_choice(M, BT_PC, pc + 1, i, 0, 0, 0)) return 0;
                    pc = ins->c;
                    continue;
                }
                if (more) { pc++; continue; }
                break;
            } else {
                if (more) {
                    if (done && !cui__rx_push_choice(M, BT_PC, ins->c, i, 0, 0, 0)) return 0;
                    pc++;
                    continue;
                }
                if (done) { pc = ins->c; continue; }
                break;
            }
        }
        case OP_REP_ADVANCE: {
            int slot = ins->a;
            if (!cui__rx_push_undo(M, UNDO_REP_CNT, slot, M->rep_cnt[slot]) ||
                !cui__rx_push_undo(M, UNDO_REP_FROM, slot, M->rep_from[slot])) return 0;
            M->rep_cnt[slot]++;
            M->rep_from[slot] = i;
            pc++;
            continue;
        }
        case OP_REP_SINGLE: {
            const cui__rx_node *rp = &R->node[ins->a];
            const cui__rx_node *c = &R->node[R->kid[rp->kid]];
            int lim = rp->max < 0 ? 1 << 30 : rp->max;
            if (rp->lazy) {
                int count = 0, j = i;
                while (count < rp->min) {
                    int w = cui__rx_one(M, c, j);
                    if (!w) goto single_fail;
                    j += w; count++;
                    if (!cui__rx_budget(M)) return 0;   /* every character taken is a step */
                }
                if (count < lim && !cui__rx_push_choice(M, BT_SINGLE_LAZY, pc + 1, j, ins->a, count, i)) return 0;
                i = j; pc++;
                continue;
            } else {
                int count = 0, j = i;
                while (count < lim) {
                    int w = cui__rx_one(M, c, j);
                    if (!w) break;
                    j += w; count++;
                    if (!cui__rx_budget(M)) return 0;
                }
                if (count < rp->min) break;
                if (count > rp->min && !cui__rx_push_choice(M, BT_SINGLE_GREEDY, pc + 1, j, ins->a, count, i)) return 0;
                i = j; pc++;
                continue;
            }
            single_fail:
            break;
        }
        }

        /* backtrack */
        bool resumed = false;
        while (M->choice_len > 0) {
            if (!cui__rx_budget(M)) return 0;
            cui__rx_choice cp = M->choices[--M->choice_len];
            cui__rx_rewind(M, cp.undo_len);
            if (cp.type == BT_PC) {
                pc = cp.pc; i = cp.i;
                resumed = true;
                break;
            }
            const cui__rx_node *rp = &R->node[cp.node];
            const cui__rx_node *c = &R->node[R->kid[rp->kid]];
            if (cp.type == BT_SINGLE_GREEDY) {
                if (cp.count <= rp->min || cp.i <= cp.min_i) continue;
                int j = cp.i - 1;
                if (c->type == RX_ANY) {
                    /* back to the start of the character . took last: a lead byte whose character
                     * ends here, or else the byte before, which . took alone (a continuation byte
                     * it reached mid-character, as after [^x]* gave back part of one) */
                    int k = j;
                    while (k > cp.min_i && k > cp.i - 4 && ((unsigned char)M->s[k] & 0xC0) == 0x80) k--;
                    if (k < j && (unsigned char)M->s[k] >= 0xC0 && cui__rx_any(M, k) == cp.i - k) j = k;
                }
                int next_count = cp.count - 1;
                if (next_count > rp->min && !cui__rx_push_choice(M, BT_SINGLE_GREEDY, cp.pc, j, cp.node, next_count, cp.min_i))
                    return 0;
                pc = cp.pc; i = j;
                resumed = true;
                break;
            } else { /* BT_SINGLE_LAZY */
                int lim = rp->max < 0 ? 1 << 30 : rp->max;
                if (cp.count >= lim) continue;
                int w = cui__rx_one(M, c, cp.i);
                if (!w) continue;
                int next_i = cp.i + w, next_count = cp.count + 1;
                if (next_count < lim && !cui__rx_push_choice(M, BT_SINGLE_LAZY, cp.pc, next_i, cp.node, next_count, cp.min_i))
                    return 0;
                pc = cp.pc; i = next_i;
                resumed = true;
                break;
            }
        }
        if (!resumed) return 0;
    }
}

int cui_regex_search(const char *pattern, int flags, const char *text, int len, int from, cui_regex_match *m, const char **error) {
    cui__rx R;
    if (error) *error = NULL;
    if (m) memset(m, 0, sizeof *m);
    if (!pattern || !text) return 0;
    if (len < 0) len = (int)strlen(text);
    if (!cui__rx_compile(&R, pattern, flags)) { if (error) *error = R.error; return -1; }
    cui__rx_m M;
    memset(&M, 0, sizeof M);
    M.R = &R; M.s = text; M.len = len;
    int start = CUI_MAX(0, from);
    int64_t avail = len > start ? (int64_t)(len - start) : 0;
    M.step_limit = (int64_t)CUI__RX_STEPS + avail * 16;
    M.choices = M.choice_buf;
    M.choice_cap = (int)(sizeof M.choice_buf / sizeof M.choice_buf[0]);
    M.undos = M.undo_buf;
    M.undo_cap = (int)(sizeof M.undo_buf / sizeof M.undo_buf[0]);

    int rc = 0;
    bool bol_anchored = !(flags & CUI_REGEX_MULTILINE) && R.nc > 0 && R.code[0].op == OP_BOL;
    for (int i = start; i <= len; i++) {
        if (i > from && i < len && ((unsigned char)text[i] & 0xC0) == 0x80) continue;   /* start at whole characters */
        for (int g = 0; g < CUI_REGEX_GROUPS; g++) M.cap[g][0] = M.cap[g][1] = -1;
        if (cui__rx_exec(&M, i)) {
            if (m) {
                m->start = i; m->end = M.end;
                m->groups = R.groups;
                for (int g = 1; g <= R.groups; g++) {
                    m->group_start[g] = M.cap[g][0]; m->group_end[g] = M.cap[g][0] >= 0 ? M.cap[g][1] : -1;
                    memcpy(m->group_name[g], R.names[g], sizeof m->group_name[g]);
                }
                m->group_start[0] = i; m->group_end[0] = M.end;
            }
            rc = 1;
            break;
        }
        if (M.abort) { if (error) *error = "Too complex: the pattern backtracks too much"; rc = -2; break; }
        if (bol_anchored) break;
    }
    if (M.choices != M.choice_buf) free(M.choices);
    if (M.undos != M.undo_buf) free(M.undos);
    return rc;
}
