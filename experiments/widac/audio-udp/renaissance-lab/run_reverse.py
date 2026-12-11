#!/usr/bin/env python3
"""Compile actual reverse firmware core and two-lane ownership/fault fixtures."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile

HERE=Path(__file__).resolve().parent
ROOT=HERE.parent
def run(command):
    r=subprocess.run([str(x) for x in command],capture_output=True,text=True,timeout=180)
    if r.returncode:
        raise RuntimeError(f"{command}: exit {r.returncode}\n{r.stdout}\n{r.stderr}")
    return r.stdout
def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--output",type=Path,required=True)
    p.add_argument("--sanitize",action="store_true")
    a=p.parse_args()
    cc=os.environ.get("CC","gcc")
    flags=["-std=c11","-O2","-Wall","-Wextra","-Werror","-I",str(ROOT/"protocol"),"-I",str(ROOT/"firmware/main")]
    if a.sanitize: flags += ["-fsanitize=address,undefined","-fno-omit-frame-pointer","-fno-sanitize-recover=all"]
    sources=[ROOT/"firmware/main/widac_reverse_core.c",ROOT/"protocol/widac_frame_ring.c",
             ROOT/"protocol/widac_wire.c",ROOT/"protocol/widac_jitter.c",
             ROOT/"protocol/widac_adaptive_playout.c",HERE/"reverse_core_test.c"]
    with tempfile.TemporaryDirectory(prefix="widac-reverse-") as directory:
        exe=Path(directory)/("reverse.exe" if os.name=="nt" else "reverse")
        run([cc,*flags,*sources,"-lm","-o",exe])
        result=run([exe])
        records=[json.loads(line.split(" ",1)[1]) for line in result.splitlines() if line.startswith("REVERSE_")]
        adapter=Path(directory)/("reverse-adapter.exe" if os.name=="nt" else "reverse-adapter")
        adapter_sources=[HERE/"reverse_adapter_test.c",*sources[:-1]]
        run([cc,*flags,"-I",HERE/"reverse-stubs",*adapter_sources,"-lm","-o",adapter])
        adapter_result=run([adapter])
        records += [json.loads(line.split(" ",1)[1]) for line in adapter_result.splitlines() if line.startswith("REVERSE_")]
        result += adapter_result
        sources += [HERE/"reverse_adapter_test.c",ROOT/"firmware/main/widac_reverse_audio.c",ROOT/"firmware/main/widac_reverse_audio.h",ROOT/"firmware/main/widac_reverse_core.h"] + sorted((HERE/"reverse-stubs").rglob("*.h"))
        receipt={"schema":"widac-reverse-core-host-v1","physical_execution":False,
                 "full_duplex_qualified":False,"compiler":run([cc,"--version"]).splitlines()[0],
                 "source_sha256":{str(x.relative_to(ROOT)):sha(x) for x in sources},
                 "executable_sha256":sha(exe),"adapter_executable_sha256":sha(adapter),"flags":flags,"records":records,"scenario_names":{"0":"nominal_activation","1":"faults_and_lifecycle","2":"independent_clocks_timestamp_and_sequence_wrap","3":"early_active_no_consumer_250ms_stress"},
                 "limits":["Serialized independent lanes; actual radio contention not represented.",
                           "250ms source prewarm then RX activation reset; full capture priming zeros retained. Scenario3 preserves early-active/no-consumer saturation stress.",
                           "FIFO and FreeRTOS target behavior require separate adapter fixture and physical evaluation."]}
    a.output.parent.mkdir(parents=True,exist_ok=True)
    a.output.write_text(json.dumps(receipt,indent=2)+"\n",encoding="utf-8")
    print(result,end="")
    print(json.dumps({"output":str(a.output),"records":len(records),"physical_execution":False}))
if __name__=="__main__":
    main()
