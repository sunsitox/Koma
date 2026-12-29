#!/usr/bin/env python3
"""Writes CUI's public API as one JSON file, for tools that work with CUI without
parsing its headers: visual designers, language bindings, linters, editor schemas.
docs/api-json.md describes the format.

    python3 tools/export_api.py [-o cui-api.json]      (-o - writes to stdout)

It only reads the headers, with the parser the docs site uses (web/tools/gen_catalog.py),
so the export and the site describe the same API. Standard library only, Python 3.8+.
"""
import argparse, ast, html, json, os, re, sys

SCHEMA_VERSION = 1

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.dont_write_bytecode = True      # no __pycache__ left in web/tools
sys.path.insert(0, os.path.join(ROOT, "web", "tools"))
import gen_catalog as site          # noqa: E402

ICONS_HEADER = "include/cui/cui_icons.h"
SITE_URL = "https://yappologistic.github.io/CUI/"


def plain(doc_html):
    """The site keeps header comments as HTML (escaped text and <code>); back to the comment's own text."""
    parts = re.split(r"<code>(.*?)</code>", doc_html)
    return "".join(html.unescape(p) if k % 2 == 0 else "`" + html.unescape(p) + "`" for k, p in enumerate(parts))


def comment_markdown(c):
    """A C comment as Markdown: without its markers, keeping its paragraphs and indented code."""
    lines = [re.sub(r"^\s*(?:/\*+|//+|\*(?!/))? ?", "", ln) for ln in c.strip().split("\n")]
    return "\n".join(re.sub(r"\s*\*+/\s*$", "", ln).rstrip() for ln in lines).strip()


def summary_of(doc):
    """The first sentence of the first paragraph, on one line."""
    para = re.sub(r"\s+", " ", doc.split("\n\n")[0]).strip()
    m = re.match(r"(.+?[.!?])(?=\s+[A-Z`\"(]|$)", para)
    return m.group(1) if m else para


def split_top(s):
    """Splits at the commas outside parentheses: a parameter list, or the arguments of a call."""
    out, depth, cur = [], 0, ""
    for c in s:
        if c == "," and depth == 0:
            out.append(cur.strip()); cur = ""
            continue
        depth += (c == "(") - (c == ")")
        cur += c
    return out + [cur.strip()] if cur.strip() else out


# ---------------------------------------------------------------- functions
def prototype(name, code):
    """'bool cui_x_ex(cui_ctx *ui, const char *label)' -> (return type, [{name, type}], variadic)."""
    at = code.index(name + "(")
    ret = site.parse_decl(code[:at] + name)[0][1]
    params, variadic = [], False
    for p in split_top(code[at + len(name) + 1:code.rindex(")")]):
        if p == "...": variadic = True; continue
        if p == "void": continue
        decl = site.parse_decl(p)
        if len(decl) != 1: sys.exit(f"export_api: cannot read parameter '{p}' of {name}")
        params.append({"name": decl[0][0], "type": decl[0][1]})
    return ret, params, variadic


def macros():
    """Every function-like cui_ macro: (name, [parameter names], body)."""
    for rel in site.REF_HEADERS:
        lines = site.read(rel).split("\n")
        i = 0
        while i < len(lines):
            body = lines[i]
            while body.rstrip().endswith("\\") and i + 1 < len(lines):
                i += 1; body = body.rstrip()[:-1] + " " + lines[i]
            m = re.match(r"\s*#\s*define\s+(cui_\w+)\(([^)]*)\)\s*(.*)", body)
            if m: yield m.group(1), [p.strip() for p in m.group(2).split(",")], m.group(3).strip()
            i += 1


def call_parts(text):
    """'cui_x_ex((ui), (label), CUI__OPTS(cui_x_opts, __VA_ARGS__))' -> (function, [arguments])."""
    m = re.fullmatch(r"(\w+)\s*\((.*)\)", text.strip())
    if not m: sys.exit(f"export_api: cannot read the macro call '{text}'")
    return m.group(1), split_top(m.group(2))


def macro_call(name, params, body, functions):
    """A macro as a call: the functions it expands to, its positional parameters, its options struct."""
    scope = re.fullmatch(r"CUI__SCOPE(?:_IF)?\((.*)\)", body)
    calls = [call_parts(c) for c in split_top(scope.group(1))] if scope else [call_parts(body)]
    fn, args = calls[0]
    opts = None
    if args and args[-1].startswith("CUI__OPTS("):
        opts = re.match(r"CUI__OPTS\(\s*(\w+)", args.pop()).group(1)
    sig = functions.get(fn)
    passed = [a.strip("() ") for a in args]      # a macro parameter, or a value the macro fixes (cui_prop_vec3 passes 3)
    params = [p for p in params if p != "..."]
    if not sig or len(passed) != len(sig["params"]) - (opts is not None) or any(p not in passed for p in params):
        sys.exit(f"export_api: cannot match the parameters of the macro {name} to those of {fn}")
    if any(a.strip("() ") not in params for _, end_args in calls[1:] for a in end_args):
        sys.exit(f"export_api: the end function of the block {name} takes a value that is not one of its parameters")
    return {"symbols": [c[0] for c in calls], "block": bool(scope), "opts_struct": opts,
            "params": [sig["params"][passed.index(p)] for p in params],
            "fixed": [{"name": sig["params"][k]["name"], "value": args[k].strip()}
                      for k, p in enumerate(passed) if p not in params]}


# ---------------------------------------------------------------- structs, enums, colors, icons
def struct_entries(rel, entries, lines):
    out = {}
    for name, entry in entries.items():
        out[name] = {"header": rel, "doc": site.comment_above(lines, entry["line"] - 1, comment_markdown),
                     "fields": [{"name": f["name"], "type": f["type"], "default": f["default"] or None,
                                 "doc": plain(f["doc"])} for f in entry["fields"]]}
    return out


def c_int(expr, known):
    """The value of a constant expression in an enum: 1 << 3, 0x10, CUI_X + 1."""
    expr = re.sub(r"\b(0[xX][0-9a-fA-F]+|[0-9]+)[uUlL]+\b", r"\1", expr.strip())
    expr = re.sub(r"'(.)'", lambda m: str(ord(m.group(1))), expr)
    def ev(n):
        if isinstance(n, ast.Expression): return ev(n.body)
        if isinstance(n, ast.Constant) and type(n.value) is int: return n.value
        if isinstance(n, ast.Name): return known[n.id]
        if isinstance(n, ast.UnaryOp) and isinstance(n.op, (ast.USub, ast.Invert)):
            return -ev(n.operand) if isinstance(n.op, ast.USub) else ~ev(n.operand)
        ops = {ast.LShift: lambda a, b: a << b, ast.RShift: lambda a, b: a >> b, ast.BitOr: lambda a, b: a | b,
               ast.BitAnd: lambda a, b: a & b, ast.Add: lambda a, b: a + b, ast.Sub: lambda a, b: a - b,
               ast.Mult: lambda a, b: a * b}
        if isinstance(n, ast.BinOp) and type(n.op) in ops: return ops[type(n.op)](ev(n.left), ev(n.right))
        raise ValueError(expr)
    try: return ev(ast.parse(expr, mode="eval"))
    except (ValueError, KeyError, SyntaxError): sys.exit(f"export_api: cannot work out the value '{expr}'")


def enum_values(body, known):
    """The constants of an enum body in order, with their values and the comment beside each
    (a comment on a line with several constants is left out: it is not clear whose it is)."""
    out, nxt, pending = [], 0, ""
    lines = body.split("\n")
    i = 0
    while i < len(lines):
        ln = lines[i]
        while ln.count("/*") > ln.count("*/") and i + 1 < len(lines):
            i += 1; ln += "\n" + lines[i]
        i += 1
        doc = " ".join(site.comment_text(c) for c in re.findall(r"/\*.*?\*/|//[^\n]*", ln, re.S)).strip()
        items = [x for x in split_top(site.strip_comments(ln)) if x]
        if not items:
            pending = doc if ln.strip() else ""
            continue
        for item in items:
            name, _, expr = item.partition("=")
            name = name.strip()
            value = c_int(expr, known) if expr.strip() else nxt
            known[name], nxt = value, value + 1
            out.append({"name": name, "value": value, "doc": (doc or pending) if len(items) == 1 else ""})
        pending = ""
    return out


def enums(known):
    named, unnamed = {}, []
    for rel in site.REF_HEADERS:
        src = site.read(rel)
        lines = src.split("\n")
        for m in re.finditer(r"^(typedef\s+)?enum\s*(\w*)\s*\{", src, re.M):
            end = site.brace_block(src, m.start())
            line = src.count("\n", 0, m.start())
            values = enum_values(src[src.index("{", m.start()) + 1:end - 1], known)
            if m.group(2):
                named[m.group(2)] = {"header": rel, "doc": site.comment_above(lines, line, comment_markdown), "values": values}
            else:   # flags and results: only a comment after it, enum { ... };   /* what it is */, is surely about it
                after = re.match(r"[^\n;]*;[ \t]*(/\*.*?\*/)", src[end:], re.S)
                unnamed.append({"header": rel, "doc": comment_markdown(after.group(1)) if after else "", "values": values})
    return named, unnamed


def colors():
    out = []
    for m in re.finditer(r"^#define\s+(CUI_COLOR_\w+)(?:\(([^)]*)\))?\s+(.+?)\s*$", site.read("include/cui/cui.h"), re.M):
        token = re.fullmatch(r"CUI_TOKEN_COLOR\((CUI_TOKEN_\w+)\)", m.group(3))
        out.append({"name": m.group(1), "token": token.group(1) if token else None,
                    "params": [p.strip() for p in m.group(2).split(",")] if m.group(2) is not None else None,
                    "definition": m.group(3)})
    return out


def icons():
    out = []
    for m in re.finditer(r'^#define\s+CUI_ICON_(\w+)\s+"((?:\\x[0-9a-fA-F]{2})+)"', site.read(ICONS_HEADER), re.M):
        char = bytes(int(h, 16) for h in re.findall(r"\\x([0-9a-fA-F]{2})", m.group(2))).decode("utf-8")
        # tools/build_fonts.py names each one after its Lucide icon: trash-2 is CUI_ICON_TRASH_2
        out.append({"name": "CUI_ICON_" + m.group(1), "lucide": m.group(1).lower().replace("_", "-"), "codepoint": ord(char)})
    return out


def typedefs(structs):
    """The typedef names that are not a struct or enum with a body: opaque handles (cui_ctx),
    aliases of another type (cui_id is uint32_t) and function pointers (cui_paint_fn)."""
    out = {}
    for rel in site.REF_HEADERS:
        lines = site.read(rel).split("\n")
        for i, ln in enumerate(lines):
            if not re.match(r"\s*typedef\b", ln): continue
            k, text = i, ln
            while ";" not in site.strip_comments(text) and k + 1 < len(lines):
                k += 1; text += "\n" + lines[k]
            decl = re.sub(r"\s+", " ", site.strip_comments(text)).strip()
            decl = decl[:decl.index(";") + 1] if ";" in decl else decl
            if "{" in decl: continue                     # a struct or enum with a body: in the structs and enums
            beside = re.search(r";[ \t]*(/\*.*?\*/|//[^\n]*)", text, re.S)
            doc = comment_markdown(beside.group(1)) if beside else site.comment_above(lines, i, comment_markdown)
            entry = {"header": rel, "declaration": decl, "doc": doc}
            fwd = re.fullmatch(r"typedef (struct|union) (\w+) (\w+);", decl)
            fp = re.fullmatch(r"typedef (.+?)\(\s*\*\s*(\w+)\s*\)\s*\((.*)\);", decl)
            if fwd and fwd.group(2) == fwd.group(3):
                name = fwd.group(3)
                if name in structs: continue             # declared ahead of its body, which is listed
                entry.update({"kind": "opaque", "type": f"{fwd.group(1)} {name}"})
            elif fp:
                name = fp.group(2)
                ret, params, variadic = prototype(name, f"{fp.group(1)}{name}({fp.group(3)})")
                entry.update({"kind": "function_pointer", "type": site.parse_decl(decl[len("typedef "):-1])[0][1],
                              "returns": ret, "params": params, "variadic": variadic})
            else:
                parsed = site.parse_decl(decl[len("typedef "):-1])
                if len(parsed) != 1: sys.exit(f"export_api: cannot read the typedef '{decl}'")
                name = parsed[0][0]
                entry.update({"kind": "alias", "type": parsed[0][1]})
            if name in out: sys.exit(f"export_api: the typedef {name} is declared twice")
            out[name] = entry
    return out


def constants(known):
    """The object-like CUI_ macros whose value is an integer (CUI_REGEX_GROUPS 10), with that value.
    A macro defined inside an #if, which may differ between platforms, is left out."""
    out = {}
    for rel in site.REF_HEADERS:
        depth, first = 0, True
        for ln in site.read(rel).split("\n"):
            d = re.match(r"\s*#\s*(\w+)\s*(.*)", ln)
            if not d: continue
            # depth 1 is inside the header's include guard, which holds all of it
            if first and d.group(1) != "ifndef": sys.exit(f"export_api: {rel} does not start with an include guard")
            first = False
            if d.group(1) in ("if", "ifdef", "ifndef"): depth += 1
            elif d.group(1) == "endif": depth -= 1
            m = re.fullmatch(r"(CUI_(?!_)\w+)(?:\s+(.*))?", d.group(2)) if d.group(1) == "define" else None
            if not m or depth != 1: continue
            body = site.strip_comments(m.group(2) or "").strip()
            if not body or not re.fullmatch(r"[\w\s()+\-*<>|&~]+", body) or re.search(r"\w\s*\(", body): continue
            if re.search(r"\b\d+[eE][+-]?\d", body): continue    # a float such as 1e3
            known[m.group(1)] = value = c_int(body, known)
            out[m.group(1)] = {"header": rel, "value": value, "definition": body}
    return out


# ---------------------------------------------------------------- the export
def export():
    items, cats, _, _ = site.component_pages()
    fn_struct, cui_opts = site.header_index()
    owners = site.api_owners(items)
    out_opts, out_data = {}, {}
    for rel in site.REF_HEADERS:      # header_index adds each header's data structs to site.DATA_STRUCTS
        lines = site.read(rel).split("\n")
        out_opts.update(struct_entries(rel, cui_opts if rel == site.HEADER else site.header_index(rel)[1], lines))
        out_data.update(struct_entries(rel, {k: v for k, v in site.DATA_STRUCTS.items() if k not in out_data}, lines))

    # the page each function is explained on, as the site's function reference finds it
    ref = site.reference(fn_struct, owners, items)
    page_of = {}
    for (_, name, _, _, _), f in zip(site.header_decls(), (f for sec in ref for f in sec["fns"])):
        page_of[name] = f["page"]
        page_of.setdefault(f["name"], f["page"])

    functions = {}
    for sec, name, code, doc, _ in site.header_decls(comment_markdown):
        ret, params, variadic = prototype(name, code)
        last = params[-1]["type"] if params else ""
        opts = re.fullmatch(r"const (cui_\w+) \*", last)
        if not doc and opts and opts.group(1) in out_opts:   # the component is described above its options struct
            doc = out_opts[opts.group(1)]["doc"]
        functions[name] = {"header": sec["header"], "section": sec["title"], "returns": ret, "params": params,
                           "variadic": variadic, "deprecated": bool(re.match(r"Deprecated\b", doc)),
                           "summary": summary_of(doc), "doc": doc}
    # a struct named _opts is an options struct even when no macro fills it (cui_canvas_ex takes a cui_canvas_opts *)
    for name in [n for n in out_data if n.endswith("_opts")]:
        out_opts[name] = out_data.pop(name)

    calls, wrapped, pairs = {}, set(), {}
    for name, params, body in macros():
        c = calls[name] = macro_call(name, params, body, functions)
        if c["block"]: pairs[c["symbols"][0]] = c["symbols"][1]
        # a function a macro passes the named arguments to is not a call of its own: the _ex function
        # behind a named-argument macro or a block. A block's _begin without _ex (cui_dialog_begin) is one.
        if c["opts_struct"] and (not c["block"] or c["symbols"][0].endswith("_ex")): wrapped.add(c["symbols"][0])
    for name in functions:
        if name not in wrapped and name not in calls:
            ps = functions[name]["params"]   # a function takes its options, if any, as a pointer parameter
            opts = [m.group(1) for m in (re.fullmatch(r"const (cui_\w+) \*", p["type"]) for p in ps) if m and m.group(1) in out_opts]
            if len(opts) > 1: sys.exit(f"export_api: {name} takes more than one options struct")
            calls[name] = {"symbols": [name], "block": False, "params": ps, "fixed": [], "opts_struct": opts[0] if opts else None}
    for name, c in calls.items():
        fn = functions[c["symbols"][0]]
        # what closes a call you close yourself: the pair a block macro makes, or the _end of a _begin
        end, by_name = None, re.sub(r"_begin(_ex)?$", "_end", name)
        if not c["block"]:
            end = pairs.get(c["symbols"][0]) or (by_name if by_name != name and by_name in functions else None)
        page = next((page_of[k] for k in [name] + c["symbols"] if page_of.get(k)), None)
        c.update({"header": fn["header"], "section": fn["section"], "returns": fn["returns"], "variadic": fn["variadic"],
                  "end": end, "page": page, "category": items[page]["category"] if page else None,
                  "deprecated": fn["deprecated"], "summary": fn["summary"], "doc": fn["doc"]})
    # nor is the end function of a block whose begin is not a call (cui_table_end), unless another call ends with it
    ends = {c["end"] for c in calls.values()}
    for name in {pairs[b] for b in pairs if b in wrapped} - ends:
        del calls[name]

    known = {}                        # the value of each enum constant and integer macro, for those after it
    named, unnamed = enums(known)
    version = re.search(r"project\(cui\s+VERSION\s+([\d.]+)", site.read("CMakeLists.txt")).group(1)
    return {
        "schema_version": SCHEMA_VERSION,
        "cui_version": version,
        "headers": site.REF_HEADERS + [ICONS_HEADER],
        "categories": [{"id": c, "title": t} for c, t in site.CATEGORIES if cats[c]],
        "pages": {i: {"title": it["title"], "category": it["category"], "summary": it["summary"],
                      "url": f"{SITE_URL}#/c/{i}"} for i, it in items.items()},
        "calls": calls,
        "functions": functions,
        "opts_structs": out_opts,
        "data_structs": out_data,
        "enums": named,
        "unnamed_enums": unnamed,
        "typedefs": typedefs(set(out_opts) | set(out_data)),
        "constants": constants(known),
        "colors": colors(),
        "icons": icons(),
    }


def main():
    ap = argparse.ArgumentParser(description="Writes CUI's public API as JSON (docs/api-json.md).")
    ap.add_argument("-o", "--output", default="cui-api.json", help="the file to write, or - for stdout (default: cui-api.json)")
    args = ap.parse_args()
    text = json.dumps(export(), indent=2, sort_keys=True, ensure_ascii=False) + "\n"
    if args.output == "-":
        sys.stdout.write(text)
    else:
        with open(args.output, "w", encoding="utf-8", newline="\n") as f: f.write(text)


if __name__ == "__main__":
    main()
