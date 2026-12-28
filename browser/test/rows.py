# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
#
# rows.py > pages/rows: what Chromium makes of the pages whose boxes are to be where other browsers have them (margins, empty, flow, flexible: each of
# their cases is 200 pixels high, and nothing is to be seen of its letters). Down four lines through each case: which color for how many
# dots. check.py holds the engine to that. It takes playwright and its Chromium
import os, re, sys
from playwright.sync_api import sync_playwright

here = os.path.dirname(os.path.abspath(__file__))
AT, HIGH = (30, 130, 290, 500), 303
print("# page, case, line; then each color and how many dots of it: rows.py")
with sync_playwright() as p:
    b = p.chromium.launch()
    for page in ("margins", "empty", "flow", "flexible"):
        c = b.new_context(viewport={"width": 360, "height": 780}, device_scale_factor=1.5, is_mobile=True, has_touch=True, java_script_enabled=False)
        t = c.new_page()
        t.goto(f"file://{here}/pages/{page}.html")
        t.screenshot(path="/tmp/rows.png", full_page=True)
        from PIL import Image
        im = Image.open("/tmp/rows.png").convert("RGB")
        px = im.load()
        for k in range(len(re.findall(r"<div class=c>", open(f"{here}/pages/{page}.html").read()))):
            for x in AT:
                runs = []
                for y in range(k * HIGH, (k + 1) * HIGH):
                    v = "%x%x%x" % tuple((q + 8) // 17 for q in px[x, y])
                    if runs and runs[-1][0] == v:
                        runs[-1][1] += 1
                    else:
                        runs.append([v, 1])
                print(page, k, x, " ".join(f"{v}{n}" for v, n in runs))
    b.close()
