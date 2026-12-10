#!/usr/bin/env python3
"""Generates the Remix Logic catalogue, src/ogn/remix-logic-catalogue.json, without running the game.

Usage, from anywhere:
  python scripts/gen_logic_catalogue.py            # writes src/ogn/remix-logic-catalogue.json
  python scripts/gen_logic_catalogue.py --check    # exits 1 when the file is out of date or a table check fails

The output is the file the runtime writes with RTX_GRAPH_WRITE_OGN_SCHEMA=1 (src/dxvk/rtx_render/graph/
rtx_graph_catalogue_writer.cpp), which test_graph_documentation compares the golden copy against. The options come
from the same source parse as scripts/gen_rtx_options_md.py, the components from the .ogn files in
src/ogn/lightspeed.trex.logic/, so regenerate those first when a component changes. The write classes mirror
classifyOptionWrite in src/dxvk/rtx_render/graph/rtx_graph_option_write_policy.h.

It needs what gen_rtx_options_md.py needs: the include/vulkan, nrc, nrd and numos submodules.
"""

import argparse
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gen_rtx_options_md as opts  # noqa: E402

REPO_ROOT = opts.REPO_ROOT
GRAPH_DIR = os.path.join(REPO_ROOT, "src", "dxvk", "rtx_render", "graph")
OGN_DIR = os.path.join(REPO_ROOT, "src", "ogn", "lightspeed.trex.logic")
OUTPUT = os.path.join(REPO_ROOT, "src", "ogn", "remix-logic-catalogue.json")
NUMOS_SETTINGS_CPP = os.path.join(REPO_ROOT, "src", "dxvk", "rtx_render", "rtx_numos_settings.cpp")
REMIX_API_MD = os.path.join(REPO_ROOT, "docs", "RemixApi.md")
COMPONENT_PREFIX = "lightspeed.trex.logic."

FLAG_NAMES = ["NoSave", "NoReset", "UserSetting", "InvalidatesDrawcallTranslation"]
REFUSED_TYPES = {"string", "hash set", "hash vector", "virtual keys"}
BLEND_TYPES = {"float", "float2", "float3", "float4"}
STEP_TYPES = {"bool", "int", "int2"}

# The reasons of classifyOptionWrite, word for word.
REASON_TYPE = "Strings, hash sets, hash vectors and key bindings cannot be written by a graph."
REASON_NO_SAVE = "A run-time-only option. A write would land in the Derived layer and outlive the graph."
REASON_USER = "A player setting. The user and quality layers outrank graphs."
REASON_COSTLY = "Each change runs a change handler or retranslates draw calls. Avoid changing it every frame."
REASON_BLEND = "Blends over the layers below by strength."
REASON_STEP = "Applies once the strength reaches 0.5."


def js(value):
  return json.dumps(value, ensure_ascii=False)


def js_or_null(value):
  return "null" if not value else js(value)


def parse_x_entries(path):
  """Returns the string arguments of every X(...) line of an .inl table."""
  text = opts.strip_comments(opts.read_text(path))
  entries = []
  for m in re.finditer(r"^\s*X\(", text, re.M):
    args, _ = opts.scan_call(text, m.end())
    values = []
    for a in args:
      s = opts.parse_string_concat(a)
      values.append(s if s is not None else a.strip())
    entries.append(values)
  return entries


def deny_entries():
  return [(name, reason) for name, reason in parse_x_entries(os.path.join(GRAPH_DIR, "rtx_graph_option_write_deny.inl"))]


def deny_reason(name, entries):
  for entry, reason in entries:
    if entry.endswith("."):
      if len(name) > len(entry) and name.startswith(entry):
        return reason
    elif name == entry:
      return reason
  return None


def classify(row, flags, entries):
  t = row["type"]
  blends = t in BLEND_TYPES
  if t in REFUSED_TYPES or (t not in BLEND_TYPES and t not in STEP_TYPES):
    return "refused", False, REASON_TYPE
  if "NoSave" in flags:
    return "refused", blends, REASON_NO_SAVE
  if "UserSetting" in flags:
    return "refused", blends, REASON_USER
  reason = deny_reason(row["name"], entries)
  if reason:
    return "refused", blends, reason
  if row["hasOnChange"] or "InvalidatesDrawcallTranslation" in flags:
    return "costly", blends, REASON_COSTLY
  if blends:
    return "blend", True, REASON_BLEND
  return "step", False, REASON_STEP


def numos_user_setting_keys():
  text = opts.read_text(NUMOS_SETTINGS_CPP)
  m = re.search(r"kUserSettingKeys\[\]\s*=\s*\{(.*?)\};", text, re.S)
  return set(re.findall(r'"([^"]+)"', m.group(1))) if m else set()


def option_flags(row, user_keys):
  if "numosFlagsExpr" in row:
    flags = []
    if "NUMOS_SETTING_NO_SAVE" in (row["numosFlagsExpr"] or ""):
      flags.append("NoSave")
    if row["name"] in user_keys:
      flags.append("UserSetting")
    return [f for f in FLAG_NAMES if f in flags]
  expr = row.get("flagsExpr") or ""
  return [f for f in FLAG_NAMES if re.search(r"\b%s\b" % f, expr)]


def load_options():
  files = opts.load_sources()
  numos_text = opts.strip_comments(opts.read_text(opts.NUMOS_FIELDS)) if os.path.exists(opts.NUMOS_FIELDS) else ""
  sym = opts.collect_symbols(files + opts.load_extra_headers() + [(opts.NUMOS_FIELDS, numos_text)])
  options = opts.parse_rtx_options(files, sym) + opts.parse_numos_options()
  rows, errors = opts.resolve(options, sym, [])
  if errors:
    raise opts.GenError("\n".join(errors))
  # The registry keeps the first registration of a name, as in gen_rtx_options_md.render.
  by_name = {}
  for r in rows:
    by_name.setdefault(r["name"], r)
  return sorted(by_name.values(), key=lambda r: r["name"].encode("utf-8"))


def render_meta():
  out = ['  "meta": {\n', '    "schemaVersion": 1,\n', '    "componentPrefix": %s,\n' % js(COMPONENT_PREFIX),
         '    "features": {\n']
  features = parse_x_entries(os.path.join(GRAPH_DIR, "rtx_graph_features.inl"))
  for i, (name, present) in enumerate(features):
    out.append('      %s: %s%s' % (js(name), "true" if present == "true" else "false", ",\n" if i + 1 < len(features) else "\n"))
  out.append("    }\n")
  out.append("  },\n")
  return "".join(out)


def render_components():
  names = sorted((f[:-4] for f in os.listdir(OGN_DIR) if f.endswith(".ogn")),
                 key=lambda n: (COMPONENT_PREFIX + n).encode("utf-8"))
  out = ['  "components": [\n']
  for i, name in enumerate(names):
    text = opts.read_text(os.path.join(OGN_DIR, name + ".ogn")).replace("\r\n", "\n")
    lines = text.split("\n")
    if lines and lines[-1] == "":
      lines.pop()
    out.append("\n".join("    " + line for line in lines))
    out.append(",\n" if i + 1 < len(names) else "\n")
  out.append("  ],\n")
  return "".join(out)


def render_options(rows, entries, user_keys):
  out = ['  "options": [\n']
  for i, r in enumerate(rows):
    flags = option_flags(r, user_keys)
    write_class, blends, reason = classify(r, flags, entries)
    out.append(
      '    {"name": %s, "type": %s, "default": %s, "min": %s, "max": %s, "flags": [%s], "hasOnChange": %s, '
      '"environment": %s, "writeClass": %s, "blends": %s, "writeReason": %s, "description": %s}%s' % (
        js(r["name"]), js(r["type"]), js(r["default"]),
        js(r["minText"]) if r["minText"] else "null", js(r["maxText"]) if r["maxText"] else "null",
        ", ".join(js(f) for f in flags), "true" if r["hasOnChange"] else "false",
        js_or_null(r["environment"]), js(write_class), "true" if blends else "false", js(reason),
        js(r["description"]), ",\n" if i + 1 < len(rows) else "\n"))
  out.append("  ],\n")
  return "".join(out)


def render_game_values(values):
  out = ['  "gameValues": [\n']
  for i, (key, type_, meaning, reader, enabled_by) in enumerate(values):
    out.append('    {"key": %s, "type": %s, "meaning": %s, "reader": %s, "enabledBy": %s}%s' % (
      js(key), js(type_), js(meaning), js(reader), js_or_null(enabled_by), ",\n" if i + 1 < len(values) else "\n"))
  out.append("  ]\n")
  return "".join(out)


def documented_game_value_keys():
  """The __<ns> keys of the Convention namespaces table in docs/RemixApi.md, with x/y/z suffixes expanded."""
  text = opts.read_text(REMIX_API_MD)
  start = text.find("## Convention namespaces")
  end = text.find("\n## ", start + 1)
  keys = set()
  for line in text[start:end].splitlines():
    if not line.startswith("|"):
      continue
    first_cell = line.split("|")[1]
    for token in re.findall(r"`([^`]+)`", first_cell):
      if not token.startswith("__"):
        continue
      base, _, last = token.rpartition(".")
      for part in last.split("/"):
        keys.add(base + "." + part)
  return keys


def check_tables(rows, entries, values):
  problems = []
  names = [r["name"] for r in rows]
  for entry, _ in entries:
    if entry.endswith("."):
      hit = any(n.startswith(entry) and len(n) > len(entry) for n in names)
    else:
      hit = entry in names
    if not hit:
      problems.append("deny list entry %s matches no option" % entry)
  table_keys = {v[0] for v in values}
  for key in sorted(documented_game_value_keys()):
    if key not in table_keys:
      problems.append("game value %s is in docs/RemixApi.md but not in rtx_graph_game_values.inl" % key)
  return problems


def main():
  parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
  parser.add_argument("--output", default=OUTPUT)
  parser.add_argument("--check", action="store_true", help="exit 1 when the output is out of date or a table check fails")
  args = parser.parse_args()

  try:
    rows = load_options()
  except opts.GenError as e:
    print("error: %s" % e, file=sys.stderr)
    return 1
  entries = deny_entries()
  values = parse_x_entries(os.path.join(GRAPH_DIR, "rtx_graph_game_values.inl"))
  text = "{\n" + render_meta() + render_components() + render_options(rows, entries, numos_user_setting_keys()) + \
    render_game_values(values) + "}\n"

  problems = check_tables(rows, entries, values)
  for p in problems:
    print("error: " + p, file=sys.stderr)

  if args.check:
    current = opts.read_text(args.output).replace("\r\n", "\n") if os.path.exists(args.output) else ""
    if current != text:
      print("%s is out of date; run python scripts/gen_logic_catalogue.py" % args.output, file=sys.stderr)
      return 1
    return 1 if problems else 0
  with open(args.output, "w", encoding="utf-8", newline="\n") as f:
    f.write(text)
  print("wrote %s (%d options)" % (args.output, len(rows)))
  return 1 if problems else 0


if __name__ == "__main__":
  sys.exit(main())
