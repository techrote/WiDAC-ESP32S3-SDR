#!/usr/bin/env python3
"""Independent analytic spectral reference and auditions of the actual C kernels.
Auditions are synthetic, not board recordings or physical acceptance evidence.
"""
from __future__ import annotations
import argparse
import ctypes as C
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import wave
import numpy as np

FS=48000
NAMES=["linear_q32_round","cubic_catmull_rom_q20","fir8_lanczos4_q30","fir16_lanczos8_q30"]

def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()

def wav(path,pcm):
    pcm=np.asarray(pcm,dtype="<i2")
    with wave.open(str(path),"wb") as w:
        w.setparams((2,2,FS,len(pcm),"NONE","not compressed"));w.writeframes(pcm.tobytes())

def pcm(x):
    return np.ascontiguousarray(np.clip(np.rint(x),-32768,32767),dtype=np.int16)

def pointer(x,t):
    return x.ctypes.data_as(C.POINTER(t))

def render(lib,x,n,ppm,kind,phase=0x55555555):
    x=np.ascontiguousarray(x,dtype=np.int16);out=np.empty((n,2),dtype=np.int16)
    clipped=lib.widac_dsp_probe_resample(pointer(x,C.c_int16),len(x),pointer(out,C.c_int16),n,ppm,kind,phase)
    if clipped==2**32-1:raise ValueError("invalid C probe request")
    return out,int(clipped)

def db(x):
    return float(20*np.log10(max(float(x),1e-15)))

def spectrum(lib):
    rows=[];n=65536;phase=0x55555555
    for ppm in [-900,900]:
        step=2**32+int(2**32*ppm/1_000_000)
        position=(phase+np.arange(n,dtype=np.float64)*step)/2**32
        count=int(position[-1])+9
        for frequency in [80,997,6001,12001,16001,20003,22003]:
            indices=np.arange(count,dtype=np.float64)
            angle=2*np.pi*frequency*indices/FS
            source=pcm(np.column_stack((12000*np.sin(angle),12000*np.cos(angle))))
            truth=np.column_stack((12000*np.sin(2*np.pi*frequency*position/FS),
                                   12000*np.cos(2*np.pi*frequency*position/FS)))
            # Remove endpoint extension from the quality population.
            sl=slice(16,n-16);truth=truth[sl];pos=position[sl]
            basis=np.column_stack((np.sin(2*np.pi*frequency*pos/FS),
                                   np.cos(2*np.pi*frequency*pos/FS),np.ones(len(pos))))
            for kind in range(len(NAMES)):
                rendered,clips=render(lib,source,n,ppm,kind,phase)
                actual=rendered[sl].astype(np.float64)
                coefficients=np.linalg.lstsq(basis,actual,rcond=None)[0]
                fitted=basis@coefficients
                gain=np.hypot(coefficients[0],coefficients[1])/12000
                normalized_error=np.sqrt(np.mean((actual-truth)**2))/np.sqrt(np.mean(truth**2))
                residual=np.sqrt(np.mean((actual-fitted)**2))/np.sqrt(np.mean(fitted**2))
                # Hann-windowed residual exposes the dominant out-of-tone spur.
                # It combines images/modulation, quantization and distortion; it
                # is deliberately not relabelled as a pure THD measurement.
                window=np.hanning(len(actual))
                residual_fft=np.abs(np.fft.rfft((actual-fitted)*window[:,None],axis=0))*2/window.sum()
                residual_fft[0]=0
                peak_index=np.argmax(residual_fft,axis=0)
                peak_amplitude=residual_fft[peak_index,np.arange(2)]
                peak_frequency=np.fft.rfftfreq(len(actual),1/FS)[peak_index]
                fundamental_amplitude=np.hypot(coefficients[0],coefficients[1])
                rows.append({"kernel":NAMES[kind],"frequency_hz":frequency,"ratio_ppm":ppm,
                    "gain_db_left":db(gain[0]),"gain_db_right":db(gain[1]),
                    "ideal_signal_relative_rmse":float(normalized_error),
                    "ideal_signal_error_db":db(normalized_error),
                    "fitted_tone_residual_db":db(residual),"clipped_samples":clips,
                    "dominant_residual_hz_left":float(peak_frequency[0]),
                    "dominant_residual_hz_right":float(peak_frequency[1]),
                    "dominant_residual_dbc_left":db(peak_amplitude[0]/fundamental_amplitude[0]),
                    "dominant_residual_dbc_right":db(peak_amplitude[1]/fundamental_amplitude[1]),
                    "phase_quadrature_error_rad":float(np.angle(complex(coefficients[0,0],coefficients[1,0]))-
                        np.angle(complex(coefficients[1,1],-coefficients[0,1])))})
    return rows

def stimuli():
    t=np.arange(4*FS,dtype=float)/FS
    envelope=(0.55+0.45*np.sin(2*np.pi*0.7*t)**2)
    left=envelope*(7000*np.sin(2*np.pi*220*t)+4200*np.sin(2*np.pi*329.63*t)+2200*np.sin(2*np.pi*440*t)+1200*np.sin(2*np.pi*660*t))
    right=envelope*(6500*np.sin(2*np.pi*261.63*t)+3800*np.sin(2*np.pi*392*t)+2000*np.sin(2*np.pi*523.25*t))
    music=pcm(np.column_stack((left,right)))
    phase=2*np.pi*(60*t+0.5*(21000-60)/4*t*t)
    sweep=pcm(np.column_stack((12000*np.sin(phase),12000*np.cos(phase))))
    gate=(t%0.4)<0.07
    transient=pcm(np.column_stack((gate*12000*np.sin(2*np.pi*1300*t),gate*10000*np.sin(2*np.pi*4700*t))))
    impulse=np.zeros((4*FS,2),dtype=np.int16)
    for start in [FS//2,FS,2*FS,3*FS]:
        impulse[start,0]=28000;impulse[start+1,1]=-28000
    frequency=np.where((np.arange(len(t))//72)%2,9000.,997.)
    rapidly_changing_phase=2*np.pi*np.cumsum(frequency)/FS
    changing=pcm(np.column_stack((12000*np.sin(rapidly_changing_phase),10000*np.cos(rapidly_changing_phase))))
    return {"music_stereo":music,"sweep_stereo":sweep,"transients_stereo":transient,
            "impulses_stereo":impulse,"frequency_switch_stereo":changing}

def auditions(lib,out):
    signals=stimuli()
    text="Wireless audio should remain clear while independent clocks slowly drift. Short interruptions are counted even when recovery makes them less distracting."
    speech={"status":"NOT_GENERATED","reason":"No usable offline speech synthesizer","attempts":[]}
    ffmpeg=shutil.which("ffmpeg")
    if ffmpeg:
        speech_path=out/"synthetic_speech_source.wav"
        cmd=[ffmpeg,"-hide_banner","-loglevel","error","-f","lavfi","-i",f"flite=text={text}:voice=slt",
             "-ar",str(FS),"-ac","2","-c:a","pcm_s16le",str(speech_path)]
        result=subprocess.run(cmd,capture_output=True,text=True)
        if result.returncode==0:
            with wave.open(str(speech_path),"rb") as w:
                assert w.getnchannels()==2 and w.getsampwidth()==2 and w.getframerate()==FS
                signals["speech_stereo"]=np.frombuffer(w.readframes(w.getnframes()),dtype="<i2").reshape(-1,2).copy()
            version=subprocess.run([ffmpeg,"-version"],capture_output=True,text=True).stdout.splitlines()[0]
            speech={"status":"GENERATED","generator":"ffmpeg flite voice=slt","version":version,
                "generator_sha256":sha(ffmpeg),"text":text,"source_sha256":sha(speech_path)}
        else:
            speech["attempts"].append({"generator":"ffmpeg flite","error":result.stderr[-1000:]})
    if speech["status"]!="GENERATED":
        synthesizer=shutil.which("espeak-ng") or shutil.which("espeak")
        if synthesizer:
            native=out/"synthetic_speech_native.wav"
            result=subprocess.run([synthesizer,"-v","en-gb","-s","155","-w",str(native),text],
                                  capture_output=True,text=True)
            if result.returncode==0:
                with wave.open(str(native),"rb") as w:
                    assert w.getsampwidth()==2
                    rate=w.getframerate();channels=w.getnchannels()
                    samples=np.frombuffer(w.readframes(w.getnframes()),dtype="<i2").reshape(-1,channels).astype(float)
                mono=samples.mean(axis=1)
                # Fixture preparation only. The evaluated resamplers remain C.
                coordinates=np.arange(int(len(mono)*FS/rate),dtype=float)*rate/FS
                converted=np.interp(coordinates,np.arange(len(mono)),mono)
                signals["speech_stereo"]=pcm(np.column_stack((converted,converted)))
                speech_path=out/"synthetic_speech_source.wav";wav(speech_path,signals["speech_stereo"])
                version=subprocess.run([synthesizer,"--version"],capture_output=True,text=True).stdout.strip()
                speech={"status":"GENERATED","generator":Path(synthesizer).name+" voice=en-gb speed=155",
                    "version":version,"generator_sha256":sha(synthesizer),"text":text,
                    "native_sample_rate":rate,"native_sha256":sha(native),
                    "fixture_conversion":"independent NumPy linear interpolation to48kHz, mono copied to stereo",
                    "source_sha256":sha(speech_path)}
            else:
                speech["attempts"].append({"generator":Path(synthesizer).name,"error":result.stderr[-1000:]})
    entries=[]
    for name,source in signals.items():
        source_path=out/f"{name}_source.wav";wav(source_path,source)
        for kind in range(len(NAMES)):
            rendered,clips=render(lib,source,int((len(source)-8)/1.0009),900,kind)
            path=out/f"{name}_{NAMES[kind]}.wav";wav(path,rendered)
            entries.append({"file":path.name,"kind":"resampler_audition","input":source_path.name,
                "kernel":NAMES[kind],"ratio_ppm":900,"clipped_samples":clips,"sha256":sha(path)})
        available=np.ones(len(source),dtype=np.uint8);intervals=[]
        for start,length in [(FS,48),(2*FS,240),(3*FS,1440)]:
            if start+length<=len(source):
                available[start:start+length]=0;intervals.append({"start_frame":start,"frames":length})
        zero=source.copy();zero[available==0]=0
        wav(out/f"{name}_hard_zero.wav",zero)
        edges=np.array([i["start_frame"] for i in intervals]+[i["start_frame"]+i["frames"] for i in intervals])
        def edge(a):
            return int(np.max(np.abs(a[edges].astype(np.int32)-a[edges-1].astype(np.int32)))) if len(edges) else 0
        def edge_error(a,indices=edges):
            if not len(indices):return 0
            actual=a[indices].astype(np.int32)-a[indices-1].astype(np.int32)
            reference=source[indices].astype(np.int32)-source[indices-1].astype(np.int32)
            return int(np.max(np.abs(actual-reference)))
        for mode,label in [(0,"ar2_reference"),(1,"hold_fade"),(2,"guarded_ar2")]:
            recovered=np.empty_like(source);counts=np.zeros(9,dtype=np.uint64)
            lib.widac_dsp_probe_recovery_mode(pointer(source,C.c_int16),pointer(available,C.c_uint8),
                pointer(recovered,C.c_int16),len(source),mode,pointer(counts,C.c_uint64))
            assert int(counts[0])==int(np.count_nonzero(available==0))
            assert counts[0]==counts[1]+counts[2]
            suffix="recovered" if mode==0 else f"recovered_{label}"
            recovered_name=f"{name}_{suffix}.wav";wav(out/recovered_name,recovered)
            per_gap=[]
            for interval in intervals:
                start=interval["start_frame"];end=start+interval["frames"]
                truth=source[start:end].astype(float);got=recovered[start:end].astype(float)
                resume=source[end:end+48].astype(float);actual_resume=recovered[end:end+48].astype(float)
                original_rms=float(np.sqrt(np.mean(truth**2)))
                per_gap.append({**interval,"source_rms_lsb":original_rms,
                    "recovered_gap_rmse_lsb":float(np.sqrt(np.mean((got-truth)**2))),
                    "zero_gap_rmse_lsb":original_rms,
                    "recovered_resume_48frame_rmse_lsb":float(np.sqrt(np.mean((actual_resume-resume)**2))),
                    "zero_resume_48frame_rmse_lsb":0.0,
                    "zero_boundary_error_lsb":edge_error(zero,np.array([start,end])),
                    "recovered_boundary_error_lsb":edge_error(recovered,np.array([start,end])),
                    "generated_gap_rms_lsb":float(np.sqrt(np.mean(got**2)))})
            entries.append({"kind":"recovery_audition","recovery_mode":label,"source":source_path.name,
                "hard_zero":f"{name}_hard_zero.wav","recovered":recovered_name,
                "gap_intervals":intervals,"unavailable_output_frames":int(counts[0]),
                "concealed_frames":int(counts[1]),"hard_zero_frames":int(counts[2]),
                "recovery_modified_frames":int(counts[3]),"loss_events":int(counts[4]),
                "guarded_rejections":int(counts[5]),"held_events":int(counts[6]),
                "last_fit_residual_q16":int(counts[7]),"last_coefficient_change_q14":int(counts[8]),
                "max_boundary_step_source_lsb":edge(source),
                "max_boundary_step_zero_lsb":edge(zero),"max_boundary_step_recovered_lsb":edge(recovered),
                "max_boundary_error_zero_lsb":edge_error(zero),
                "max_boundary_error_recovered_lsb":edge_error(recovered),"per_gap":per_gap,
                "interpretation":"Absolute step is not an error oracle. Waveform-aware synthetic errors are separate from listening quality or source delivery."})
    return entries,speech

def main():
    p=argparse.ArgumentParser();p.add_argument("--library",type=Path,required=True);p.add_argument("--output",type=Path,required=True);p.add_argument("--require-speech",action="store_true")
    a=p.parse_args();a.output.mkdir(parents=True,exist_ok=False)
    lib=C.CDLL(str(a.library.resolve()))
    lib.widac_dsp_probe_resample.argtypes=[C.POINTER(C.c_int16),C.c_uint32,C.POINTER(C.c_int16),
        C.c_uint32,C.c_int32,C.c_uint,C.c_uint32];lib.widac_dsp_probe_resample.restype=C.c_uint32
    lib.widac_dsp_probe_recovery.argtypes=[C.POINTER(C.c_int16),C.POINTER(C.c_uint8),
        C.POINTER(C.c_int16),C.c_uint32,C.POINTER(C.c_uint64)]
    lib.widac_dsp_probe_recovery.restype=None
    lib.widac_dsp_probe_recovery_mode.argtypes=[C.POINTER(C.c_int16),C.POINTER(C.c_uint8),
        C.POINTER(C.c_int16),C.c_uint32,C.c_uint,C.POINTER(C.c_uint64)]
    lib.widac_dsp_probe_recovery_mode.restype=None
    frequency=spectrum(lib);audio,speech=auditions(lib,a.output)
    if a.require_speech and speech["status"]!="GENERATED":
        raise RuntimeError("Required synthetic intelligible speech was not generated: "+json.dumps(speech))
    report={"schema":1,"evidence_class":"synthetic_host_C_audio","physical_recording":False,
        "sample_rate":FS,"format":"stereo_PCM16","library_sha256":sha(a.library),
        "spectral":frequency,"auditions":audio,"speech":speech,
        "limits":["FIR8/FIR16 are near-unity fractional-delay interpolation, not arbitrary-ratio SRC.",
          "No listening panel or physical CPU/callback timing measured.",
          "High-frequency residual and amplitude response remain explicit; no transparency claim.",
          "Recovery uses a bounded prediction, not reconstruction of missing original samples."]}
    report["wav_sha256"]={x.name:sha(x) for x in sorted(a.output.glob("*.wav"))}
    (a.output/"quality.json").write_text(json.dumps(report,indent=2)+"\n",encoding="utf-8")
    print(json.dumps({"status":"PASS","spectral_cases":len(frequency),"wav_files":len(report["wav_sha256"]),
        "speech":speech["status"],"physical":"NOT_RUN"}))
if __name__=="__main__":main()
