#!/usr/bin/env python3
"""Tests tools/export_api.py: runs it twice (the output must not change), checks the
format docs/api-json.md describes, and compares entries with the headers.

    python3 tools/test_export_api.py
"""
import json
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
failures = 0


def check(name, ok, detail=""):
    global failures
    print("%s: %s" % ("ok" if ok else "FAIL", name))
    if not ok:
        failures += 1
        if detail: print("  " + str(detail)[:2000])


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


def export(path, seed):
    env = dict(os.environ, PYTHONHASHSEED=seed)
    subprocess.run([sys.executable, "-I", os.path.join(HERE, "export_api.py"), "-o", path], env=env, check=True)
    with open(path, "rb") as f:
        return f.read()


def main():
    with tempfile.TemporaryDirectory() as tmp:
        a = export(os.path.join(tmp, "a.json"), "1")
        b = export(os.path.join(tmp, "b.json"), "2")
    check("two runs write the same bytes", a == b)
    check("UTF-8 with a trailing newline", a.endswith(b"\n") and not a.endswith(b"\n\n") and b"\r" not in a)
    api = json.loads(a.decode("utf-8"))

    # the envelope
    keys = {"schema_version", "cui_version", "headers", "categories", "pages", "calls", "functions",
            "opts_structs", "data_structs", "enums", "unnamed_enums", "typedefs", "constants", "colors", "icons"}
    check("top-level keys", set(api) == keys, sorted(set(api) ^ keys))
    check("schema_version is 1", api["schema_version"] == 1)
    cmake = re.search(r"project\(cui\s+VERSION\s+([\d.]+)", read("CMakeLists.txt")).group(1)
    header = re.search(r'#define CUI_VERSION_STRING "([^"]+)"', read("include/cui/cui.h")).group(1)
    check("cui_version is the CMakeLists.txt and cui.h version", api["cui_version"] == cmake == header,
          (api["cui_version"], cmake, header))

    # every public function and macro, found here with a plain search
    headers = ["include/cui/cui.h", "include/cui/cui_app.h", "include/cui/cui_render.h"]
    flat = {h: re.sub(r"//[^\n]*", "", re.sub(r"/\*.*?\*/", " ", read(h), flags=re.S)) for h in headers}
    declared = [n for h in headers for n in re.findall(r"^CUI_API\b[^;(]*?\b(cui_\w+)\s*\(", flat[h], re.M)]
    macros = [n for h in headers for n in re.findall(r"^\s*#\s*define\s+(cui_\w+)\(", read(h), re.M)]
    check("every CUI_API function is in functions", set(declared) == set(api["functions"]),
          sorted(set(declared) ^ set(api["functions"])))
    check("every cui_ macro is a call", set(macros) <= set(api["calls"]), sorted(set(macros) - set(api["calls"])))

    # the shape of every entry
    cats = {c["id"] for c in api["categories"]}
    bad = []
    for name, c in api["calls"].items():
        if not (c["symbols"] and all(s in api["functions"] for s in c["symbols"])): bad.append((name, "symbols"))
        if c["opts_struct"] is not None and c["opts_struct"] not in api["opts_structs"]: bad.append((name, "opts_struct"))
        if c["page"] is not None and c["page"] not in api["pages"]: bad.append((name, "page"))
        if c["category"] is not None and c["category"] not in cats: bad.append((name, "category"))
        if c["end"] is not None and c["end"] not in api["functions"]: bad.append((name, "end"))
        if c["block"] != (len(c["symbols"]) == 2): bad.append((name, "block"))
        if not all(set(p) == {"name", "type"} and p["name"] and p["type"] for p in c["params"]): bad.append((name, "params"))
        if not isinstance(c["returns"], str) or not c["returns"] or not isinstance(c["doc"], str): bad.append((name, "returns/doc"))
        if not isinstance(c.get("fixed"), list) or not all(set(x) == {"name", "value"} and x["name"] and x["value"] for x in c["fixed"]):
            bad.append((name, "fixed"))
            continue
        # params, fixed and the options together are every parameter of the first function, each once
        sig = [p["name"] for p in api["functions"][c["symbols"][0]]["params"]]
        mine = [p["name"] for p in c["params"]] + [x["name"] for x in c["fixed"]]
        by_ptr = [p for p in c["params"] if c["opts_struct"] and p["type"] == "const %s *" % c["opts_struct"]]
        if c["opts_struct"] and not by_ptr: mine.append(sig[-1])        # named arguments: the last parameter
        if sorted(mine) != sorted(sig) or len(by_ptr) > 1: bad.append((name, "params + fixed + options"))
        if by_ptr and c["symbols"] != [name]: bad.append((name, "a macro that takes its options as a pointer"))
    for name, f in api["functions"].items():
        if not all(set(p) == {"name", "type"} and p["name"] and p["type"] for p in f["params"]): bad.append((name, "params"))
    for group in ("opts_structs", "data_structs"):
        for name, s in api[group].items():
            if not all(set(f) == {"name", "type", "default", "doc"} for f in s["fields"]): bad.append((name, "fields"))
    for name, e in api["enums"].items():
        if not e["values"] or any(not isinstance(v["value"], int) for v in e["values"]): bad.append((name, "values"))
    for e in api["unnamed_enums"]:
        if not e["values"] or any(not isinstance(v["value"], int) for v in e["values"]): bad.append(("unnamed", "values"))
    check("every entry has its keys, and names that resolve", not bad, bad[:20])
    check("options structs and data structs do not overlap", not set(api["opts_structs"]) & set(api["data_structs"]))

    # known entries
    button = api["calls"].get("cui_button", {})
    check("cui_button calls cui_button_ex with cui_button_opts",
          button.get("symbols") == ["cui_button_ex"] and button.get("opts_struct") == "cui_button_opts"
          and button.get("returns") == "bool" and button.get("block") is False
          and button.get("params") == [{"name": "ui", "type": "cui_ctx *"}, {"name": "label", "type": "const char *"}]
          and button.get("page") == "button" and button.get("category") == "actions", button)
    check("cui_button_ex is a function, not a call", "cui_button_ex" not in api["calls"]
          and api["functions"]["cui_button_ex"]["params"][-1] == {"name": "opts", "type": "const cui_button_opts *"})
    fields = {f["name"]: f for f in api["opts_structs"].get("cui_button_opts", {}).get("fields", [])}
    check("cui_button_opts fields", {"variant", "size", "icon", "disabled", "loading", "width"} <= set(fields)
          and "_" not in fields and fields["variant"]["type"] == "cui_button_variant"
          and fields["icon"]["type"] == "const char *", sorted(fields))
    dialog = api["calls"].get("cui_dialog", {})
    check("cui_dialog is a block of cui_dialog_begin and cui_dialog_end",
          dialog.get("block") is True and dialog.get("symbols") == ["cui_dialog_begin", "cui_dialog_end"]
          and dialog.get("opts_struct") == "cui_dialog_opts" and [p["name"] for p in dialog.get("params", [])] == ["ui", "title", "open"])
    check("cui_dialog_begin is closed by cui_dialog_end", api["calls"].get("cui_dialog_begin", {}).get("end") == "cui_dialog_end")
    check("cui_row is a block with cui_box options", api["calls"].get("cui_row", {}).get("symbols") == ["cui_row_begin", "cui_box_end"]
          and api["calls"]["cui_row"]["opts_struct"] == "cui_box")
    vec3 = api["calls"].get("cui_prop_vec3", {})
    check("cui_prop_vec3 leaves out the count its macro passes, and has it in fixed",
          [p["name"] for p in vec3.get("params", [])] == ["ui", "label", "value"]
          and vec3.get("fixed") == [{"name": "components", "value": "3"}] and vec3.get("symbols") == ["cui_prop_vec_ex"]
          and "components" in [p["name"] for p in api["functions"]["cui_prop_vec_ex"]["params"]], vec3.get("fixed"))
    check("a function call fixes nothing", all(c["fixed"] == [] for n, c in api["calls"].items() if c["symbols"] == [n]))

    # the _ex functions a macro passes named arguments to are not calls, nor the end of a block whose begin is one
    for block, begin, end in (("cui_board_item", "cui_board_item_begin_ex", "cui_board_item_end"),
                              ("cui_skeleton_group", "cui_skeleton_group_begin_ex", "cui_skeleton_group_end"),
                              ("cui_table", "cui_table_begin_ex", "cui_table_end"),
                              ("cui_veil", "cui_veil_begin_ex", "cui_veil_end")):
        check("%s is only in functions and in the block %s" % (begin, block),
              begin not in api["calls"] and end not in api["calls"] and begin in api["functions"] and end in api["functions"]
              and api["calls"].get(block, {}).get("symbols") == [begin, end] and api["calls"][block]["block"] is True)
    wrapped = {c["symbols"][0] for n, c in api["calls"].items()
               if c["symbols"] != [n] and c["opts_struct"] and c["symbols"][0].endswith("_ex")}
    check("no _ex function behind a macro is a call", not wrapped & set(api["calls"]), sorted(wrapped & set(api["calls"])))
    canvas = api["calls"].get("cui_canvas_ex", {})
    check("cui_canvas_ex, which no macro wraps, is a call that takes cui_canvas_opts as a pointer",
          canvas.get("symbols") == ["cui_canvas_ex"] and canvas.get("opts_struct") == "cui_canvas_opts"
          and canvas.get("params", [{}])[-1] == {"name": "opts", "type": "const cui_canvas_opts *"}
          and "cui_canvas_opts" in api["opts_structs"], canvas.get("opts_struct"))
    dbegin = api["calls"].get("cui_dialog_begin", {})
    check("cui_dialog_begin is a call that takes cui_dialog_opts as a pointer",
          dbegin.get("opts_struct") == "cui_dialog_opts" and dbegin.get("end") == "cui_dialog_end"
          and [p["name"] for p in dbegin.get("params", [])] == ["ui", "title", "open", "opts"], dbegin.get("opts_struct"))
    missing = [n for n, c in api["calls"].items() if c["symbols"] == [n] and not c["opts_struct"]
               and any(re.fullmatch(r"const (\w+) \*", p["type"]) and p["type"][6:-2] in api["opts_structs"] for p in c["params"])]
    check("every function call that takes an options struct names it", not missing, missing)
    check("multi-page text and text-field widgets link to their pages",
          all(api["calls"].get(n, {}).get("page") == "text" and api["calls"][n]["category"] == "basics"
              for n in ("cui_heading", "cui_secondary", "cui_link", "cui_textf"))
          and all(api["calls"].get(n, {}).get("page") == "text-field" and api["calls"][n]["category"] == "inputs"
                  for n in ("cui_input", "cui_search")),
          {n: (api["calls"].get(n, {}).get("page"), api["calls"].get(n, {}).get("category"))
           for n in ("cui_heading", "cui_secondary", "cui_link", "cui_textf", "cui_input", "cui_search")})
    check("property inspector and begin-only block widgets link to their pages",
          all(api["calls"].get(n, {}).get("page") == "property-inspector"
              for n in ("cui_inspector", "cui_inspector_begin", "cui_prop_int", "cui_prop_vec2", "cui_prop_vec3", "cui_prop_vec4"))
          and api["calls"].get("cui_accordion_begin", {}).get("page") == "accordion"
          and api["calls"].get("cui_tree_begin", {}).get("page") == "list-and-tree",
          {n: api["calls"].get(n, {}).get("page")
           for n in ("cui_inspector", "cui_inspector_begin", "cui_prop_int", "cui_prop_vec2", "cui_prop_vec3", "cui_prop_vec4",
                     "cui_accordion_begin", "cui_tree_begin")})
    check("layout containers still have no component page",
          all(api["calls"].get(n, {}).get("page") is None for n in ("cui_box", "cui_row", "cui_column", "cui_scroll", "cui_split")),
          {n: api["calls"].get(n, {}).get("page") for n in ("cui_box", "cui_row", "cui_column", "cui_scroll", "cui_split")})
    check("cui_textf is variadic", api["calls"].get("cui_textf", {}).get("variadic") is True)
    check("cui_voice_orb is deprecated", api["calls"].get("cui_voice_orb", {}).get("deprecated") is True)
    check("cui_app_desc is a data struct", "title" in [f["name"] for f in api["data_structs"].get("cui_app_desc", {}).get("fields", [])])

    # enums, in declaration order with their values
    names = {}
    for h in headers:
        for m in re.finditer(r"typedef\s+enum\s+(cui_\w+)\s*\{([^}]*)\}", flat[h]):
            names[m.group(1)] = re.findall(r"\b(CUI_\w+)\b(?!\s*\()", re.sub(r"=[^,]*", "", m.group(2)))
    got = {n: [v["name"] for v in e["values"]] for n, e in api["enums"].items()}
    check("enums: every one, constants in header order", got == names,
          [n for n in set(got) | set(names) if got.get(n) != names.get(n)])
    keys_ = api["enums"]["cui_key"]["values"]
    check("cui_key starts CUI_KEY_NONE = 0, CUI_KEY_TAB = 1 and counts up",
          keys_[0] == {"name": "CUI_KEY_NONE", "value": 0, "doc": ""} and keys_[1]["name"] == "CUI_KEY_TAB"
          and [v["value"] for v in keys_] == list(range(len(keys_))), keys_[:3])
    check("cui_mod values are bit flags", [v["value"] for v in api["enums"]["cui_mod"]["values"]] == [1, 2, 4, 8])
    check("cui_cursor is there", "CUI_CURSOR_ARROW" in [v["name"] for v in api["enums"].get("cui_cursor", {"values": []})["values"]])
    flags = {v["name"]: v["value"] for e in api["unnamed_enums"] for v in e["values"]}
    check("unnamed enums: CUI_CHANGED = 1, CUI_SUBMITTED = 2", flags.get("CUI_CHANGED") == 1 and flags.get("CUI_SUBMITTED") == 2)

    # typedefs and constants
    tds = api["typedefs"]
    paint = tds.get("cui_paint_fn", {})
    check("cui_paint_fn is a function pointer typedef",
          paint.get("kind") == "function_pointer" and paint.get("returns") == "void"
          and paint.get("declaration") == "typedef void (*cui_paint_fn)(cui_ctx *ui, cui_rect rect, void *user);"
          and paint.get("type") == "void (*)(cui_ctx *ui, cui_rect rect, void *user)"
          and [p["name"] for p in paint.get("params", [])] == ["ui", "rect", "user"], paint)
    check("cui_ctx and cui_app are opaque, cui_id is uint32_t",
          tds.get("cui_ctx", {}).get("kind") == "opaque" and tds.get("cui_app", {}).get("kind") == "opaque"
          and tds.get("cui_id", {}).get("kind") == "alias" and tds["cui_id"].get("type") == "uint32_t")
    typedef_names = {n for h in headers for n in re.findall(r"^\s*typedef\b[^;{]*?\b(\w+)\s*(?:\)\s*\([^;]*\))?;", flat[h], re.M)}
    typedef_names -= set(api["opts_structs"]) | set(api["data_structs"]) | set(api["enums"])
    check("typedefs: every typedef without a body that is not a listed struct (%d)" % len(typedef_names),
          set(tds) == typedef_names, sorted(set(tds) ^ typedef_names))
    check("typedefs and structs do not overlap", not set(tds) & (set(api["opts_structs"]) | set(api["data_structs"]) | set(api["enums"])))
    types = [p["type"] for f in list(api["functions"].values()) + [t for t in tds.values() if "params" in t] for p in f["params"]]
    types += [f["returns"] for f in api["functions"].values()]
    types += [fl["type"] for g in ("opts_structs", "data_structs") for st in api[g].values() for fl in st["fields"]]
    named = set(api["opts_structs"]) | set(api["data_structs"]) | set(api["enums"]) | set(tds)
    unknown = sorted({n for t in types for n in re.findall(r"\bcui_\w+", t)} - named)
    check("every cui_ type in a signature or field is a struct, enum or typedef", not unknown, unknown)
    defines = dict(re.findall(r"^#define\s+(CUI_[A-Z0-9_]+)\s+([0-9]+)\s*$", read("include/cui/cui.h"), re.M))
    consts = api["constants"]
    check("constants: CUI_REGEX_GROUPS and CUI_FLAG_ENVS with their values",
          consts.get("CUI_REGEX_GROUPS", {}).get("value") == int(defines["CUI_REGEX_GROUPS"])
          and consts.get("CUI_FLAG_ENVS", {}).get("value") == int(defines["CUI_FLAG_ENVS"]),
          {n: consts.get(n) for n in ("CUI_REGEX_GROUPS", "CUI_FLAG_ENVS")})
    check("constants: every integer #define in cui.h", {n: int(v) for n, v in defines.items()} == {n: c["value"] for n, c in consts.items()
                                                       if c["header"] == "include/cui/cui.h"}, sorted(set(defines) ^ set(consts)))
    check("constants leave out a macro whose value depends on the platform", "CUI_MOD_PRIMARY" not in consts)
    enum_consts = {v["name"] for e in list(api["enums"].values()) + api["unnamed_enums"] for v in e["values"]}
    bounds = {b for g in ("opts_structs", "data_structs") for st in api[g].values() for fl in st["fields"]
              for b in re.findall(r"\[\s*([A-Za-z_]\w*)\s*\]", fl["type"])}
    check("every named array bound in a struct is a constant or an enum constant (%s)" % ", ".join(sorted(bounds)),
          bounds and bounds <= set(consts) | enum_consts, sorted(bounds - set(consts) - enum_consts))

    # colors and icons
    colors = re.findall(r"^#define\s+(CUI_COLOR_\w+)", read("include/cui/cui.h"), re.M)
    check("colors: every CUI_COLOR_ macro in order", [c["name"] for c in api["colors"]] == colors)
    check("CUI_COLOR_ACCENT is the accent token", next(c for c in api["colors"] if c["name"] == "CUI_COLOR_ACCENT")["token"] == "CUI_TOKEN_ACCENT")
    icons = re.findall(r"^#define\s+(CUI_ICON_\w+)", read("include/cui/cui_icons.h"), re.M)
    check("icons: every CUI_ICON_ macro in order (%d)" % len(icons), [i["name"] for i in api["icons"]] == icons and len(icons) > 100)
    check("CUI_ICON_TRASH_2 is Lucide's trash-2", any(i["name"] == "CUI_ICON_TRASH_2" and i["lucide"] == "trash-2"
                                                         and 0xE000 <= i["codepoint"] <= 0xF8FF for i in api["icons"]))

    print("%d failed" % failures if failures else "all passed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
