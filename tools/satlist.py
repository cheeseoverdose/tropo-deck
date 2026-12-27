#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
#
# The amateur satellites the T-Display P4 knows, from Tropo Pi's list of them (its pi/sat_catalog.json, which says where each
# number is from and when it was read), as a table for the firmware; and the numbers its sums are checked against, from the ones
# Tropo Pi's are (its tests/sat_ref.json, and its page's own answer to whether a satellite is in sunlight).
#
#   python3 tools/satlist.py ~/tropo-pi              writes main/p4/satlist.inc
#   python3 tools/satlist.py ~/tropo-pi --ref        writes host/sat_ref.inc (needs node)
import json
import os
import subprocess
import sys

TOP = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
KINDS = {"fm": "SK_FM", "linear": "SK_LINEAR", "digi": "SK_DIGI", "sstv": "SK_SSTV", "ssdv": "SK_SSDV", "beacon": "SK_BEACON",
         "tlm": "SK_TLM", "other": "SK_OTHER"}
HEAD = """// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// Made by tools/satlist.py from %s: change that one, and make this again.
"""


def text(s):
    if not s:
        return "NULL"
    assert all(32 <= ord(c) < 127 for c in s), s
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def sats(pi):
    with open(os.path.join(pi, "pi", "sat_catalog.json"), encoding="utf-8") as f:
        c = json.load(f)
    out = [HEAD % "Tropo Pi's pi/sat_catalog.json"]
    out.append("// %s\n" % c["credit"].replace(". ", ".\n// "))
    out.append('#define SAT_LIST_AS_OF "%s"\n' % c["as_of"])
    out.append("static const sat_mode_t sat_modes[] = {")
    first, rows = 0, []
    for s in c["satellites"]:
        assert len(s["id"]) < 16 and s["tr"], s["id"]
        rows.append("\t{ %s, %s, %s, %s, %d, %d, %d }," % (text(s["id"]), text(s["full"] if s["full"] != s["id"] else ""), text(
            ", ".join(s.get("also", []))), text(s.get("note")), s["norad"] or 0, first, len(s["tr"])))
        for t in s["tr"]:
            assert len(t["id"]) < 8 and (t.get("inv") in (None, True, False)), t
            out.append("\t{ %s, %s, %s, %s, %s, %s, %d, %d, %d, %d, %d, %d, %d }," % (
                KINDS[t["kind"]], text(t["id"]), text(t["label"]), text(t.get("mode")), text(t.get("via")), text(t.get("note")),
                t.get("up") or 0, t.get("up_hi") or 0, t.get("down") or 0, t.get("down_hi") or 0, t.get("tone") or 0, t.get("arm") or 0,
                {None: -1, False: 0, True: 1}[t.get("inv")]))
        first += len(s["tr"])
    out.append("};\n\nstatic const sat_known_t sat_known[] = {")
    out += rows
    out.append("};")
    return "\n".join(out) + "\n"


SUNLIT = """
const SAT = require(process.argv[1]), ref = require(process.argv[2]), out = [];
for (const [k, [a, b]] of Object.entries(ref.sats)) { const r = SAT.tle(a, b);
  for (let i = 0; i < 40; i++) { const t = ref.t0 + i * 977.0, l = SAT.look(r, SAT.observer(...ref.places.nz), t * 1000);
    if (l) out.push([k, t, l.lit ? 1 : 0]); } }
console.log(JSON.stringify(out));"""


def ref(pi):
    path = os.path.join(pi, "tests", "sat_ref.json")
    with open(path, encoding="utf-8") as f:
        r = json.load(f)
    lit = json.loads(subprocess.run(["node", "-e", SUNLIT, os.path.join(pi, "pi", "sat.js"), path], check=True, capture_output=True,
                                    text=True).stdout)
    sat, place = list(r["sats"]), list(r["places"])
    out = [HEAD % "Tropo Pi's tests/sat_ref.json", "// " + r["about"].replace(". ", ".\n// "),
           "// 'lit' is from its page's own sums (pi/sat.js).\n"]
    out.append("static const char *const ref_sats[][3] = {")
    out += ["\t{ %s, %s, %s }," % (text(k), text(a), text(b)) for k, (a, b) in r["sats"].items()]
    out.append("};\nstatic const double ref_times[] = { %s };" % ", ".join("%g" % t for t in r["times"]))
    out.append("#define REF_T0 %.1f" % r["t0"])
    out.append("static const double ref_places[][3] = {")
    out += ["\t{ %g, %g, %g }," % tuple(r["places"][p]) for p in place]
    out.append("};\nstatic const double ref_rv[][8] = {\t// which satellite, minutes, km, km/s (all 0: it has come down)")
    for k, rows in r["rv"].items():
        for t, q in zip(r["times"], rows):
            out.append("\t{ %d, %g, %s }," % (sat.index(k), t, ", ".join("%.9f" % v for v in (q or [0] * 6))))
    out.append("};\nstatic const double ref_look[][7] = {\t// satellite, place, when; azimuth, elevation, km, km/s")
    out += ["\t{ %d, %d, %.3f, %.5f, %.5f, %.4f, %.6f }," % ((sat.index(q[0]), place.index(q[1])) + tuple(q[2:])) for q in r["look"]]
    out.append("};\nstatic const double ref_passes[][6] = {\t// satellite, place; rise, top, set, degrees")
    for k, rows in r["passes"].items():
        a, b = k.split("/")
        out += ["\t{ %d, %d, %.2f, %.2f, %.2f, %.4f }," % ((sat.index(a), place.index(b)) + tuple(q)) for q in rows]
    out.append("};\nstatic const double ref_lit[][3] = {")
    out += ["\t{ %d, %.1f, %d }," % (sat.index(k), t, v) for k, t, v in lit]
    out.append("};")
    return "\n".join(out) + "\n"


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("usage: satlist.py <a checkout of tropo-pi> [--ref]")
    name, what = ("host/sat_ref.inc", ref) if "--ref" in sys.argv else ("main/p4/satlist.inc", sats)
    data = what(sys.argv[1])
    with open(os.path.join(TOP, name), "w", encoding="utf-8") as f:
        f.write(data)
    print("%s: %d bytes" % (name, len(data)))
