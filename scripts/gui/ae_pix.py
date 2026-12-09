#!/usr/bin/env python3
"""Find the graph panel's playhead in a raw screenshot crop, and follow it.

Why the playhead: it is the panel's only feature whose frame is known - the current frame - so
"the camera held the point under the cursor" and "a pan moved the content by the drag" are both
readable from its column. It is found by its COLOUR rather than looked for by shape: the column
with the most pixels of one colour, over the plot's rows. The colour is learned at runtime
(probe_graph_anchor.sh's pan pair) so no theme constant is baked in, and it is compared exactly:
the playhead is drawn un-antialiased in theme::Graph::selected(), which is what makes an exact
match possible at all.

Raw crops: `magick shot.png -crop WxH+X+Y +repage -depth 8 rgb:file` (see probe_graph_anchor.sh).

  ae_pix.py moved <rawA> <rawB> <w> <h> <min-count>
      The colour that tops a column in BOTH shots at a DIFFERENT column - the playhead, which
      moved - printed as "xA xB r g b". Static artwork columns stay at their own x and are
      excluded; "none" means nothing moved, or the feature is out of view.

  ae_pix.py line <raw> <w> <h> <r> <g> <b> <min-count>
      The column holding the most pixels of that colour, printed as "x count"; "none" when the
      colour tops no column.

  ae_pix.py profile <rawA> <rawB> <w> <h> <cx> <cy> <min-delta> [max-r]
      The RADIAL profile of the difference between two shots around (cx,cy): one "r count"
      line per integer radius, r <= max-r (default 200). A pixel counts when its largest
      per-channel difference reaches min-delta, so a cursor drawn at one state and absent in
      the other reads as ink at exactly the radius it is drawn at. The brush ring's TWO radii
      (footprint and hard core) are what the caller compares, so the answer is a profile of
      DISTANCES rather than a colour: the ring is alpha-blended over artwork and has no one
      colour to look for.

  ae_pix.py mark <rawA> <rawB> <w> <h> <cx> <cy> <min-delta> <reach>
      The SHAPE of the pointer: the difference between a screenshot taken with the X cursor
      drawn and one without, counted in eight directions from the hotspot (cx,cy):
      "left right up down ul ur dl dr total". An arrow has ink down and right of its tip and
      none up or left; a crosshair has ink on both sides of the hotspot in both axes.

  ae_pix.py blob <rawA> <rawB> <w> <h> <min-delta>
      The one BLOB the two shots differ by, when there is exactly one: its pixel count, its
      bounding box and its centroid, as "count x0 y0 x1 y1 cx cy" (x1/y1 INCLUSIVE). A crop
      that holds one object (a brush disc, a readout) and nothing else that changed answers
      WHERE that object is, which is how a "the ring stayed centred" claim is measured instead
      of eyeballed. "none" when nothing in the crop changed. The centroid is pixel-weighted, so
      a translucent disc's soft rim counts less than its core - the centre of mass is the disc's
      centre whatever its falloff.
"""
import sys


def load(path, w, h):
    with open(path, "rb") as fh:
        data = fh.read()
    if len(data) < w * h * 3:
        sys.exit(f"{path}: {len(data)} bytes is short of {w}x{h}x3")
    return data


def modal_columns(data, w, h, min_count):
    """Per column: its most common colour and that colour's count, when the count is enough."""
    out = []
    for x in range(w):
        tally = {}
        for y in range(h):
            i = (y * w + x) * 3
            c = (data[i], data[i + 1], data[i + 2])
            tally[c] = tally.get(c, 0) + 1
        c, n = max(tally.items(), key=lambda kv: kv[1])
        if n >= min_count:
            out.append((n, c, x))
    return out


def main():
    argv = sys.argv[1:]
    if not argv:
        sys.exit(__doc__)
    mode = argv[0]

    if mode == "line":
        # line <raw> <w> <h> <r> <g> <b> <min-count>
        if len(argv) != 8:
            sys.exit(__doc__)
        data = load(argv[1], int(argv[2]), int(argv[3]))
        w, h = int(argv[2]), int(argv[3])
        want = (int(argv[4]), int(argv[5]), int(argv[6]))
        cols = [(n, x) for n, c, x in modal_columns(data, w, h, int(argv[7])) if c == want]
        print(f"{max(cols)[1]} {max(cols)[0]}" if cols else "none")
        return

    if mode == "moved":
        # moved <rawA> <rawB> <w> <h> <min-count>
        if len(argv) != 6:
            sys.exit(__doc__)
        w, h, need = int(argv[3]), int(argv[4]), int(argv[5])
        a = modal_columns(load(argv[1], w, h), w, h, need)
        b = modal_columns(load(argv[2], w, h), w, h, need)

        # A candidate colour has to top EXACTLY ONE column in each shot: the playhead is one
        # line of its own colour, while the artwork and the docks are flat - their colours top
        # many columns at once, in both shots. Saturation excludes the grey chrome and background
        # even when they happen to be single columns.
        def unique(cols):
            counts = {}
            best = {}
            for n, c, x in cols:
                counts[c] = counts.get(c, 0) + 1
                if c not in best or n > best[c][0]:
                    best[c] = (n, x)
            return {c: v for c, v in best.items() if counts[c] == 1}

        ua = unique(a)
        ub = unique(b)
        pairs = []
        for c in set(ua) & set(ub):
            if c[0] == c[1] == c[2] or max(c) - min(c) < 30:
                continue  # grey: chrome, background, text
            na, xa = ua[c]
            nb, xb = ub[c]
            if xa != xb:
                pairs.append((min(na, nb), c, xa, xb))
        if not pairs:
            print("none")
            return
        _n, c, xa, xb = max(pairs)
        print(f"{xa} {xb} {c[0]} {c[1]} {c[2]}")
        return

    if mode == "profile":
        # profile <rawA> <rawB> <w> <h> <cx> <cy> <min-delta> [max-r]
        if len(argv) not in (8, 9):
            sys.exit(__doc__)
        w, h = int(argv[3]), int(argv[4])
        cx, cy = float(argv[5]), float(argv[6])
        need = int(argv[7])
        max_r = int(argv[8]) if len(argv) == 9 else 200
        a = load(argv[1], w, h)
        b = load(argv[2], w, h)
        bins = [0] * (max_r + 1)
        for y in range(h):
            for x in range(w):
                i = (y * w + x) * 3
                d = max(abs(a[i] - b[i]), abs(a[i + 1] - b[i + 1]), abs(a[i + 2] - b[i + 2]))
                if d < need:
                    continue
                r = int(round(((x + 0.5 - cx) ** 2 + (y + 0.5 - cy) ** 2) ** 0.5))
                if r <= max_r:
                    bins[r] += 1
        for r, n in enumerate(bins):
            if n:
                print(f"{r} {n}")
        return

    if mode == "blob":
        # blob <rawA> <rawB> <w> <h> <min-delta>
        if len(argv) != 6:
            sys.exit(__doc__)
        w, h, need = int(argv[3]), int(argv[4]), int(argv[5])
        a = load(argv[1], w, h)
        b = load(argv[2], w, h)
        n = 0
        sx = sy = 0.0
        x0, y0, x1, y1 = w, h, -1, -1
        for y in range(h):
            for x in range(w):
                i = (y * w + x) * 3
                d = max(abs(a[i] - b[i]), abs(a[i + 1] - b[i + 1]), abs(a[i + 2] - b[i + 2]))
                if d < need:
                    continue
                n += 1
                sx += x + 0.5
                sy += y + 0.5
                x0, x1 = min(x0, x), max(x1, x)
                y0, y1 = min(y0, y), max(y1, y)
        if n == 0:
            print("none")
            return
        print(f"{n} {x0} {y0} {x1} {y1} {sx / n:.1f} {sy / n:.1f}")
        return

    if mode == "mark":
        # mark <rawA> <rawB> <w> <h> <cx> <cy> <min-delta> <reach>
        if len(argv) != 9:
            sys.exit(__doc__)
        w, h = int(argv[3]), int(argv[4])
        cx, cy = float(argv[5]), float(argv[6])
        need = int(argv[7])
        reach = float(argv[8])
        a = load(argv[1], w, h)
        b = load(argv[2], w, h)
        # Eight directions, each a 60-degree wedge (the diagonals are narrower so the four
        # axes keep their own pixels: a plus-shaped glyph must not read as diagonal ink).
        tally = {"left": 0, "right": 0, "up": 0, "down": 0,
                 "ul": 0, "ur": 0, "dl": 0, "dr": 0}
        x0, x1 = max(0, int(cx - reach)), min(w, int(cx + reach) + 1)
        y0, y1 = max(0, int(cy - reach)), min(h, int(cy + reach) + 1)
        for y in range(y0, y1):
            for x in range(x0, x1):
                i = (y * w + x) * 3
                d = max(abs(a[i] - b[i]), abs(a[i + 1] - b[i + 1]), abs(a[i + 2] - b[i + 2]))
                if d < need:
                    continue
                dx = x + 0.5 - cx
                dy = y + 0.5 - cy
                if dx * dx + dy * dy > reach * reach:
                    continue
                if abs(dx) >= 2.0 * abs(dy):
                    tally["left" if dx < 0 else "right"] += 1
                elif abs(dy) >= 2.0 * abs(dx):
                    tally["up" if dy < 0 else "down"] += 1
                else:
                    key = ("u" if dy < 0 else "d") + ("l" if dx < 0 else "r")
                    tally[key] += 1
        total = sum(tally.values())
        print(" ".join(str(tally[k]) for k in
                       ("left", "right", "up", "down", "ul", "ur", "dl", "dr")) + f" {total}")
        return

    sys.exit(__doc__)


main()
