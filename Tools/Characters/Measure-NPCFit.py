"""Read component-space captures from Test-NPCFit-PIE.py. All distances in cm."""
import json
from math import dist
from pathlib import Path
from statistics import mean

root = Path(__file__).resolve().parents[2] / ".setup"


def delta(a, b):
    return [x-y for x, y in zip(a, b)]


def metrics(path, prefix=""):
    labels = ("idle","walk","run") if prefix else ("idle","walk","run","aim","drive")
    frames = {key: json.loads((path/(prefix+key+".json")).read_text()) for key in labels}
    result = {}
    for name in frames["idle"][0]:
        row = {}
        for motion in ("walk","run"):
            xy, z = [], []
            for frame in frames[motion]:
                src, dst = frame[name]
                for side in "lr":
                    foot = "foot_"+side
                    if src[foot][2] - src["root"][2] < 15:
                        xy.append(dist(src[foot][:2],dst[foot][:2]))
                        z.append(dst["ball_"+side][2])
            row[motion+"_xy"] = mean(xy)
            row[motion+"_min_toe"] = min(z)
        if not prefix:
            src, dst = frames["aim"][0][name]
            row["grip"] = dist(*(delta(m["hand_l"],m["hand_r"]) for m in (src,dst)))
            src, dst = frames["drive"][0][name]
            row["wheel"] = mean(dist(src[k],dst[k]) for k in ("hand_l","hand_r"))
            row["crossed"] = dst["hand_r"][0] > dst["hand_l"][0]
        lengths = []
        for s in "lr":
            for a,b in (("upperarm","lowerarm"),("lowerarm","hand"),("thigh","calf"),("calf","foot")):
                samples = [dist(f[name][1][a+"_"+s], f[name][1][b+"_"+s]) for seq in frames.values() for f in seq]
                lengths.append(max(samples)-min(samples))
        row["length_drift"] = max(lengths)
        result[name] = {k:round(v,4) if type(v)==float else v for k,v in row.items()}
    (path/(prefix+"Metrics.json")).write_text(json.dumps(result,indent=2))
    print(path.parent.name, prefix, {k:round(mean(r[k] for r in result.values()),4) for k in result["F1"]})
    return result


if __name__ == "__main__":
    for folder in ("BodyBefore","BodyAfter"):
        path = root/folder/"PIE"
        if (path/"drive.json").exists():
            metrics(path)
