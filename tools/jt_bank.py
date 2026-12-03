#!/usr/bin/env python3
# =============================================================================
# jt_bank.py — talk to the JT-8000's 64 performance slots from the laptop
# =============================================================================
# Patch-store Phase 2 bench tool (Kris 30 Nov 2026).  Speaks the slot protocol
# (src/core/JtXfer.h: M-vance's JP-8080 transfer + the JT area) over the
# Teensy's USB MIDI port, so the firmware can be tested before the editors
# (plugin Phase 3, library page Phase 4) exist.
#
#   python tools/jt_bank.py ports                 list MIDI ports
#   python tools/jt_bank.py ident                 who is there (Device Inquiry)
#   python tools/jt_bank.py names                 the 64 slot names
#   python tools/jt_bank.py send BANK.syx         write a bank / programs (M-vance .syx)
#   python tools/jt_bank.py dump OUT.syx          read all 64 back as a bank file
#   python tools/jt_bank.py select N              Program Change to slot N (1..64)
#   python tools/jt_bank.py store N [NAME]        store what plays into slot N
#   python tools/jt_bank.py compare A.syx B.syx   byte-compare two bank files
#
# Options: --port TEXT (part of the port name, default "Teensy"), --channel C
# (Program Change channel, default 1).  Needs:  pip install mido python-rtmidi
# =============================================================================
import argparse
import sys
import time

GAP_S = 0.035          # between messages sent: the device holds one at a time
QUIET_S = 3.0          # a read has ended when nothing came for this long


def rsum(b):
    return (128 - (sum(b) % 128)) % 128


def rq1(a, size):
    body = list(a) + list(size)
    return [0x41, 0x10, 0x00, 0x06, 0x11] + body + [rsum(body)]


def dt1(a, data):
    body = list(a) + list(data)
    return [0x41, 0x10, 0x00, 0x06, 0x12] + body + [rsum(body)]


def messages(raw):
    """Split a .syx file into SysEx bodies (F0 / F7 removed)."""
    out, i = [], 0
    while True:
        s = raw.find(b'\xF0', i)
        if s < 0:
            return out
        e = raw.find(b'\xF7', s)
        if e < 0:
            return out
        out.append(list(raw[s + 1:e]))
        i = e + 1


def open_ports(mido, want):
    ins = [n for n in mido.get_input_names() if want.lower() in n.lower()]
    outs = [n for n in mido.get_output_names() if want.lower() in n.lower()]
    if not ins or not outs:
        sys.exit("no MIDI port matching '%s' (try: jt_bank.py ports)" % want)
    return mido.open_input(ins[0]), mido.open_output(outs[0])


def collect(inp, first_s=5.0):
    """SysEx bodies until the line goes quiet."""
    got, last = [], time.time()
    deadline = last + first_s
    while True:
        m = inp.poll()
        if m is None:
            now = time.time()
            if (got and now - last > QUIET_S) or (not got and now > deadline):
                return got
            time.sleep(0.002)
            continue
        if m.type == 'sysex':
            got.append(list(m.data))
            last = time.time()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('cmd')
    ap.add_argument('args', nargs='*')
    ap.add_argument('--port', default='Teensy')
    ap.add_argument('--channel', type=int, default=1)
    o = ap.parse_args()

    try:
        import mido
    except ImportError:
        sys.exit("needs:  pip install mido python-rtmidi")

    if o.cmd == 'compare':
        a, b = (open(f, 'rb').read() for f in o.args[:2])
        if a == b:
            print("identical (%d bytes)" % len(a))
        else:
            n = next((k for k in range(min(len(a), len(b))) if a[k] != b[k]), min(len(a), len(b)))
            print("DIFFERENT: %d vs %d bytes, first difference at byte %d" % (len(a), len(b), n))
        return
    if o.cmd == 'ports':
        print("in: ", mido.get_input_names())
        print("out:", mido.get_output_names())
        return

    inp, out = open_ports(mido, o.port)
    while inp.poll() is not None:
        pass                                            # drop anything queued

    if o.cmd == 'ident':
        out.send(mido.Message('sysex', data=[0x7E, 0x7F, 0x06, 0x01]))
        r = collect(inp, 1.5)
        for d in r:
            if len(d) >= 13 and d[0] == 0x7E and d[3] == 0x02:
                print("manufacturer %02X  family %s  member %s  version %d.%d.%d"
                      % (d[4], bytes(d[5:7]).decode(), bytes(d[7:9]).decode(), d[9], d[10], d[11]))
                return
        sys.exit("no answer")

    if o.cmd == 'names':
        out.send(mido.Message('sysex', data=rq1([3, 0, 0, 0], [0, 64, 0, 0x14])))
        for d in collect(inp):
            if len(d) >= 29 and d[4] == 0x12 and d[5] == 3 and d[7] == 0:
                print("%2d  %s" % (d[6] + 1, bytes(d[9:25]).decode('ascii', 'replace').rstrip()))
        return

    if o.cmd == 'send':
        ms = messages(open(o.args[0], 'rb').read())
        for k, d in enumerate(ms):
            out.send(mido.Message('sysex', data=d))
            time.sleep(GAP_S)
            print("\rsent %d / %d" % (k + 1, len(ms)), end='')
        print("\ndone: the Teensy writes them to flash once nothing is playing")
        return

    if o.cmd == 'dump':
        out.send(mido.Message('sysex', data=rq1([3, 0, 0, 0], [0, 64, 0, 0])))
        r = collect(inp)
        with open(o.args[0], 'wb') as f:
            for d in r:
                f.write(bytes([0xF0] + d + [0xF7]))
        print("%d messages (%d programs) -> %s" % (len(r), len(r) // 4, o.args[0]))
        return

    if o.cmd == 'select':
        n = int(o.args[0])
        out.send(mido.Message('program_change', channel=o.channel - 1, program=n - 1))
        print("Program Change %d on channel %d" % (n - 1, o.channel))
        return

    if o.cmd == 'store':
        n = int(o.args[0])
        data = [1]
        if len(o.args) > 1:
            name = o.args[1][:16].ljust(16)
            data += [ord(c) if 32 <= ord(c) <= 125 else 32 for c in name]
        out.send(mido.Message('sysex', data=dt1([3, n - 1, 0x7F, 0], data)))
        print("stored what plays into slot %d" % n)
        return

    sys.exit("unknown command: " + o.cmd)


if __name__ == '__main__':
    main()
