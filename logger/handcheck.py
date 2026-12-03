# Independent check of the expected/*.dlog.csv: recompute key cells from the raw fixture text with
# formulas written out here (not the C code), and compare. Run: python3 -I handcheck.py   (exit 0 = all agree)
import math, sys, os

os.chdir(os.path.dirname(os.path.abspath(__file__)))
R = 6371008.8
G = 9.80665
bad = 0


def hav(a, b):
    p1, p2 = math.radians(a[0]), math.radians(b[0])
    dp, dl = p2 - p1, math.radians(b[1] - a[1])
    h = math.sin(dp / 2) ** 2 + math.cos(p1) * math.cos(p2) * math.sin(dl / 2) ** 2
    return 2 * R * math.asin(math.sqrt(h))


def rows(path):
    out = []
    hdr = None
    for line in open(path):
        line = line.rstrip("\n")
        if line.startswith("#"):
            continue
        cells = line.split(",")
        if hdr is None:
            hdr = cells
            continue
        out.append({h: (float(c) if c else None) for h, c in zip(hdr, cells)})
    return out


def same(label, got, want, tol=1e-9):
    global bad
    ok = (got is None and want is None) or (got is not None and want is not None and abs(got - want) <= tol * max(1, abs(want)))
    if not ok:
        bad += 1
    print(f"{'ok ' if ok else 'BAD'} {label}: dlog {got} hand {want}")


def vbo_data(path):
    lines = open(path, newline="").read().replace("\r\n", "\n").split("\n")
    i = lines.index("[data]")
    return [l.split() for l in lines[i + 1:] if l.strip() and not l.startswith("[")]


for name, fix in (("vbo_basic", "fixtures/vbo_basic.vbo"),
                  ("vbo_east", "fixtures/vbo_east.vbo")):
    raw = vbo_data(fix)
    got = rows(f"expected/{name}.dlog.csv")
    t0 = None
    dist, prev = 0.0, None
    for k, (r, g) in enumerate(zip(raw, got)):
        hh, mm, ss = int(r[1][0:2]), int(r[1][2:4]), float(r[1][4:])
        t = hh * 3600 + mm * 60 + ss
        t0 = t if t0 is None else t0
        lat, lon = float(r[2]) / 60, -float(r[3]) / 60  # minutes; longitude positive west
        fix_ok = not (lat == 0 and lon == 0)
        if fix_ok:
            if prev:
                dist += hav(prev, (lat, lon))
            prev = (lat, lon)
        same(f"{name} row {k} time", g["time [s]"], round(t - t0, 3))
        same(f"{name} row {k} latitude", g["latitude [deg]"], lat if fix_ok else None)
        same(f"{name} row {k} longitude", g["longitude [deg]"], lon if fix_ok else None)
        same(f"{name} row {k} distance", g["distance [m]"], dist if fix_ok else None)
        same(f"{name} row {k} speed", g["speed [m/s]"], float(r[4]) / 3.6 if fix_ok else None)
        same(f"{name} row {k} heading", g["heading [rad]"], math.radians(float(r[5])) if fix_ok else None)
        same(f"{name} row {k} longitudinal g", g["longitudinal_accel [m/s^2]"], float(r[7]) * G)
        same(f"{name} row {k} brake bar", g["brakepress [Pa]"], float(r[9]) * 1e5)

# RaceChrono: unix time, deg, G, rpm, km/h duplicate speed
g = rows("expected/racechrono_v3.dlog.csv")
same("racechrono row 1 time", g[1]["time [s]"], 0.04)
same("racechrono row 1 lateral G", g[1]["lateral_acc [m/s^2]"], 0.30 * G)
same("racechrono row 1 rpm", g[1]["rpm [rad/s]"], 3000 * 2 * math.pi / 60)
same("racechrono row 1 speed km/h", g[1]["speed_2 [m/s]"], 36 / 3.6)
same("racechrono row 0 rpm empty", g[0]["rpm [rad/s]"], None)
same("racechrono row 2 distance", g[2]["distance [m]"], hav((40, -80), (40, -79.999995)) + hav((40, -79.999995), (40, -79.99999)))
# RaceBox: ISO time with offset, km/h, g, deg/s
g = rows("expected/racebox.dlog.csv")
same("racebox row 2 time (-04:00 offset)", g[2]["time [s]"], 0.08)
same("racebox row 2 speed", g[2]["speed [m/s]"], 37.8 / 3.6)
same("racebox row 2 gyro z", g[2]["gyroz [rad/s]"], math.radians(-90))
same("racebox row 2 gforcey", g[2]["gforcey [m/s^2]"], G)
# Rollover: 23:59:59.8 -> 00:00:00.1 is 0.3 s
g = rows("expected/vbo_rollover.dlog.csv")
same("rollover last time", g[-1]["time [s]"], 0.3)
# GPX
g = rows("expected/track_1hz.dlog.csv")
same("gpx row 2 distance", g[2]["distance [m]"], hav((40, -80), (40, -79.9998)) + hav((40, -79.9998), (40.0001, -79.9998)))

print(f"handcheck: {bad} disagreements")
sys.exit(1 if bad else 0)
