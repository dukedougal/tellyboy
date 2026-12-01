#!/usr/bin/env python3
"""
gen_geometry.py — the view geometry of maze8bit, computed here, shipped as ROM quadrilaterals.

THE MODEL. The viewer moves between cell centres and cardinal facings, but BETWEEN those states it
follows a baked path: a walk is WALK_STATES frames from one cell centre to the next; a turn is
TURN_STATES frames that swing a quarter turn. Every frame is a fixed (position, heading), so the
picture at that frame is a fixed set of screen shapes — the lattice-locked idea, extended from four
headings to every heading the walker ever holds.

WHAT A PANEL IS. One face of one wall block: the cell as an offset (dx, dz) from the cell the
manoeuvre STARTED in, in that facing's frame, plus which of the block's four faces it is. It is
drawn when that cell is a wall and the cell across that face is open — two map lookups, at any
heading. Faces pointing away from the eye are dropped here, not on the device.

WHY QUADRILATERALS, AND WHY THIS IS THE WHOLE TRICK. A wall is a vertical plane and the camera has
no roll, so a face projects to a quad with two VERTICAL edges and straight top and bottom edges.
Six bytes: left and right column, and the top and bottom row at each. The previous version stored a
span per row per panel — about 108 bytes each — which was affordable for four straight-ahead
sub-steps and nothing else: baking the headings a turn passes through would have come to roughly
57 KB, more flash than the part has. At six bytes it is a couple of KB, and the device walks the
edges across the columns instead of reading a table.

AND ONLY THE NEAREST WALL IS EVER VISIBLE IN A COLUMN. Every wall is one cell tall and the eye sits
at half height, so a farther wall's extent on a column lies strictly inside a nearer one's. The
whole picture is therefore 160 columns of (top, bottom, shade), which is what the device builds by
walking the panels far to near.

SHADING IS A FIXED LIGHT, NOT A DISTANCE RAMP. A face's shade comes from its WORLD orientation, its
distance, and the parity of its world cell: orientation separates two faces of the same block,
parity separates two faces of the same orientation side by side, distance is the depth cue. Because
all three are world properties the shade does not change when the viewer turns, so a wall cannot
flicker as a manoeuvre ends — which a per-view graph colouring could not promise.
"""
import math, os

COLUMNS, PICTURE_W, PICTURE_H = 160, 320, 200
CENTRE_X, CENTRE_Y = PICTURE_W / 2.0, PICTURE_H / 2.0
F_X = 160.0          # px: the near face of the adjacent cell spans the full width
F_Y = 90.0           # px: ...and 90 % of the height, so a black floor and ceiling always remain
WALL_HALF = 0.5
Z_NEAR = 0.08        # nearer than this is behind the eye for drawing purposes

WALK_STATES = 8      # frames from one cell centre to the next
TURN_STATES = 12     # frames in a quarter turn: more than a walk, so a turn is slower
TURN_LEAD  = 0.35    # fraction of the approach walked straight before the heading starts to move
DEPTH_MAX  = 6       # cells of map considered in any direction
VIEW_MARGIN = 1      # an extra ring, because a turning view sweeps sideways

SHADE_ORIENT = [11, 5, 11, 5]   # by face direction 0=+z 1=+x 2=-z 3=-x; opposite faces are never
                                # both visible, so two values carry all four
SHADE_DEPTH_STEP = 1
SHADE_PARITY = 0                # chosen by the search in emit()
SHADE_MIN, SHADE_MAX = 1, 12    # 0 is the background; a wall must never reach it

FACE_DX = [0, 1, 0, -1]
FACE_DZ = [1, 0, -1, 0]

def col_of(x_px):  return (CENTRE_X + x_px) / 2.0
def row_of(y_px):  return CENTRE_Y - y_px

class State:
    """one baked frame: where the eye is and which way it looks, in the frame of the cell and
       facing the manoeuvre started from (+z forward, +x right)"""
    def __init__(self, x, z, yaw):
        self.x, self.z, self.yaw = x, z, yaw
        self.cos, self.sin = math.cos(yaw), math.sin(yaw)
    def view(self, wx, wz):
        ox, oz = wx - self.x, wz - self.z
        return ox * self.cos - oz * self.sin, ox * self.sin + oz * self.cos

class Panel:
    def __init__(self, dx, dz, face):
        self.dx, self.dz, self.face = dx, dz, face
        self.name = f"C{dx:+d}{dz:+d}F{face}"
        # THE CELL'S CENTRE IS (dx, dz), NOT (dx + 0.5, dz + 0.5). The eye walks from (0, 0) to
        # (0, 1), so cell (0, 0) must be centred on the eye's start — with the half-cell offset the
        # eye stood on its own cell's CORNER. Looking straight ahead that is nearly symmetric and
        # the picture looked plausible; at ninety degrees it was half a cell sideways and wrong.
        cx, cz = float(dx), float(dz)
        nx, nz = FACE_DX[face], FACE_DZ[face]
        self.nx, self.nz = nx, nz
        px, pz = -nz, nx
        self.ax, self.az = cx + 0.5*nx - 0.5*px, cz + 0.5*nz - 0.5*pz
        self.bx, self.bz = cx + 0.5*nx + 0.5*px, cz + 0.5*nz + 0.5*pz
        self.parity = (dx + dz) & 1
    def quad(self, st):
        mx, mz = (self.ax+self.bx)/2.0, (self.az+self.bz)/2.0
        if (st.x-mx)*self.nx + (st.z-mz)*self.nz <= 0.0: return None      # back face
        pa, pb = st.view(self.ax, self.az), st.view(self.bx, self.bz)
        if pa[1] < Z_NEAR and pb[1] < Z_NEAR: return None
        if pa[1] < Z_NEAR or pb[1] < Z_NEAR:
            near, far = (pa, pb) if pa[1] < pb[1] else (pb, pa)
            t = (Z_NEAR - near[1]) / (far[1] - near[1])
            clip = (near[0] + t*(far[0]-near[0]), Z_NEAR)
            pa, pb = (clip, far) if pa[1] < pb[1] else (far, clip)
        ca, cb = col_of(F_X*pa[0]/pa[1]), col_of(F_X*pb[0]/pb[1])
        ha, hb = F_Y*WALL_HALF/pa[1], F_Y*WALL_HALF/pb[1]
        if cb < ca: ca, cb, ha, hb = cb, ca, hb, ha
        if cb <= 0 or ca >= COLUMNS or cb - ca < 0.5: return None
        return (ca, cb, row_of(ha), row_of(-ha), row_of(hb), row_of(-hb))
    def distance(self, st):
        mx, mz = (self.ax+self.bx)/2.0, (self.az+self.bz)/2.0
        return math.hypot(mx-st.x, mz-st.z)

def walk_states():
    return [State(0.0, t/WALK_STATES, 0.0) for t in range(WALK_STATES)]
def turn_states(sign):
    """THE ANTICIPATORY TURN: the eye walks a whole cell forward while its heading swings a quarter
       turn, the swing held off until TURN_LEAD of the way, so the corner is entered already looking
       into it. It ends at the next cell centre on the new heading — a walk state of that heading."""
    out=[]
    for i in range(TURN_STATES):
        t = i/TURN_STATES
        u = 0.0 if t <= TURN_LEAD else (t-TURN_LEAD)/(1.0-TURN_LEAD)
        u = u*u*(3.0-2.0*u)                       # ease in and out: no corner in the motion itself
        out.append(State(0.0, t, sign*u*math.pi/2.0))
    return out
def pivot_states(sign):
    """a quarter turn on the spot, for looking back the way the walker came"""
    out=[]
    for i in range(TURN_STATES):
        u = i/TURN_STATES; u = u*u*(3.0-2.0*u)
        out.append(State(0.0, 0.0, sign*u*math.pi/2.0))
    return out

FAMILIES = [("WALK", walk_states()), ("TURN_L", turn_states(-1)), ("TURN_R", turn_states(+1)),
            ("PIVOT_L", pivot_states(-1)), ("PIVOT_R", pivot_states(+1))]

def candidate_panels():
    r = DEPTH_MAX + VIEW_MARGIN
    return [Panel(dx, dz, f) for dz in range(-VIEW_MARGIN, DEPTH_MAX+1)
            for dx in range(-r, r+1) for f in range(4)
            if abs(dx) + abs(dz) <= DEPTH_MAX + VIEW_MARGIN]

def family_panels(states):
    kept=[]
    for p in candidate_panels():
        quads=[p.quad(st) for st in states]
        if any(q for q in quads): kept.append((p, quads))
    return kept

def baked_depth(panel, st):
    """THE DEPTH THAT GOES IN THE HEADER, measured at EACH frame and stored with that frame's quad.
    Baking it once per manoeuvre was cheaper by a byte and wrong to look at: every wall then
    brightened by a step at the same instant, the moment the walker crossed a cell boundary, which
    is a full-screen pulse once a cell. Per frame, each wall steps when its own distance crosses,
    and the eye reads it as approach rather than as a flash."""
    # WHOLE CELLS BEYOND THE CLOSEST A FACE CAN EVER BE, which is half a cell — standing at a cell
    # centre beside a wall. Rounding the raw distance instead put the step exactly at the cell
    # boundary for the wall straight ahead (0.625 rounds to 1, 0.5 rounds to 0), so every wall in
    # view changed shade on the same frame the walker crossed into the next cell: a full-screen
    # pulse once a cell. Measured from the half-cell floor, a wall steps when its own distance
    # passes a whole cell, which falls in the middle of a manoeuvre and at a different moment for
    # each wall.
    return max(0, min(DEPTH_MAX, int(math.floor(panel.distance(st) - 0.5 + 1e-6))))

def shade_of(panel, st, parity_step):
    s = SHADE_ORIENT[panel.face] - SHADE_DEPTH_STEP*baked_depth(panel, st) + parity_step*panel.parity
    return max(SHADE_MIN, min(SHADE_MAX, s))

def column_description(panels, si, st):
    """what the device builds: nearest wall per column, as (owner, top, bottom)"""
    order = sorted(range(len(panels)), key=lambda i: -panels[i][0].distance(st))
    owner=[None]*COLUMNS; top=[0.0]*COLUMNS; bot=[0.0]*COLUMNS
    for i in order:
        q = panels[i][1][si]
        if not q: continue
        ca, cb, tl, bl, tr, br = q
        c0, c1 = max(0, int(round(ca))), min(COLUMNS, int(round(cb)))
        if c1 <= c0: continue
        span = cb-ca if cb>ca else 1.0
        for c in range(c0, c1):
            f = (c+0.5-ca)/span
            owner[c]=i; top[c]=tl+(tr-tl)*f; bot[c]=bl+(br-bl)*f
    return owner, top, bot

def adjacency_violations(parity_step):
    """Adjacency measured on the FINISHED picture: two panels are neighbours where their visible
       columns sit side by side and their row extents overlap."""
    bad=0; touching=0
    for _, states in FAMILIES:
        panels = family_panels(states)
        for si, st in enumerate(states):
            owner, top, bot = column_description(panels, si, st)
            _ = st
            for c in range(COLUMNS-1):
                a, b = owner[c], owner[c+1]
                if a is None or b is None or a==b: continue
                if not (top[c] < bot[c+1] and top[c+1] < bot[c]): continue
                touching += 1
                if shade_of(panels[a][0], st, parity_step) == shade_of(panels[b][0], st, parity_step):
                    bad += 1
    return touching, bad

def emit(path):
    global SHADE_PARITY
    best=None
    # 2 FIRST, AND 0 LAST. The check draws every panel, so a nearer one can hide a pair that would
    # touch in a sparser real scene; a non-zero parity term costs nothing when it also scores zero
    # and covers the cases the check cannot enumerate. Zero is kept only as a fallback.
    for ps in (2, 3, 4, 0):
        touching, bad = adjacency_violations(ps)
        print(f"  parity step {ps}: {touching} touching column pairs, {bad} share a shade")
        if best is None or bad < best[1]: best=(ps, bad, touching)
    SHADE_PARITY, bad, touching = best
    print(f"chosen parity step {SHADE_PARITY}: {bad} of {touching} touching pairs share a shade")
    out=["/* maze8bit_geometry.h — GENERATED by gen_geometry.py; do not edit. See that file. */",
         "#ifndef MAZE8BIT_GEOMETRY_H","#define MAZE8BIT_GEOMETRY_H","#include <stdint.h>",
         f"#define GEOM_COLUMNS      {COLUMNS}u", f"#define GEOM_ROWS         {PICTURE_H}u",
         f"#define GEOM_DEPTH_MAX    {DEPTH_MAX}u",
         f"#define GEOM_WALK_STATES  {WALK_STATES}u", f"#define GEOM_TURN_STATES  {TURN_STATES}u",
         f"#define GEOM_SHADE_PARITY {SHADE_PARITY}u",
         f"#define GEOM_SHADE_DEPTH_STEP {SHADE_DEPTH_STEP}u",
         f"#define GEOM_SHADE_MIN    {SHADE_MIN}u", f"#define GEOM_SHADE_MAX    {SHADE_MAX}u",
         "static __code const uint8_t geom_shade_orient[4] = { "+", ".join(f"{v}u" for v in SHADE_ORIENT)+" };","",
         "/* A PANEL: which cell (dx right, dz forward of the manoeuvre's start), which face, and its",
         " * cell parity — what separates two faces of the same orientation side by side. */",
         "typedef struct { int8_t dx, dz; uint8_t face, parity; } geom_panel_t;",
         "/* A QUAD: the panel's shape at one frame, and its distance at that frame (the depth cue,",
         " * per frame so a wall does not step brightness in lockstep with every other wall).",
         " * first == 255 means the panel is not drawn at this frame. */",
         "typedef struct { uint8_t first, last, top_first, bot_first, top_last, bot_last, depth; } geom_quad_t;",
         "#define COLUMNS_CHECK 160", ""]
    # ---- the sky ----
    # A STAR IS AT INFINITY, so translation moves it not at all and only the HEADING does. Its
    # screen column is therefore a function of (heading + the azimuth that column looks along), and
    # nothing else — no position, no depth, no parallax. Two small tables carry the whole thing:
    # the azimuth each column looks along, and the heading at each frame of each manoeuvre.
    out.append("/* THE AZIMUTH EACH COLUMN LOOKS ALONG, in 256ths of a turn, relative to straight")
    out.append(" * ahead. It is an arctangent, not a linear ramp: the projection spreads the middle")
    out.append(" * of the screen over fewer degrees than the edges, and a linear approximation would")
    out.append(" * slide the stars against the walls as the view turned. 160 signed bytes. */")
    out.append("static __code const int8_t geom_azimuth_of_column[COLUMNS_CHECK] = {")
    az=[int(round(math.degrees(math.atan2((c + 0.5 - COLUMNS/2.0) * (PICTURE_W/COLUMNS), F_X)) * 256.0 / 360.0))
        for c in range(COLUMNS)]
    for i in range(0, COLUMNS, 16):
        out.append("  " + ", ".join(f"{v}" for v in az[i:i+16]) + ",")
    out.append("};")
    out.append("")
    # ...and the inverse, which is what a world-anchored sky object needs: it knows its absolute
    # azimuth and has to find its column, once per frame, rather than every column having to ask
    # what azimuth it looks along. The screen's ninety degrees covers 65 azimuth steps and every
    # one of them has at least two columns, so the inverse has no holes; the FIRST column looking
    # along each step is the one chosen, so a star lands on the same column the forward table would
    # have given it.
    lo, hi = min(az), max(az)
    inverse = [az.index(a) for a in range(lo, hi + 1)]
    out.append("/* THE COLUMN THAT LOOKS ALONG EACH AZIMUTH — the inverse of the table above,")
    out.append(" * indexed by (azimuth - GEOM_AZIMUTH_MIN). Outside this range the azimuth is off")
    out.append(" * screen, which is how a sky object knows it has left the view. */")
    out.append(f"#define GEOM_AZIMUTH_MIN  ({lo})")
    out.append(f"#define GEOM_AZIMUTH_MAX  ({hi})")
    out.append(f"#define GEOM_AZIMUTH_SPAN {hi - lo + 1}u")
    out.append("static __code const uint8_t geom_column_of_azimuth[GEOM_AZIMUTH_SPAN] = {")
    for i in range(0, len(inverse), 16):
        out.append("  " + ", ".join(f"{v}u" for v in inverse[i:i+16]) + ",")
    out.append("};")
    out.append("")
    fams=[]
    for name, states in FAMILIES:
        panels = family_panels(states); fams.append((name, states, panels))
        low=name.lower()
        out.append(f"#define GEOM_{name}_PANELS {len(panels)}u")
        out.append(f"static __code const geom_panel_t geom_{low}_panel[{len(panels)}] = {{")
        for p,_ in panels:
            out.append(f"  {{ {p.dx}, {p.dz}, {p.face}u, {p.parity}u }},  /* {p.name} */")
        out.append("};")
        # the heading at each frame, in 256ths of a turn, measured from the manoeuvre's start
        out.append(f"static __code const uint8_t geom_{low}_yaw[{len(states)}] = {{ "
                   + ", ".join(f"{int(round(st.yaw * 256.0 / (2*math.pi))) & 0xFF}u" for st in states) + " };")
        out.append(f"static __code const geom_quad_t geom_{low}_quad[{len(states)}][{len(panels)}] = {{")
        for si in range(len(states)):
            row=[]
            for pn,quads in panels:
                q=quads[si]
                if not q: row.append("{255,0,0,0,0,0,0}"); continue
                ca,cb,tl,bl,tr,br=q
                cl=lambda v: max(0, min(PICTURE_H-1, int(round(v))))
                c0,c1=max(0,int(round(ca))), min(COLUMNS,int(round(cb)))
                if c1<=c0: row.append("{255,0,0,0,0,0,0}"); continue
                row.append("{%d,%d,%d,%d,%d,%d,%d}"%(c0,c1,cl(tl),cl(bl),cl(tr),cl(br),
                                                     baked_depth(pn, states[si])))
            out.append("  { "+",".join(row)+" },")
        out.append("};"); out.append("")
    out.append("#endif")
    open(path,"w").write("\n".join(out)+"\n")
    total=0
    for name, states, panels in fams:
        b=len(panels)*4 + len(states)*len(panels)*7; total+=b
        print(f"  {name:8s} {len(panels):4d} panels x {len(states):2d} states = {b:6d} bytes")
    print(f"geometry total {total} bytes")

if __name__ == "__main__":
    emit(os.path.join(os.path.dirname(os.path.abspath(__file__)), "maze8bit_geometry.h"))
