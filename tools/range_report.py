"""Range test report for a H.E.R.O.N log, in a plot window.

Usage (from the H.E.R.O.N folder):
    python tools/range_report.py logs/20261203_215319              opens the window
    python tools/range_report.py logs/20261203_215319 --save r.png saves a PNG instead
    python tools/range_report.py logs/20261203_215319 --text       the old table, in the terminal
Options: --tx-dbm 30 (rocket output power), --gain-db 4 (both antenna gains), --loss-db 2 (cables),
         --band-ft 200 (distance band for the medians).
Needs matplotlib for the window:  pip install matplotlib

Reads <log>_decoded.csv (rocket packets) and <log>_raw.log (ground station GPS lines).
Distance = rocket GPS (3D fix, 6+ sats) to the median ground station GPS position (falls back to the
rocket's first good fix if the ground station never got one: then start the test with the board at
the ground station). The free-space line is what an unobstructed link would give at that distance.
Noise at the receiver is estimated from weak packets as RSSI minus the signal's share (SNR); a clean
SX1262 at 250 kHz should be near -114 dBm.
"""
import argparse, csv, json, math, statistics, sys

FT_PER_M = 3.28084
SILENCE_S = 30.0              # a gap longer than this = board off / out of range, not packet loss
SF9_LIMIT_DB = -12.5           # SX1262 demodulation limit at SF9 (datasheet)
BLUE, ORANGE, BLACK = '#257de0', '#f47230', '#191919'
GRAY = '#666666'               # secondary text, grid

def haversine_m(lat1, lon1, lat2, lon2):
    r = 6371000.0
    p1, p2 = math.radians(lat1), math.radians(lat2)
    dp, dl = p2 - p1, math.radians(lon2 - lon1)
    h = math.sin(dp / 2) ** 2 + math.cos(p1) * math.cos(p2) * math.sin(dl / 2) ** 2
    return 2 * r * math.asin(math.sqrt(h))

def fspl_db(dist_m, mhz=915.0):
    return 20 * math.log10(max(dist_m, 1.0) / 1000) + 20 * math.log10(mhz) + 32.44

def find_log(stem):
    """A log stem as given, or the same log name in the other logs folder (logs/ vs dist/HERON/logs/:
    the release build writes to dist/HERON/logs). Accepts a stem with or without _decoded.csv/_raw.log."""
    import os
    for suffix in ('_decoded.csv', '_raw.log'):
        if stem.endswith(suffix):
            stem = stem[:-len(suffix)]
    if os.path.exists(stem + '_decoded.csv') or os.path.exists(stem + '_raw.log'):
        return stem
    name = os.path.basename(stem.replace('\\', '/'))
    for folder in ('logs', os.path.join('dist', 'HERON', 'logs')):
        cand = os.path.join(folder, name)
        if os.path.exists(cand + '_decoded.csv'):
            print('(found %s in %s)' % (name, folder))
            return cand
    raise SystemExit('log %s not found (looked in logs/ and dist/HERON/logs/)' % name)

def load(stem):
    stem = find_log(stem)
    rows = list(csv.DictReader(open(stem + '_decoded.csv', newline='')))
    if not rows:
        sys.exit('no packets in ' + stem + '_decoded.csv')
    gs = []
    try:
        for line in open(stem + '_raw.log', errors='ignore'):
            if '"type":"gs"' not in line:
                continue
            try:
                j = json.loads(line.split('\t', 1)[1])
            except (IndexError, ValueError):
                continue
            if j.get('fix', 0) >= 3 and j.get('sats', 0) >= 6:
                gs.append((j['lat'], j['lon']))
    except FileNotFoundError:
        pass
    good = [r for r in rows if int(r['gps_fix']) >= 3 and int(r['gps_sats']) >= 6]
    if gs:
        ref = (statistics.median(g[0] for g in gs), statistics.median(g[1] for g in gs))
        ref_src = 'ground station GPS'
    elif good:
        ref = (float(good[0]['gps_lat']), float(good[0]['gps_lon']))
        ref_src = "rocket's first GPS fix (ground station had none)"
    else:
        sys.exit('no GPS fixes with 6+ satellites on either side; can\'t measure distance')
    t0 = int(rows[0]['pc_time_ms'])
    pkts = []   # (t_s, dist_ft or None, rssi, snr)
    for r in rows:
        d = None
        if int(r['gps_fix']) >= 3 and int(r['gps_sats']) >= 6:
            d = haversine_m(ref[0], ref[1], float(r['gps_lat']), float(r['gps_lon'])) * FT_PER_M
        pkts.append(((int(r['pc_time_ms']) - t0) / 1000, d, float(r['rssi_dbm']), float(r['snr_db'])))
    return rows, pkts, ref, ref_src

def summary(rows, pkts):
    t = [p[0] for p in pkts]
    deltas = sorted(b - a for a, b in zip(t, t[1:]))
    interval = deltas[len(deltas) // 2] if deltas else 0.5
    span = t[-1] - t[0]
    gaps = [(a, b) for a, b in zip(t, t[1:]) if b - a > 3 * interval]
    # Loss counts only while the link was running: a silence longer than SILENCE_S is the board off
    # (or far out of range) and is reported on its own instead of as lost packets.
    silences = [(a, b) for a, b in zip(t, t[1:]) if b - a > SILENCE_S]
    active = span - sum(b - a for a, b in silences)
    expected = active / interval + 1 + len(silences) if interval > 0 else len(t)
    noise = [p[2] - 10 * math.log10(1 + 10 ** (p[3] / 10)) for p in pkts if p[3] < 6]
    dist = [p[1] for p in pkts if p[1] is not None]
    far = max((p for p in pkts if p[1] is not None), key=lambda p: p[1], default=None)
    return dict(n=len(pkts), span=span, lost=max(0.0, 1 - len(pkts) / expected), gaps=gaps, silences=silences,
                noise=statistics.median(noise) if len(noise) >= 10 else None,
                far=far, n_dist=len(dist))

def bands(pkts, a):
    out = []
    top = int(max(p[1] for p in pkts if p[1] is not None)) + a.band_ft
    for lo in range(0, top, a.band_ft):
        b = [p for p in pkts if p[1] is not None and lo <= p[1] < lo + a.band_ft]
        if b:
            out.append((lo, b))
    return out

def free_space(dist_ft, a):
    return a.tx_dbm + a.gain_db - a.loss_db - fspl_db(dist_ft / FT_PER_M)

def text_report(stem, rows, pkts, ref, ref_src, s, a):
    print('Log: %s  (%d packets over %.0f s, %d with a usable GPS fix)' % (stem, s['n'], s['span'], s['n_dist']))
    print('Reference point: %s  %.6f, %.6f' % (ref_src, ref[0], ref[1]))
    print('Free-space model: %.0f dBm out, %.1f dBi antennas, %.1f dB loss\n' % (a.tx_dbm, a.gain_db, a.loss_db))
    print('%-13s %5s  %8s %8s  %7s %7s  %10s %12s' % ('distance ft', 'pkts', 'RSSI med', 'worst', 'SNR med', 'worst', 'free space', 'below f.s.'))
    for lo, b in bands(pkts, a):
        fs = free_space(lo + a.band_ft / 2, a)
        med = statistics.median(p[2] for p in b)
        print('%5d-%-7d %5d  %8.1f %8.1f  %7.1f %7.1f  %10.1f %12.1f' % (
            lo, lo + a.band_ft, len(b), med, min(p[2] for p in b),
            statistics.median(p[3] for p in b), min(p[3] for p in b), fs, fs - med))
    if s['far']:
        print('\nFarthest packet: %.0f ft, RSSI %.1f dBm, SNR %.1f dB' % s['far'][1:])
    print('Packets lost while the link was up: about %.1f%%, %d link gap(s)' % (100 * s['lost'], len(s['gaps'])))
    for a0, b0 in s['silences']:
        print('Silent %.0f s (from %.0f s): board off or out of range' % (b0 - a0, a0))
    print('Noise at receiver: ' + ('median %.1f dBm (clean receiver: about -114)' % s['noise'] if s['noise'] is not None
                                   else 'too few weak packets to estimate'))

def plot_report(stem, rows, pkts, ref, ref_src, s, a):
    try:
        import matplotlib
        if a.save:
            matplotlib.use('Agg')
        import matplotlib.pyplot as plt
    except ImportError:
        print('matplotlib is not installed (pip install matplotlib); showing the table instead\n')
        return text_report(stem, rows, pkts, ref, ref_src, s, a)

    plt.rcParams.update({'font.size': 9, 'axes.edgecolor': GRAY, 'axes.labelcolor': BLACK,
                         'xtick.color': GRAY, 'ytick.color': GRAY, 'axes.spines.top': False,
                         'axes.spines.right': False, 'axes.titleweight': 'bold', 'axes.titlesize': 10})
    fig, ax = plt.subplots(2, 2, figsize=(12, 7.5))
    name = stem.replace('\\', '/').split('/')[-1]
    far = s['far']
    head = '%s   |   %d packets over %.0f s, about %.1f%% lost while linked' % (name, s['n'], s['span'], 100 * s['lost'])
    if s['silences']:
        head += ' (%d long silence%s)' % (len(s['silences']), '' if len(s['silences']) == 1 else 's')
    if far:
        head += '   |   farthest %.0f ft at %.0f dBm, SNR %+.1f dB' % (far[1], far[2], far[3])
    if s['noise'] is not None:
        head += '   |   noise %.0f dBm' % s['noise']
    fig.suptitle(head, fontsize=10, color=BLACK)
    if fig.canvas.manager is not None:
        fig.canvas.manager.set_window_title('Range report - ' + name)

    withd = [p for p in pkts if p[1] is not None]
    bs = bands(pkts, a)
    mids = [statistics.median(p[1] for p in b) for _, b in bs]   # where that band's packets actually were
    maxd = max(p[1] for p in withd) if withd else 100
    xs = [maxd * i / 100 + 1 for i in range(101)]

    # 1. RSSI vs distance
    r = ax[0][0]
    r.scatter([p[1] for p in withd], [p[2] for p in withd], s=8, color=BLUE, alpha=0.35, linewidths=0, label='packets')
    r.plot(mids, [statistics.median(p[2] for p in b) for _, b in bs], color=ORANGE, lw=2, marker='o', ms=4,
           label='median per %d ft' % a.band_ft)
    r.plot(xs, [free_space(x, a) for x in xs], color=BLACK, lw=1.2, ls='--', label='free space')
    r.set(title='Signal strength vs distance', xlabel='distance from ground station (ft)', ylabel='RSSI (dBm)')
    r.legend(frameon=False, loc='upper right')

    # 2. SNR vs distance
    q = ax[0][1]
    q.scatter([p[1] for p in withd], [p[3] for p in withd], s=8, color=BLUE, alpha=0.35, linewidths=0, label='packets')
    q.plot(mids, [statistics.median(p[3] for p in b) for _, b in bs], color=ORANGE, lw=2, marker='o', ms=4,
           label='median per %d ft' % a.band_ft)
    q.axhline(SF9_LIMIT_DB, color=BLACK, lw=1.2, ls=':', label='SF9 decode limit (%.1f dB)' % SF9_LIMIT_DB)
    q.set(title='Signal-to-noise vs distance', xlabel='distance from ground station (ft)', ylabel='SNR (dB)')
    q.legend(frameon=False, loc='lower left')

    # 3 and 4. Over time (two panels, same time axis; gaps in the link shaded)
    t = [p[0] for p in pkts]
    dpanel, rpanel = ax[1][0], ax[1][1]
    dpanel.plot([p[0] for p in withd], [p[1] for p in withd], color=BLUE, lw=1.5)
    dpanel.set(title='Distance over time', xlabel='time since start (s)', ylabel='distance (ft)')
    rpanel.scatter(t, [p[2] for p in pkts], s=6, color=BLUE, alpha=0.5, linewidths=0)
    rpanel.set(title='Signal strength over time', xlabel='time since start (s)', ylabel='RSSI (dBm)')
    for panel in (dpanel, rpanel):
        for g0, g1 in s['gaps']:
            panel.axvspan(g0, g1, color=ORANGE, alpha=0.25, lw=0)
        panel.set_xlim(t[0], t[-1])
    if s['gaps']:
        longest = max(s['gaps'], key=lambda g: g[1] - g[0])
        rpanel.annotate('no packets (longest %.1f s)' % (longest[1] - longest[0]), xy=((longest[0] + longest[1]) / 2, 1),
                        xycoords=('data', 'axes fraction'), ha='center', va='top', fontsize=8, color=BLACK)

    for x in ax.flat:
        x.grid(True, color='#e5e5e5', lw=0.6)
        x.set_axisbelow(True)
    fig.text(0.01, 0.005, 'distance from: %s   |   free space: %.0f dBm out, %.1f dBi antennas, %.1f dB cable loss'
             % (ref_src, a.tx_dbm, a.gain_db, a.loss_db), fontsize=7.5, color=GRAY)
    fig.tight_layout(rect=(0, 0.02, 1, 0.96))
    if a.save:
        fig.savefig(a.save, dpi=130)
        print('saved ' + a.save)
    else:
        plt.show()

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('log', help='log path without _decoded.csv / _raw.log')
    ap.add_argument('--tx-dbm', type=float, default=30.0)
    ap.add_argument('--gain-db', type=float, default=4.0)
    ap.add_argument('--loss-db', type=float, default=2.0)
    ap.add_argument('--band-ft', type=int, default=200)
    ap.add_argument('--text', action='store_true', help='print the table instead of opening a window')
    ap.add_argument('--save', help='save the plots to this PNG instead of opening a window')
    a = ap.parse_args()
    rows, pkts, ref, ref_src = load(a.log)
    s = summary(rows, pkts)
    (text_report if a.text else plot_report)(a.log, rows, pkts, ref, ref_src, s, a)

if __name__ == '__main__':
    main()
