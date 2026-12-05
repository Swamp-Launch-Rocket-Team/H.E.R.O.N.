"""Range test report for a H.E.R.O.N log.

Usage (from the H.E.R.O.N folder):
    python tools/range_report.py logs/20261119_022707 [--tx-dbm 30] [--gain-db 4] [--loss-db 2]

Reads <log>_decoded.csv (rocket packets) and <log>_raw.log (ground station GPS lines).
Distance = rocket GPS (3D fix, 6+ sats) to the median ground station GPS position
(falls back to the rocket's first good fix if the ground station never got one).
For each 200 ft band: packets, median / worst RSSI and SNR, the free-space RSSI
expected at that distance, and how far below free space the link was.
Noise at the receiver is estimated from weak packets as RSSI minus signal share
(SNR); a clean SX1262 at 250 kHz should be near -114 dBm.
"""
import argparse, csv, json, math, statistics, sys

FT_PER_M = 3.28084

def haversine_m(lat1, lon1, lat2, lon2):
    r = 6371000.0
    p1, p2 = math.radians(lat1), math.radians(lat2)
    dp, dl = p2 - p1, math.radians(lon2 - lon1)
    h = math.sin(dp / 2) ** 2 + math.cos(p1) * math.cos(p2) * math.sin(dl / 2) ** 2
    return 2 * r * math.asin(math.sqrt(h))

def fspl_db(dist_m, mhz=915.0):
    return 20 * math.log10(max(dist_m, 1.0) / 1000) + 20 * math.log10(mhz) + 32.44

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("log", help="log path without _decoded.csv / _raw.log")
    ap.add_argument("--tx-dbm", type=float, default=30.0, help="rocket output power (default 30)")
    ap.add_argument("--gain-db", type=float, default=4.0, help="both antenna gains added, dBi (default 2+2)")
    ap.add_argument("--loss-db", type=float, default=2.0, help="cable/connector loss, dB (default 2)")
    ap.add_argument("--band-ft", type=int, default=200)
    a = ap.parse_args()

    rows = list(csv.DictReader(open(a.log + "_decoded.csv", newline="")))
    if not rows:
        sys.exit("no packets in " + a.log + "_decoded.csv")

    gs = []
    try:
        for line in open(a.log + "_raw.log", errors="ignore"):
            if '"type":"gs"' not in line:
                continue
            try:
                j = json.loads(line.split("\t", 1)[1])
            except (IndexError, ValueError):
                continue
            if j.get("fix", 0) >= 3 and j.get("sats", 0) >= 6:
                gs.append((j["lat"], j["lon"]))
    except FileNotFoundError:
        pass

    good = [r for r in rows if int(r["gps_fix"]) >= 3 and int(r["gps_sats"]) >= 6]
    if gs:
        ref = (statistics.median(g[0] for g in gs), statistics.median(g[1] for g in gs))
        ref_src = "ground station GPS (median of %d fixes)" % len(gs)
    elif good:
        ref = (float(good[0]["gps_lat"]), float(good[0]["gps_lon"]))
        ref_src = "rocket's first good GPS fix (ground station had no fix)"
    else:
        sys.exit("no GPS fixes with 6+ satellites on either side; can't measure distance")

    pts = []
    for r in good:
        d_m = haversine_m(ref[0], ref[1], float(r["gps_lat"]), float(r["gps_lon"]))
        pts.append((d_m * FT_PER_M, float(r["rssi_dbm"]), float(r["snr_db"])))

    span_s = (int(rows[-1]["pc_time_ms"]) - int(rows[0]["pc_time_ms"])) / 1000
    print("Log: %s  (%d packets over %.0f s, %d with a usable GPS fix)" % (a.log, len(rows), span_s, len(pts)))
    print("Reference point: %s  %.6f, %.6f" % (ref_src, ref[0], ref[1]))
    print("Free-space model: %.0f dBm out, %.1f dBi antennas, %.1f dB loss\n" % (a.tx_dbm, a.gain_db, a.loss_db))
    print("%-13s %5s  %8s %8s  %7s %7s  %10s %12s" % ("distance ft", "pkts", "RSSI med", "worst", "SNR med", "worst", "free space", "below f.s."))
    top = int(max(p[0] for p in pts)) + a.band_ft
    for lo in range(0, top, a.band_ft):
        b = [p for p in pts if lo <= p[0] < lo + a.band_ft]
        if not b:
            continue
        mid_m = (lo + a.band_ft / 2) / FT_PER_M
        fs = a.tx_dbm + a.gain_db - a.loss_db - fspl_db(mid_m)
        rssi_med = statistics.median(p[1] for p in b)
        print("%5d-%-7d %5d  %8.1f %8.1f  %7.1f %7.1f  %10.1f %12.1f" % (
            lo, lo + a.band_ft, len(b), rssi_med, min(p[1] for p in b),
            statistics.median(p[2] for p in b), min(p[2] for p in b), fs, fs - rssi_med))

    far = max(pts, key=lambda p: p[0])
    print("\nFarthest packet: %.0f ft, RSSI %.1f dBm, SNR %.1f dB" % far)

    noise = [p[1] - 10 * math.log10(1 + 10 ** (p[2] / 10)) for p in pts if p[2] < 6]
    noise += [float(r["rssi_dbm"]) - 10 * math.log10(1 + 10 ** (float(r["snr_db"]) / 10))
              for r in rows if float(r["snr_db"]) < 6 and r not in good]
    if len(noise) >= 10:
        print("Noise at receiver (from %d weak packets): median %.1f dBm  (clean receiver: about -114)"
              % (len(noise), statistics.median(noise)))
    else:
        print("Noise at receiver: too few weak packets to estimate (need SNR below +6 dB)")

if __name__ == "__main__":
    main()
