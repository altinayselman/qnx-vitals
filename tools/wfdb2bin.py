#!/usr/bin/env python3
"""Convert a PhysioNet MIT-BIH record (WFDB format 212 + .atr) into the files
the QNX monitor replays and the host scorer reads.

Copyright 2026 Selman Altinay
SPDX-License-Identifier: Apache-2.0

Outputs, next to the chosen output prefix:
  <rec>.ecg        binary: 32-byte header + little-endian int16 samples of the
                   first channel (MLII), in ADC units with the ADC zero removed
  <rec>.ref.csv    reference annotations: sample,symbol,aux  (beats and rhythm
                   changes, as annotated by the MIT-BIH cardiologists)

No third-party package is needed. Format notes: WFDB format 212 packs two
12-bit samples in three bytes; MIT annotation files are 16-bit words with a
6-bit type and a 10-bit time increment (SKIP/AUX/NUM/SUB/CHN pseudo codes).
"""
import os
import struct
import sys

# MIT annotation codes -> mnemonic (wfdb ecgcodes.h)
CODES = {1: "N", 2: "L", 3: "R", 4: "a", 5: "V", 6: "F", 7: "J", 8: "A", 9: "S", 10: "E",
         11: "j", 12: "/", 13: "Q", 14: "~", 16: "|", 18: "s", 19: "T", 20: "*", 21: "D",
         22: '"', 23: "=", 24: "p", 25: "B", 26: "^", 27: "t", 28: "+", 29: "u", 30: "?",
         31: "!", 32: "[", 33: "]", 34: "e", 35: "x", 36: "f", 37: "(", 38: ")", 39: "r"}

MAGIC = b"ECG1"


def read_header(path):
    with open(path, encoding="ascii") as f:
        lines = [ln.strip() for ln in f if ln.strip() and not ln.startswith("#")]
    rec, nsig, fs, nsamp = lines[0].split()[:4]
    sig = lines[1].split()
    fmt = sig[1]
    gain = float(sig[2].split("(")[0].split("/")[0])
    adczero = int(sig[4])
    if fmt != "212":
        raise SystemExit(f"unsupported format {fmt}")
    return dict(record=rec, nsig=int(nsig), fs=int(float(fs)), nsamp=int(nsamp),
                gain=gain, adczero=adczero, lead=sig[8] if len(sig) > 8 else "")


def read_212(path, nsig, nsamp):
    data = open(path, "rb").read()
    out = []
    for i in range(0, len(data) - 2, 3):
        b0, b1, b2 = data[i], data[i + 1], data[i + 2]
        s0 = b0 | ((b1 & 0x0F) << 8)
        s1 = b2 | ((b1 & 0xF0) << 4)
        out.append(s0 - 4096 if s0 > 2047 else s0)
        out.append(s1 - 4096 if s1 > 2047 else s1)
    ch0 = out[0::nsig][:nsamp]
    if len(ch0) != nsamp:
        raise SystemExit(f"expected {nsamp} samples, decoded {len(ch0)}")
    return ch0


def read_atr(path):
    data = open(path, "rb").read()
    pos, t, anns = 0, 0, []
    while pos + 1 < len(data):
        word = data[pos] | (data[pos + 1] << 8)
        pos += 2
        a, i = word >> 10, word & 0x3FF
        if a == 0 and i == 0:
            break
        if a == 59:  # SKIP: 32-bit interval, high 16 bits first
            hi = data[pos] | (data[pos + 1] << 8)
            lo = data[pos + 2] | (data[pos + 3] << 8)
            pos += 4
            iv = (hi << 16) | lo
            if iv >= 1 << 31:
                iv -= 1 << 32
            t += iv
        elif a == 63:  # AUX string for the previous annotation
            aux = data[pos:pos + i].split(b"\0")[0].decode("ascii", "replace")
            pos += i + (i & 1)
            if anns:
                anns[-1][2] = aux
        elif a in (60, 61, 62):  # NUM, SUB, CHN: not needed here
            pass
        else:
            t += i
            anns.append([t, CODES.get(a, "?%d" % a), ""])
    return anns


def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: wfdb2bin.py <raw-dir>/<record> <out-dir>")
    src, outdir = sys.argv[1], sys.argv[2]
    hdr = read_header(src + ".hea")
    samples = read_212(src + ".dat", hdr["nsig"], hdr["nsamp"])
    anns = read_atr(src + ".atr")
    os.makedirs(outdir, exist_ok=True)
    rec = hdr["record"]
    # header: magic, fs, nsamples, gain*1000 (adu per mV x1000), record id, lead name
    head = MAGIC + struct.pack("<IIi", hdr["fs"], hdr["nsamp"], int(round(hdr["gain"] * 1000)))
    head += rec.encode("ascii")[:8].ljust(8, b"\0") + hdr["lead"].encode("ascii")[:8].ljust(8, b"\0")
    assert len(head) == 32
    with open(os.path.join(outdir, rec + ".ecg"), "wb") as f:
        f.write(head)
        f.write(struct.pack("<%dh" % len(samples), *[s - hdr["adczero"] for s in samples]))
    with open(os.path.join(outdir, rec + ".ref.csv"), "w", encoding="ascii", newline="\n") as f:
        f.write("sample,symbol,aux\n")
        for t, sym, aux in anns:
            f.write(f"{t},{sym},{aux}\n")
    beats = sum(1 for _, s, _ in anns if s in "NLRBAaJSVrFejnE/fQ?")
    print(f"{rec}: fs={hdr['fs']} n={hdr['nsamp']} ({hdr['nsamp'] / hdr['fs'] / 60:.1f} min) "
          f"lead={hdr['lead']} gain={hdr['gain']} annotations={len(anns)} beats={beats}")


if __name__ == "__main__":
    main()
