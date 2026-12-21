"""Pull logs off the rocket board's eMMC over USB, decode them, and check them against a ground log.

Needs pyserial:   pip install pyserial

The rocket board must be in PAD, on battery WITH ITS ANTENNA ATTACHED (it transmits as soon as it
boots), and plugged into this PC by USB. Use the board's app COM port (the one a serial monitor
uses, not the bootloader port) and close any serial monitor on that port first.

  python tools/emmc_pull.py COM7 list                    every log file on the eMMC, with sizes
  python tools/emmc_pull.py COM7 get 12                  every boot file of session 12
  python tools/emmc_pull.py COM7 get /session_0012/boot_001.bin
  python tools/emmc_pull.py check emmc/session_0012 logs/20261203_215319

"get" writes emmc/session_NNNN/boot_NNN.bin (the raw records) and boot_NNN_decoded.csv (same
columns as the ground logs, minus pc_time_ms / rssi_dbm / snr_db). Each 192-byte line from the
board carries a CRC-32; damaged or missing lines are requested again.

"check" confirms that every packet the ground station received is in the eMMC record byte for byte,
and looks for gaps in the 25 Hz record. The file being written right now (this boot) can't be
read: power-cycle the board first, and its last session becomes readable.
"""
import base64, csv, glob, json, math, os, struct, sys, time, zlib

PACKET = struct.Struct('<IBf' 'fff' 'ffffff' 'fff' 'BB' 'dd' 'f' 'fffff' '8s')   # TelemetryPacket, config.h
assert PACKET.size == 107
STATES = ['PAD', 'BOOST', 'COAST', 'DESCENT', 'LANDED']
SAMPLE_MS = 40          # 25 Hz logging
COLUMNS = ['time_s', 'flight_state', 'state_name', 'batt_v', 'baro_pressure_hpa', 'baro_alt_m', 'baro_temp_c',
           'accel_x_g', 'accel_y_g', 'accel_z_g', 'accel_mag_g', 'gyro_x_dps', 'gyro_y_dps', 'gyro_z_dps',
           'mag_x_gauss', 'mag_y_gauss', 'mag_z_gauss', 'gps_fix', 'gps_sats', 'gps_lat', 'gps_lon', 'gps_alt_m',
           'gps_speed_ms', 'gps_vel_north_ms', 'gps_vel_east_ms', 'gps_vel_down_ms', 'gps_heading_deg', 'callsign']

# ------------------------------------------------------------------------------------------------
# Serial protocol (rocket firmware: storage.cpp listLogs / dumpLog, main.cpp TaskConfig)
# ------------------------------------------------------------------------------------------------
def open_port(name):
    import serial                                   # pip install pyserial
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = name, 115200, 0.5
    s.dtr, s.rts = True, False                      # DTR on so the board sends; RTS off so it doesn't reset
    s.open()
    time.sleep(0.5)
    s.reset_input_buffer()
    return s

def send(port, obj):
    port.write((json.dumps(obj) + '\n').encode())

def replies(port, idle_s=5.0):
    """JSON objects from the board, skipping its other output ([SENS], [LINK], boot lines).
    Gives up after idle_s with no JSON line: the board's debug lines don't count as an answer."""
    last = time.time()
    while time.time() - last < idle_s:
        raw = port.readline()
        if not raw:
            continue
        line = raw.decode('utf-8', 'replace').strip()
        if not line.startswith('{'):
            continue
        last = time.time()
        try:
            yield json.loads(line)
        except ValueError:
            yield {'type': '_garbled'}

def list_logs(port):
    send(port, {'type': 'list_logs'})
    files, current = [], ''
    for m in replies(port):
        t = m.get('type')
        if t == 'log_file':
            files.append((m['path'], int(m['bytes'])))
            if len(files) % 100 == 0:
                print('  %d files so far...' % len(files), flush=True)
        elif t == 'list_logs_done':
            current = m.get('current', '')
            return files, current
        elif t == 'list_logs_error':
            sys.exit('board refused list_logs: ' + m.get('reason', '?'))
    sys.exit('no answer to list_logs: is the new firmware flashed? right COM port (the app port)? board in PAD? serial monitor closed?')

def dump_range(port, path, offset, length, got):
    """One dump_log request. Stores every line whose CRC checks out in got[offset] = bytes."""
    send(port, {'type': 'dump_log', 'path': path, 'offset': offset, 'len': length})
    size = None
    for m in replies(port):
        t = m.get('type')
        if t == 'dump_begin' and m.get('path') == path:
            size = int(m['bytes'])
        elif t == 'dump' and size is not None:
            try:
                data = base64.b64decode(m['b'], validate=True)
                if zlib.crc32(data) == int(m['c'], 16):
                    got[int(m['o'])] = data
            except (KeyError, ValueError):
                pass
        elif t == 'dump_end' and m.get('path') == path:
            return size
        elif t == 'dump_error':
            sys.exit('board refused %s: %s' % (path, m.get('reason', '?')))
    return size

def missing_ranges(got, size):
    out, pos = [], 0
    for o in sorted(got):
        if o > pos:
            out.append((pos, o - pos))
        pos = max(pos, o + len(got[o]))
    if pos < size:
        out.append((pos, size - pos))
    return out

def download(port, path, size):
    got = {}
    t0 = time.time()
    s = dump_range(port, path, 0, 0, got)
    size = s if s is not None else size
    for attempt in range(5):
        gaps = missing_ranges(got, size)
        if not gaps:
            break
        print('  %d damaged or missing piece(s), asking again' % len(gaps))
        for off, ln in gaps:
            dump_range(port, path, off, ln, got)
    gaps = missing_ranges(got, size)
    if gaps:
        sys.exit('  gave up on %s: %d byte range(s) still missing %s' % (path, len(gaps), gaps[:5]))
    data = bytearray(size)
    for o, b in got.items():
        data[o:o + len(b)] = b
    dt = time.time() - t0
    print('  %s: %d bytes in %.1f s (%.0f KB/s)' % (path, size, dt, size / 1024 / max(dt, 1e-3)))
    return bytes(data)

# ------------------------------------------------------------------------------------------------
# Decoding and checking
# ------------------------------------------------------------------------------------------------
def records(data):
    n = len(data) // PACKET.size
    return [data[i * PACKET.size:(i + 1) * PACKET.size] for i in range(n)], len(data) % PACKET.size

def write_csv(recs, path):
    with open(path, 'w', newline='') as f:
        w = csv.writer(f)
        w.writerow(COLUMNS)
        for r in recs:
            (ts, st, batt, p, alt, temp, ax, ay, az, gx, gy, gz, mx, my, mz, fix, sats, lat, lon, galt,
             spd, vn, ve, vd, hdg, call) = PACKET.unpack(r)
            w.writerow(['%.3f' % (ts / 1000), st, STATES[st] if st < len(STATES) else '?', '%.3f' % batt,
                        '%.3f' % p, '%.3f' % alt, '%.3f' % temp, '%.3f' % ax, '%.3f' % ay, '%.3f' % az,
                        '%.3f' % math.sqrt(ax * ax + ay * ay + az * az), '%.3f' % gx, '%.3f' % gy, '%.3f' % gz,
                        '%.3f' % mx, '%.3f' % my, '%.3f' % mz, fix, sats, '%.7f' % lat, '%.7f' % lon,
                        '%.3f' % galt, '%.3f' % spd, '%.3f' % vn, '%.3f' % ve, '%.3f' % vd, '%.3f' % hdg,
                        call.split(b'\0')[0].decode('ascii', 'replace')])

def continuity(recs):
    """(samples, seconds, gaps>1 sample, samples lost, clock resets) for one boot file's records."""
    ts = [PACKET.unpack_from(r)[0] for r in recs]
    gaps = lost = resets = 0
    for a, b in zip(ts, ts[1:]):
        d = b - a
        if d < 0:
            resets += 1
        elif d > SAMPLE_MS * 1.5:
            gaps += 1
            lost += round(d / SAMPLE_MS) - 1
    secs = (ts[-1] - ts[0]) / 1000 if ts else 0
    return len(ts), secs, gaps, lost, resets

def ground_packets(stem):
    out = []
    for line in open(stem + '_raw.log', errors='ignore'):
        i = line.find('{"type":"rx"')
        if i < 0:
            continue
        try:
            h = json.loads(line[i:])['hex']
        except (ValueError, KeyError):
            continue
        if len(h) == PACKET.size * 2:
            out.append(bytes.fromhex(h))
    return out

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

def check(emmc, stem):
    stem = find_log(stem)
    bins = sorted(glob.glob(os.path.join(emmc, '*.bin'))) if os.path.isdir(emmc) else [emmc]
    if not bins:
        sys.exit('no .bin files in ' + emmc)
    have = set()
    print('eMMC record:')
    for b in bins:
        recs, extra = records(open(b, 'rb').read())
        have.update(recs)
        n, secs, gaps, lost, resets = continuity(recs)
        print('  %s: %d samples over %.1f s (%.1f/s), %d gap(s) totalling %d missing sample(s)%s%s' % (
            os.path.basename(b), n, secs, n / secs if secs else 0, gaps, lost,
            ', %d clock reset(s)' % resets if resets else '',
            ', %d stray byte(s) at the end' % extra if extra else ''))
    gp = ground_packets(stem)
    if not gp:
        sys.exit('no received packets in %s_raw.log' % stem)
    found = [p for p in gp if p in have]
    print('\nGround log %s: %d packets received' % (os.path.basename(stem), len(gp)))
    print('  %d of them (%.1f%%) are in the eMMC record byte for byte' % (len(found), 100 * len(found) / len(gp)))
    miss = [p for p in gp if p not in have]
    if miss:
        ts = [PACKET.unpack_from(p)[0] / 1000 for p in miss]
        print('  %d not found, board times %.1f-%.1f s (first few: %s)' % (
            len(miss), min(ts), max(ts), ', '.join('%.2f' % t for t in ts[:8])))
        print('  If they are all at the start or end, the ground session probably spans another eMMC'
              ' session or boot file: add it. The last ~2 s before a power cut may not be flushed.')

def main(argv):
    if len(argv) >= 3 and argv[0] == 'check':
        return check(argv[1], argv[2])
    if len(argv) < 2 or argv[1] not in ('list', 'get'):
        sys.exit(__doc__)
    port = open_port(argv[0])
    files, current = list_logs(port)
    if argv[1] == 'list':
        for p, n in files:
            print('%-30s %10d bytes  %7.1f s%s' % (p, n, n / PACKET.size * SAMPLE_MS / 1000,
                                                   '   <- being written now' if p == current else ''))
        print('%d file(s)' % len(files))
        return
    if len(argv) < 3:
        sys.exit('get what? a session number (get 12) or a path (get /session_0012/boot_001.bin)')
    want = argv[2]
    if want.isdigit():
        prefix = '/session_%04d/' % int(want)
        todo = [(p, n) for p, n in files if p.startswith(prefix)]
    else:
        todo = [(p, n) for p, n in files if p == want]
    if not todo:
        sys.exit('nothing on the eMMC matches ' + want)
    for p, n in sorted(todo):
        if p == current:
            print('  skipping %s: being written now (power-cycle the board to read it)' % p)
            continue
        data = download(port, p, n)
        out_dir = os.path.join('emmc', os.path.dirname(p).strip('/'))
        os.makedirs(out_dir, exist_ok=True)
        base = os.path.join(out_dir, os.path.splitext(os.path.basename(p))[0])
        open(base + '.bin', 'wb').write(data)
        recs, extra = records(data)
        write_csv(recs, base + '_decoded.csv')
        n_, secs, gaps, lost, resets = continuity(recs)
        print('    -> %s.bin / _decoded.csv: %d samples, %.1f s, %d gap(s), %d missing sample(s)' % (
            base, n_, secs, gaps, lost))

if __name__ == '__main__':
    main(sys.argv[1:])
