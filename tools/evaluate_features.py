#!/usr/bin/env python3
"""Evaluate the Wi-Fi classifier against a labelled capture.

1. Record the serial log while running controlled tests (docs/validation.md):
       pio device monitor | tee capture_YYYYMMDD.log
2. Label devices either through SECRET_KNOWN_CAMERA_MACS / KNOWN_DEVICE_MACS in
   secrets.h (labels appear in the FEAT lines), or with a CSV mapping:
       device,label           (label: camera | not_camera)
       a1b2c3d4,camera
3. Run:
       python3 tools/evaluate_features.py capture.log [--labels labels.csv]

Reports precision, recall and false-positive rate of "score >= threshold"
for each UI band threshold, plus a per-device table. Use separate captures
(different days / rooms / devices) for tuning and for validation, and report
the validation numbers only.
"""
import argparse
import csv
import sys
from collections import defaultdict

FIELDS = None


def parse(path):
    global FIELDS
    rows = []
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.strip()
            idx = line.find("FEATHDR,")
            if idx >= 0:
                FIELDS = line[idx:].split(",")[1:]
                continue
            idx = line.find("FEAT,")
            if idx < 0 or FIELDS is None:
                continue
            parts = line[idx:].split(",")[1:]
            if len(parts) != len(FIELDS):
                continue
            rows.append(dict(zip(FIELDS, parts)))
    return rows


def load_labels(path):
    labels = {}
    with open(path, newline="", encoding="utf-8") as f:
        for r in csv.DictReader(f):
            labels[r["device"].strip().lower()] = r["label"].strip().lower() == "camera"
    return labels


def truth(row, labels):
    dev = row["device"].lower()
    if dev in labels:
        return labels[dev]
    if row["label"] == "known_camera":
        return True
    if row["label"] == "known_device":
        return False
    return None  # unlabelled: excluded from metrics


def metrics(samples, threshold):
    tp = sum(1 for s, t in samples if s >= threshold and t)
    fp = sum(1 for s, t in samples if s >= threshold and not t)
    fn = sum(1 for s, t in samples if s < threshold and t)
    tn = sum(1 for s, t in samples if s < threshold and not t)
    precision = tp / (tp + fp) if tp + fp else float("nan")
    recall = tp / (tp + fn) if tp + fn else float("nan")
    fpr = fp / (fp + tn) if fp + tn else float("nan")
    return tp, fp, fn, tn, precision, recall, fpr


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("log")
    ap.add_argument("--labels")
    args = ap.parse_args()

    rows = parse(args.log)
    if not rows:
        sys.exit("no FEAT lines found (is the FEATHDR line in the log?)")
    labels = load_labels(args.labels) if args.labels else {}

    samples = []
    per_device = defaultdict(list)
    for r in rows:
        t = truth(r, labels)
        if t is None:
            continue
        score = int(r["score"])
        samples.append((score, t))
        per_device[(r["device"], t)].append(score)

    print(f"{len(rows)} session observations, {len(samples)} labelled "
          f"({sum(1 for _, t in samples if t)} camera / {sum(1 for _, t in samples if not t)} other)")
    if not samples:
        sys.exit("no labelled observations: add known MACs in secrets.h or pass --labels")
    print("\nthreshold   TP   FP   FN   TN  precision  recall    FPR")
    for thr in (25, 50, 75):
        tp, fp, fn, tn, p, rc, fpr = metrics(samples, thr)
        print(f"   >= {thr:3d} {tp:4d} {fp:4d} {fn:4d} {tn:4d}     {p:6.2f}  {rc:6.2f} {fpr:6.2f}")
    print("\ndevice      camera  sessions  min  median  max")
    for (dev, t), scores in sorted(per_device.items(), key=lambda kv: (-kv[0][1], kv[0][0])):
        s = sorted(scores)
        print(f"{dev:12s} {'yes' if t else 'no ':6s} {len(s):8d} {s[0]:4d} {s[len(s) // 2]:7d} {s[-1]:4d}")


if __name__ == "__main__":
    main()
