#!/usr/bin/env python3
"""Export the FM-1's loop to a .mid in one step: ask h1 for it over USB-MIDI, save the reply, convert it.

    python3 tools/h1_export.py [OUT.mid] [--port NAME] [--syx]

OUT.mid defaults to h1-loop-<date>-<time>.mid in the current folder. --syx also keeps the raw SysEx
reply next to it (OUT.syx), which tools/h1_loop_mid.py can turn into a .mid again later.

Power the FM-1 on, connect a USB data cable and close any app holding its MIDI port. The screen says
SENDING LOOP, then LOOP SENT. Needs mido and python-rtmidi (pip3 install --user mido python-rtmidi)."""
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "base", "tools"))

import h1_loop_mid  # noqa: E402
import fm1ports  # noqa: E402

HEAD = [0x7D, 0x68, 0x31]
REQUEST = HEAD + [0x4C]                          # F0 7D 68 31 4C F7: "h1" "L"


def fetch(port=None, total=60.0, idle=5.0):
    """ask for the loop; the raw frames (F0 ... F7) up to the end ('E') or giving up ('X')"""
    import mido
    try:
        inp, out, name = fm1ports.connect(port, mido=mido)
    except LookupError as e:
        sys.exit(f"h1 export: {e}")
    print(f"h1 export: asking {name} for the loop...")
    raw = bytearray()
    try:
        for m in inp.iter_pending():             # (anything already waiting is not the answer)
            pass
        out.send(mido.Message("sysex", data=REQUEST))
        start = last = time.time()
        while True:
            now = time.time()
            if now - start > total or now - last > idle:
                sys.exit("h1 export: the FM-1 stopped sending before the end (is h1 running? try again)")
            for m in inp.iter_pending():
                if m.type != "sysex" or list(m.data[:3]) != HEAD or len(m.data) < 4:
                    continue
                last = time.time()
                raw += bytes([0xF0]) + bytes(m.data) + bytes([0xF7])
                kind = chr(m.data[3])
                if kind == "X":
                    sys.exit("h1 export: the loop changed while it was sent (LOOP CHANGED); try again")
                if kind == "E":
                    return bytes(raw)
            time.sleep(0.005)
    finally:
        inp.close()
        out.close()


def main():
    args = sys.argv[1:]
    port, keep = None, False
    if "-h" in args or "--help" in args:
        sys.exit(__doc__)
    if "--port" in args:
        i = args.index("--port")
        port = args[i + 1] if i + 1 < len(args) else sys.exit("h1 export: --port needs a name")
        del args[i:i + 2]
    if "--syx" in args:
        keep = True
        args.remove("--syx")
    out = args[0] if args else time.strftime("h1-loop-%Y%m%d-%H%M%S.mid")
    raw = fetch(port)
    if keep:
        syx = out.rsplit(".", 1)[0] + ".syx"
        open(syx, "wb").write(raw)
        print(f"h1 export: raw reply -> {syx}")
    try:
        meta, loop_len, events = h1_loop_mid.read(raw)
    except ValueError as e:
        sys.exit(f"h1 export: {e}")
    if not events:
        sys.exit("h1 export: the loop is empty (record something first)")
    mid = h1_loop_mid.to_mid(meta, loop_len, events)
    open(out, "wb").write(mid)
    _, ntr, _, ons, _ = h1_loop_mid.check(mid)
    print(f"h1 export: {ons} notes, {ntr - 1} tracks, {meta[1]} BPM -> {out}")


if __name__ == "__main__":
    main()
