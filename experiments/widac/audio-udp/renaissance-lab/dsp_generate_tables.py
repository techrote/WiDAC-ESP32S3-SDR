#!/usr/bin/env python3
"""Regenerate/verify normalized fractional-delay tables without third-party packages.
The C numerical oracle independently evaluates the continuous sinc formula.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import math
from pathlib import Path
import re
import struct

def sinc(x):
    return 1.0 if abs(x)<1e-12 else math.sin(math.pi*x)/(math.pi*x)

def table(radius):
    result=[]
    for phase in range(65):
        fraction=phase/64
        taps=[]
        for tap in range(2*radius):
            d=tap-radius+1-fraction
            taps.append(sinc(d)*sinc(d/radius) if abs(d)<radius else 0.0)
        scale=sum(taps)
        row=[math.floor(x/scale*(2**30)+0.5) for x in taps]
        row[radius-1+(1 if phase>32 else 0)]+=2**30-sum(row)
        assert sum(row)==2**30
        result.append(row)
    return result

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--verify",action="store_true")
    p.add_argument("--emit",choices=("fir8","fir16"))
    a=p.parse_args()
    source=Path(__file__).resolve().parent.parent/"protocol"/"widac_resampler.c"
    text=source.read_text(encoding="utf-8")
    rows=[]
    for radius,name in [(4,"fir_q30"),(8,"fir16_q30")]:
        expected=table(radius)
        if a.verify:
            match=re.search(r"static const int32_t "+name+r"\[65\]\["+str(2*radius)+r"\] = \{(.*?)\n\};",text,re.S)
            if not match:raise RuntimeError("Missing coefficient array: "+name)
            actual=[[int(x.strip()) for x in row.split(",")] for row in re.findall(r"\{([^{}]+)\}",match.group(1))]
            if actual!=expected:raise RuntimeError("Coefficient generation mismatch: "+name)
        raw=b"".join(struct.pack("<i",value) for row in expected for value in row)
        rows.append({"name":name,"phases":65,"taps":2*radius,"q_bits":30,"bytes":len(raw),
                     "sha256_le_int32":hashlib.sha256(raw).hexdigest(),"dc_sum":2**30})
        if a.emit==("fir8" if radius==4 else "fir16"):
            print(f"static const int32_t {name}[65][{2*radius}] = {{")
            for row in expected:print("    {"+", ".join(str(x) for x in row)+"},")
            print("};")
    if not a.emit:print(json.dumps({"test":"coefficient_table_regeneration","status":"PASS" if a.verify else "GENERATED","tables":rows}))
if __name__=="__main__":main()
