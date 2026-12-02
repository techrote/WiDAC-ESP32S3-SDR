#!/usr/bin/env python3
"""Independent ideal-sine comparison; cubic and fade study are NOT firmware."""
import json
import math


def cubic(a, b, c, d, f):
    return b + 0.5*f*((c-a) + f*((2*a-5*b+4*c-d) + f*(3*(b-c)+d-a)))


def study():
    rows = []
    for hz in (997, 6001, 12000, 16001, 20000):
        w = 2*math.pi*hz/48000
        linear_sq = cubic_sq = reference_sq = 0.0
        count = 0
        for n in range(4096):
            a, b, c, d = (math.sin(w*(n+j)) for j in (-1, 0, 1, 2))
            for f in (0.125, 0.25, 0.5, 0.75, 0.875):
                truth = math.sin(w*(n+f))
                linear = b+(c-b)*f
                cubic_value = cubic(a,b,c,d,f)
                linear_sq += (linear-truth)**2
                cubic_sq += (cubic_value-truth)**2
                reference_sq += truth*truth
                count += 1
        rows.append({"hz": hz, "samples": count,
                     "linear_normalized_rmse": math.sqrt(linear_sq/reference_sq),
                     "cubic_normalized_rmse": math.sqrt(cubic_sq/reference_sq)})
    # Catmull-Rom can overshoot full-scale flat runs; no silent clipping assumption.
    overshoot = max(abs(cubic(a,b,c,d,i/256)) for a in (-1,1) for b in (-1,1)
                    for c in (-1,1) for d in (-1,1) for i in range(257))
    # Illustrative 1 ms fade following a missing block; no reconstruction claim.
    last = 0.8
    abrupt = [last] + [0.0]*48
    fade = [last] + [last*(1-i/48) for i in range(1,49)]
    delta = lambda x: max(abs(a-b) for a,b in zip(x,x[1:]))
    return {"classification": "OFFLINE_REFERENCE_NOT_FIRMWARE", "sine_comparison": rows,
            "cubic_peak_on_full_scale_corners": overshoot,
            "fade_experiment": {"generated_frames": 48, "abrupt_max_step": delta(abrupt),
                                "fade_max_step": delta(fade), "reconstructed_frames": 0}}


if __name__ == "__main__":
    print(json.dumps(study(), sort_keys=True))
