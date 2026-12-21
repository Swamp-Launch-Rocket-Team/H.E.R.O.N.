"""Post-flight report for a Rasalhague flight, in a plot window.

Usage (from the H.E.R.O.N folder):
    python tools/flight_report.py emmc/session_0049                          eMMC record (25 samples/s)
    python tools/flight_report.py emmc/session_0049 --ground logs/<ground>   + the radio link
    python tools/flight_report.py logs/<ground log>                          ground log only (2 samples/s)
Options: --save report.png (save instead of opening a window), --full (whole recording, not just the
flight), --text (summary only, no window).
Needs matplotlib:  pip install matplotlib

What it does
- Finds the flight from the data itself (not from the board's flight states): liftoff, burnout,
  apogee, main deployment (if there is a second deployment), touchdown.
- Marks where the board changed state (BOOST/COAST/DESCENT/LANDED), and how far each change was
  from the real event: that is the check on the automatic state detection.
- Panels: altitude (baro and GPS), vertical speed, acceleration, rotation rates, ground track, and
  either the radio link (with --ground) or the battery.

Input
- An eMMC session folder from tools/emmc_pull.py (boot_NNN_decoded.csv files, joined in order; a
  reboot in flight shows as a gap of about 1.3 s, the board's restart time).
- Or a H.E.R.O.N log (<stem>_decoded.csv): same columns, but only the 2 packets/s that came down.
Altitudes are above the pad, from the barometer (the pad level is the median before liftoff).
"""
import argparse, csv, glob, math, os, statistics, sys

FT_PER_M = 3.28084
SAMPLE_S = 0.04                  # eMMC logging interval (25 Hz)
REBOOT_GAP_S = 1.3               # board restart time after a brownout (flight_logic_test.cpp)
STATES = ['PAD', 'BOOST', 'COAST', 'DESCENT', 'LANDED']
LAUNCH_G = 3.5                   # config.h trigger_launch_accel_g
BURNOUT_G = 1.4                  # flight_logic.h BURNOUT_G
BLUE, ORANGE, BLACK, GRAY = '#257de0', '#f47230', '#191919', '#666666'

# ------------------------------------------------------------------------------------------------
# Loading
# ------------------------------------------------------------------------------------------------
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

def read_csv(path):
    return list(csv.DictReader(open(path, newline='')))

def load_emmc(folder):
    """Joins boot_NNN_decoded.csv files in order into one timeline (seconds)."""
    files = sorted(glob.glob(os.path.join(folder, 'boot_*_decoded.csv')))
    if not files:
        sys.exit('no boot_NNN_decoded.csv in %s (download it with tools/emmc_pull.py ... get N)' % folder)
    rows, offset, reboots = [], 0.0, []
    for i, f in enumerate(files):
        part = read_csv(f)
        if not part:
            continue
        if rows:
            offset = rows[-1]['t'] + REBOOT_GAP_S - float(part[0]['time_s'])
            reboots.append(rows[-1]['t'] + REBOOT_GAP_S / 2)
        for r in part:
            r['t'] = float(r['time_s']) + offset
            r['boot'] = i
        rows += part
    return rows, reboots, 'eMMC record, %d boot file(s)' % len(files)

def load_ground(stem):
    path = find_log(stem) + '_decoded.csv'
    rows = read_csv(path)
    if not rows:
        sys.exit('no packets in ' + path)
    t0 = int(rows[0]['pc_time_ms'])
    reboots, prev = [], None
    for r in rows:
        r['t'] = (int(r['pc_time_ms']) - t0) / 1000
        ts = float(r['time_s'])
        if prev is not None and ts < prev - 1:
            reboots.append(r['t'])
        prev = ts
    return rows, reboots, 'ground log (2 packets/s)'

def f(r, k):
    return float(r[k])

# ------------------------------------------------------------------------------------------------
# Signal helpers
# ------------------------------------------------------------------------------------------------
def smooth(t, y, window_s):
    """Centered moving average over window_s seconds (works on uneven sample times)."""
    out, lo, hi, acc = [], 0, 0, 0.0
    n = len(y)
    for i in range(n):
        while hi < n and t[hi] <= t[i] + window_s / 2:
            acc += y[hi]; hi += 1
        while t[lo] < t[i] - window_s / 2:
            acc -= y[lo]; lo += 1
        out.append(acc / (hi - lo))
    return out

def derivative(t, y, span_s):
    """Slope over +-span_s/2 (central difference on smoothed data)."""
    out, n, lo, hi = [], len(y), 0, 0
    for i in range(n):
        while lo < i and t[i] - t[lo] > span_s / 2:
            lo += 1
        hi = max(hi, i)
        while hi + 1 < n and t[hi + 1] - t[i] <= span_s / 2:
            hi += 1
        dt = t[hi] - t[lo]
        out.append((y[hi] - y[lo]) / dt if dt > 0 else 0.0)
    return out

def first(seq, pred, start=0):
    for i in range(start, len(seq)):
        if pred(i):
            return i
    return None

# ------------------------------------------------------------------------------------------------
# Flight analysis
# ------------------------------------------------------------------------------------------------
def analyse(rows):
    t = [r['t'] for r in rows]
    alt_raw = [f(r, 'baro_alt_m') for r in rows]
    acc = [f(r, 'accel_mag_g') for r in rows]
    dt_med = statistics.median(b - a for a, b in zip(t, t[1:])) if len(t) > 1 else SAMPLE_S
    alt_s = smooth(t, alt_raw, max(0.3, 3 * dt_med))
    vz = derivative(t, alt_s, max(0.5, 4 * dt_med))                 # m/s, up = +
    ev = {'dt': dt_med}

    i_ap = max(range(len(alt_s)), key=lambda i: alt_s[i])
    # Liftoff: the boost run (accel above 2 g) that leads to the climb to apogee
    i_climb = None
    # pad level first guess: median of the first 20 % before apogee
    pre = alt_s[:max(1, i_ap // 5)]
    pad_guess = statistics.median(pre) if pre else alt_s[0]
    for i in range(i_ap, -1, -1):
        if alt_s[i] - pad_guess < 10:
            i_climb = i
            break
    # A flight = a climb with a boost in front of it (accel above 2 g within 3 s before it); a climb of
    # 100 m+ counts even without one (a missed boost at 2 packets/s). Barometer drift while carrying
    # the board around in a ground test reached 20 m (3 Dec range test), so that alone is not a flight.
    rise = alt_s[i_ap] - pad_guess
    j = None
    if i_climb is not None:
        j = first(acc, lambda i: acc[i] > 2.0, max(0, i_climb - int(3 / dt_med)))
        if j is not None and j > i_climb + int(2 / dt_med):
            j = None
    if i_climb is None or rise < 30 or (j is None and rise < 100):
        ev['flight'] = False
        pad = statistics.median(alt_raw)
        return t, [a - pad for a in alt_raw], [a - pad for a in alt_s], vz, acc, ev
    ev['flight'] = True
    i_lift = i_climb
    if j is not None:
        i_lift = j
        while i_lift > 0 and acc[i_lift - 1] > 1.5:
            i_lift -= 1
    # Pad level: median over the 5 s before liftoff
    before = [alt_raw[i] for i in range(len(t)) if t[i_lift] - 5 <= t[i] < t[i_lift] - 0.2]
    pad = statistics.median(before) if before else pad_guess
    agl_raw = [a - pad for a in alt_raw]
    agl = [a - pad for a in alt_s]
    i_burn = first(acc, lambda i: acc[i] < BURNOUT_G, i_lift + 1)
    # Touchdown: after apogee, near the pad level and still for 3 s
    i_land = None
    for i in range(i_ap, len(t)):
        if agl[i] < 15 and abs(vz[i]) < 1.0:
            k = first(t, lambda m: t[m] >= t[i] + 3, i) or len(t) - 1
            if all(abs(vz[m]) < 1.5 for m in range(i, k + 1)):
                i_land = i
                break
    # Main deployment: a shock (above 3 g) well after apogee, before touchdown
    i_main = None
    end = i_land if i_land is not None else len(t)
    s0 = first(t, lambda i: t[i] > t[i_ap] + 3, i_ap)
    if s0 is not None:
        i_main = first(acc, lambda i: acc[i] > 3.0 and i < end, s0)
        if i_main is not None and i_main >= end:
            i_main = None

    def window_rate(a_s, b_s):
        sel = [-vz[i] for i in range(len(t)) if a_s <= t[i] <= b_s]
        return statistics.median(sel) if len(sel) >= 3 else None

    t_end = t[i_land] - 2 if i_land is not None else t[-1]
    if i_main is not None:
        ev['drogue_rate'] = window_rate(t[i_ap] + 3, t[i_main] - 1)
        ev['main_rate'] = window_rate(t[i_main] + 3, t_end)
        ev['main_agl'] = agl[i_main]
    else:
        ev['descent_rate'] = window_rate(t[i_ap] + 3, t_end)
    ev.update(lift=t[i_lift], burn=t[i_burn] if i_burn else None, apogee=t[i_ap],
              apogee_agl=agl[i_ap], main=t[i_main] if i_main is not None else None,
              land=t[i_land] if i_land is not None else None, pad=pad,
              max_up=max(vz[i_lift:i_ap + 1]) if i_ap > i_lift else max(vz),
              max_g=max(acc[i_lift:i_burn + 1]) if i_burn else max(acc),
              i_lift=i_lift, i_ap=i_ap, i_land=i_land)
    return t, agl_raw, agl, vz, acc, ev

def state_changes(rows):
    out, prev = [], None
    for r in rows:
        s = int(r['flight_state'])
        if s != prev:
            out.append((r['t'], s))
            prev = s
    return out

def ground_track(rows, ev):
    good = [r for r in rows if int(r['gps_fix']) >= 3 and int(r['gps_sats']) >= 6]
    if not good:
        return None
    lift = ev.get('lift', good[0]['t'])
    pad_pts = [r for r in good if lift - 30 <= r['t'] < lift] or good[:1]
    lat0 = statistics.median(f(r, 'gps_lat') for r in pad_pts)
    lon0 = statistics.median(f(r, 'gps_lon') for r in pad_pts)
    gps_alt0 = statistics.median(f(r, 'gps_alt_m') for r in pad_pts)
    k = math.cos(math.radians(lat0))
    pts = [(r['t'], (f(r, 'gps_lon') - lon0) * 111320 * k * FT_PER_M,
            (f(r, 'gps_lat') - lat0) * 111320 * FT_PER_M, (f(r, 'gps_alt_m') - gps_alt0) * FT_PER_M)
           for r in good]
    return pts

# ------------------------------------------------------------------------------------------------
# Report
# ------------------------------------------------------------------------------------------------
def fmt(x, unit, scale=1.0, spec='%.0f'):
    return '-' if x is None else (spec % (x * scale)) + unit

def summary_lines(ev, changes, track):
    if not ev['flight']:
        return ['No flight found (no climb of 30 m+ with a boost in front of it): showing the whole recording.'], []
    T = lambda x: None if x is None else x - ev['lift']
    lines = [
        'Apogee %s AGL at T+%.1f s   |   max climb %s   |   max %.1f g   |   burn %s' % (
            fmt(ev['apogee_agl'], ' ft', FT_PER_M), T(ev['apogee']),
            fmt(ev['max_up'], ' ft/s', FT_PER_M), ev['max_g'],
            fmt(T(ev['burn']), ' s', 1, '%.1f')),
    ]
    if ev.get('main') is not None:
        d = 'drogue %s, main %s (main at %s AGL)' % (fmt(ev['drogue_rate'], ' ft/s', FT_PER_M),
                                                    fmt(ev['main_rate'], ' ft/s', FT_PER_M),
                                                    fmt(ev['main_agl'], ' ft', FT_PER_M))
    else:
        d = 'descent %s' % fmt(ev.get('descent_rate'), ' ft/s', FT_PER_M)
    land = 'touchdown T+%.1f s' % T(ev['land']) if ev['land'] is not None else 'touchdown not in the record'
    if track and ev['land'] is not None:
        tl = min(track, key=lambda p: abs(p[0] - ev['land']))
        land += ', %.0f ft from the pad' % math.hypot(tl[1], tl[2])
    lines.append(d + '   |   ' + land)
    # State detection vs the real events
    real = {1: ev['lift'], 2: ev['burn'], 3: ev['apogee'], 4: ev['land']}
    names = {1: 'liftoff', 2: 'burnout', 3: 'apogee', 4: 'touchdown'}
    checks = []
    for s in (1, 2, 3, 4):
        hits = [tc for tc, st in changes if st == s and (real[s] is None or tc >= real[s] - 5)]
        if real[s] is None:
            continue
        if not hits:
            checks.append('%s: never' % STATES[s])
        else:
            checks.append('%s %+.2f s after %s' % (STATES[s], hits[0] - real[s], names[s]))
    return lines, checks

def report(args):
    if os.path.isdir(args.input):
        rows, reboots, source = load_emmc(args.input)
    else:
        rows, reboots, source = load_ground(args.input)
    t, agl_raw, agl, vz, acc, ev = analyse(rows)
    changes = state_changes(rows)
    track = ground_track(rows, ev)
    lines, checks = summary_lines(ev, changes, track)
    print(source + ', %d samples over %.0f s' % (len(rows), t[-1] - t[0]))
    for l in lines:
        print(l)
    if checks:
        print('State detection: ' + ';  '.join(checks))
    if reboots:
        print('Board restarts: %d' % len(reboots))
    if args.text:
        return

    ground = None
    if args.ground:
        g, _, _ = load_ground(args.ground)
        ground = align_ground(rows, g)

    try:
        import matplotlib
        if args.save:
            matplotlib.use('Agg')
        import matplotlib.pyplot as plt
    except ImportError:
        sys.exit('matplotlib is not installed: pip install matplotlib (or use --text)')

    plt.rcParams.update({'font.size': 9, 'axes.edgecolor': GRAY, 'axes.labelcolor': BLACK,
                         'xtick.color': GRAY, 'ytick.color': GRAY, 'axes.spines.top': False,
                         'axes.spines.right': False, 'axes.titleweight': 'bold', 'axes.titlesize': 10})
    fig = plt.figure(figsize=(13, 9))
    gs = fig.add_gridspec(3, 3)
    ax_alt = fig.add_subplot(gs[0, 0:2])
    ax_v = fig.add_subplot(gs[1, 0], sharex=ax_alt)
    ax_a = fig.add_subplot(gs[1, 1], sharex=ax_alt)
    ax_g = fig.add_subplot(gs[2, 0], sharex=ax_alt)
    ax_last = fig.add_subplot(gs[2, 1], sharex=ax_alt)
    ax_trk = fig.add_subplot(gs[0:2, 2])
    ax_txt = fig.add_subplot(gs[2, 2]); ax_txt.axis('off')

    t0 = ev['lift'] if ev['flight'] else t[0]
    T = [x - t0 for x in t]
    if ev['flight'] and not args.full:
        lo = -5
        hi = (ev['land'] - t0 + 10) if ev['land'] is not None else T[-1]
    else:
        lo, hi = T[0], T[-1]
    name = os.path.basename(os.path.normpath(args.input)).replace('_decoded.csv', '')
    fig.suptitle('%s   |   %s' % (name, lines[0]), fontsize=10, color=BLACK)
    if fig.canvas.manager is not None:
        fig.canvas.manager.set_window_title('Flight report - ' + name)
    xlabel = 'T+ (s from liftoff)' if ev['flight'] else 'time (s)'

    # Altitude
    ax_alt.plot(T, [a * FT_PER_M for a in agl], color=BLUE, lw=1.8, label='barometer')
    if track:
        ax_alt.plot([p[0] - t0 for p in track], [p[3] for p in track], color=ORANGE, lw=1.2, label='GPS')
    if ev['flight']:
        ax_alt.plot([ev['apogee'] - t0], [ev['apogee_agl'] * FT_PER_M], 'o', color=BLACK, ms=5, label='apogee')
    ax_alt.set(title='Altitude above the pad', ylabel='ft')
    ax_alt.legend(frameon=False, loc='upper center', ncol=3)

    # Vertical speed
    ax_v.plot(T, [v * FT_PER_M for v in vz], color=BLUE, lw=1.4, label='barometer')
    gv = [(r['t'] - t0, -f(r, 'gps_vel_down_ms') * FT_PER_M) for r in rows
          if int(r['gps_fix']) >= 3 and int(r['gps_sats']) >= 6]
    if gv:
        ax_v.plot([p[0] for p in gv], [p[1] for p in gv], color=ORANGE, lw=1.0, label='GPS')
    ax_v.axhline(0, color=GRAY, lw=0.6)
    ax_v.set(title='Vertical speed (up = +)', ylabel='ft/s')
    ax_v.legend(frameon=False, loc='upper right')

    # Acceleration
    ax_a.plot(T, acc, color=BLUE, lw=1.2)
    ax_a.axhline(LAUNCH_G, color=BLACK, lw=1, ls='--')
    ax_a.axhline(BURNOUT_G, color=BLACK, lw=1, ls=':')
    ax_a.text(1.0, LAUNCH_G, ' launch trigger %.1f g' % LAUNCH_G, transform=ax_a.get_yaxis_transform(),
              fontsize=7.5, color=BLACK, va='bottom', ha='right')
    ax_a.text(1.0, BURNOUT_G, ' burnout %.1f g' % BURNOUT_G, transform=ax_a.get_yaxis_transform(),
              fontsize=7.5, color=BLACK, va='bottom', ha='right')
    ax_a.set(title='Total acceleration', ylabel='g')

    # Rotation rates (board -X points at the nose, so X is roll)
    ax_g.plot(T, [f(r, 'gyro_x_dps') for r in rows], color=BLUE, lw=1.0, label='roll (X)')
    ax_g.plot(T, [f(r, 'gyro_y_dps') for r in rows], color=ORANGE, lw=1.0, label='Y')
    ax_g.plot(T, [f(r, 'gyro_z_dps') for r in rows], color=BLACK, lw=1.0, label='Z')
    ax_g.set(title='Rotation rates', ylabel='deg/s', xlabel=xlabel)
    ax_g.legend(frameon=False, loc='upper right', ncol=3)

    # Radio link (with --ground) or battery
    if ground:
        gt = [p[0] - t0 for p in ground]
        ax_last.scatter(gt, [p[1] for p in ground], s=8, color=BLUE, linewidths=0)
        ax_last.set(title='Radio link: signal strength of received packets', ylabel='RSSI (dBm)', xlabel=xlabel)
        got = sorted(gt)
        gaps = [(a, b) for a, b in zip(got, got[1:]) if b - a > 1.5]
        for a, b in gaps:
            ax_last.axvspan(a, b, color=ORANGE, alpha=0.25, lw=0)
    else:
        ax_last.plot(T, [f(r, 'batt_v') for r in rows], color=BLUE, lw=1.2)
        ax_last.set(title='Battery', ylabel='V', xlabel=xlabel)

    # State changes and restarts on every time panel
    for ax in (ax_alt, ax_v, ax_a, ax_g, ax_last):
        for tc, st in changes[1:]:
            ax.axvline(tc - t0, color=BLACK, lw=0.7, ls=':')
        for rb in reboots:
            ax.axvspan(rb - t0 - REBOOT_GAP_S / 2, rb - t0 + REBOOT_GAP_S / 2, color=ORANGE, alpha=0.25, lw=0)
        ax.grid(True, color='#e5e5e5', lw=0.6)
        ax.set_axisbelow(True)
    ax_alt.set_xlim(lo, hi)
    ymax = ax_alt.get_ylim()[1]
    for tc, st in changes[1:]:
        if lo <= tc - t0 <= hi:
            ax_alt.text(tc - t0, ymax, ' ' + STATES[st] if st < len(STATES) else '?', rotation=90,
                        fontsize=7.5, color=BLACK, va='top', ha='left')
    for rb in reboots:
        if lo <= rb - t0 <= hi:
            ax_alt.text(rb - t0, ymax * 0.5, ' restart', rotation=90, fontsize=7.5, color=BLACK, va='center')

    # Ground track
    if track:
        sel = [p for p in track if lo <= p[0] - t0 <= hi] or track
        ax_trk.plot([p[1] for p in sel], [p[2] for p in sel], color=BLUE, lw=1.6)
        ax_trk.plot([0], [0], marker='^', color=BLACK, ms=8, ls='none', label='pad')
        if ev['flight']:
            ap = min(track, key=lambda p: abs(p[0] - ev['apogee']))
            ax_trk.plot([ap[1]], [ap[2]], 'o', color=ORANGE, ms=7, label='apogee')
        if ev.get('land') is not None:
            ld = min(track, key=lambda p: abs(p[0] - ev['land']))
            ax_trk.plot([ld[1]], [ld[2]], 's', color=BLACK, ms=6, label='touchdown')
        ax_trk.set_aspect('equal', adjustable='datalim')
        ax_trk.set(title='Ground track (from the pad)', xlabel='east (ft)', ylabel='north (ft)')
        ax_trk.legend(frameon=False, loc='best')
        ax_trk.grid(True, color='#e5e5e5', lw=0.6)
    else:
        ax_trk.text(0.5, 0.5, 'no GPS fix with 6+ satellites', ha='center', va='center', color=GRAY)
        ax_trk.axis('off')

    # Summary text
    txt = [source] + [part for l in lines[1:] for part in l.split('   |   ')]
    if checks:
        txt += ['', 'State detection vs the real events:'] + ['  ' + c for c in checks]
    if reboots:
        txt += ['', 'Board restarts in the record: %d (shaded)' % len(reboots)]
    if ground:
        txt += ['', 'Radio: %d packets received in this window' % sum(1 for p in ground if lo <= p[0] - t0 <= hi)]
    ax_txt.text(0, 1, '\n'.join(txt), va='top', ha='left', fontsize=8.5, color=BLACK, family='monospace',
                transform=ax_txt.transAxes, wrap=True)

    fig.tight_layout(rect=(0, 0, 1, 0.96))
    if args.save:
        fig.savefig(args.save, dpi=120)
        print('saved ' + args.save)
    else:
        plt.show()

def align_ground(emmc_rows, ground_rows):
    """Ground packets -> (time on the report's timeline, rssi). A ground packet is the same sample as
    an eMMC row with the same board time and pressure; the first match in each boot sets the offset."""
    if 'pc_time_ms' in emmc_rows[0]:          # report input is itself a ground log: same timeline
        return [(r['t'], f(r, 'rssi_dbm')) for r in ground_rows]
    index = {}
    for r in emmc_rows:
        index.setdefault((r['time_s'], r['baro_pressure_hpa']), r['t'])
    out, offset, prev_ts = [], None, None
    for r in ground_rows:
        ts = float(r['time_s'])
        if prev_ts is not None and ts < prev_ts - 1:
            offset = None                       # board restarted: find the new boot's offset
        prev_ts = ts
        hit = index.get((r['time_s'], r['baro_pressure_hpa']))
        if hit is not None:
            offset = hit - ts
        if offset is not None:
            out.append((ts + offset, f(r, 'rssi_dbm')))
    if not out:
        print('note: none of the ground packets match this eMMC record (different session?)')
    return out

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('input', help='eMMC session folder (emmc/session_NNNN) or a ground log stem')
    ap.add_argument('--ground', help='ground log stem to add the radio link panel')
    ap.add_argument('--save', help='save to this PNG instead of opening a window')
    ap.add_argument('--full', action='store_true', help='show the whole recording, not just the flight')
    ap.add_argument('--text', action='store_true', help='print the summary only')
    report(ap.parse_args())

if __name__ == '__main__':
    main()
