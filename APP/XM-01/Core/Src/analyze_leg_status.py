import ast
import csv
import math
from collections import defaultdict
from pathlib import Path


BASE_DIR = Path(r"C:\Users\Lenovo\Desktop\stm32-yiao\caiji\data_0205")
MASTER_CSV = BASE_DIR / "master_settings.csv"


def read_csv_rows(path):
    with path.open("r", encoding="utf-8-sig", newline="") as handle:
        return list(csv.DictReader(handle))


def zeros(rows, cols):
    return [[0.0 for _ in range(cols)] for _ in range(rows)]


def preprocess_left_half(raw_1024):
    raw = [list(raw_1024[i * 32:(i + 1) * 32]) for i in range(32)]
    transposed = zeros(22, 32)
    for i in range(22):
        for j in range(32):
            transposed[i][j] = float(raw[j][i])
    mirrored = zeros(22, 32)
    for i in range(22):
        for j in range(32):
            mirrored[i][j] = transposed[i][j] if j < 15 else transposed[i][46 - j]
    return [row[:16] for row in mirrored]


def average_recording(sensor_path):
    rows = read_csv_rows(sensor_path)
    acc = zeros(22, 16)
    for row in rows:
        frame = preprocess_left_half(ast.literal_eval(row["sensor_data"]))
        for r in range(22):
            for c in range(16):
                acc[r][c] += frame[r][c]
    frame_count = max(len(rows), 1)
    for r in range(22):
        for c in range(16):
            acc[r][c] /= frame_count
    return acc


def rect_sum(mat, r0, r1, c0, c1):
    total = 0.0
    for r in range(r0, r1):
        row = mat[r]
        for c in range(c0, c1):
            total += row[c]
    return total


def row_band(mat, r0, r1):
    return rect_sum(mat, r0, r1, 0, 16)


def col_band(mat, c0, c1, row_start=0, row_end=22):
    return rect_sum(mat, row_start, row_end, c0, c1)


def weighted_center(values):
    total = sum(values)
    if total <= 1e-9:
        return 0.0
    return sum(i * v for i, v in enumerate(values)) / total


def weighted_spread(values):
    center = weighted_center(values)
    total = sum(values)
    if total <= 1e-9:
        return 0.0
    variance = sum(((i - center) ** 2) * v for i, v in enumerate(values)) / total
    return math.sqrt(max(variance, 0.0))


def mean(values):
    return sum(values) / len(values) if values else 0.0


def std(values):
    if len(values) < 2:
        return 0.0
    m = mean(values)
    return math.sqrt(sum((v - m) ** 2 for v in values) / (len(values) - 1))


def pooled_effect_size(group_a, group_b):
    if len(group_a) < 2 or len(group_b) < 2:
        return 0.0
    ma = mean(group_a)
    mb = mean(group_b)
    sa = std(group_a)
    sb = std(group_b)
    pooled_num = ((len(group_a) - 1) * (sa ** 2)) + ((len(group_b) - 1) * (sb ** 2))
    pooled_den = len(group_a) + len(group_b) - 2
    if pooled_den <= 0:
        return 0.0
    pooled = math.sqrt(max(pooled_num / pooled_den, 1e-9))
    return (ma - mb) / pooled


def best_threshold_accuracy(values, labels):
    pairs = sorted(zip(values, labels), key=lambda item: item[0])
    uniques = sorted(set(values))
    thresholds = []
    if uniques:
        thresholds.append(uniques[0] - 1e-6)
        for left, right in zip(uniques, uniques[1:]):
            thresholds.append((left + right) / 2.0)
        thresholds.append(uniques[-1] + 1e-6)
    best = (0.0, 0.0, ">=")
    for threshold in thresholds:
        for rule in (">=", "<="):
            correct = 0
            for value, label in pairs:
                pred = 1 if ((value >= threshold) if rule == ">=" else (value <= threshold)) else 0
                if pred == label:
                    correct += 1
            accuracy = correct / len(pairs) if pairs else 0.0
            if accuracy > best[0]:
                best = (accuracy, threshold, rule)
    return best


def profile_features(mat):
    lower_rows = list(range(10, 22))
    lower_cols = list(range(16))
    row_profile = [sum(mat[r][c] for c in range(16)) for r in range(22)]
    col_profile = [sum(mat[r][c] for r in lower_rows) for c in lower_cols]
    inner = col_band(mat, 6, 11, 10, 22)
    outer = col_band(mat, 0, 5, 10, 22) + col_band(mat, 11, 16, 10, 22)
    upper_leg = row_band(mat, 10, 16)
    lower_leg = row_band(mat, 16, 22)
    return {
        "lower_total": row_band(mat, 10, 22),
        "upper_leg_total": upper_leg,
        "lower_leg_total": lower_leg,
        "lower_inner_cols_6_10": inner,
        "lower_outer_cols_0_4_11_15": outer,
        "lower_outer_minus_inner": outer - inner,
        "lower_col_center": weighted_center(col_profile),
        "lower_col_spread": weighted_spread(col_profile),
        "lower_row_center": weighted_center(row_profile[10:22]) + 10.0,
        "lower_row_spread": weighted_spread(row_profile[10:22]),
    }


def scan_features(samples):
    candidates = {}
    for r0 in range(8, 22):
        for r1 in range(r0 + 2, 23):
            candidates[f"rows_{r0}_{r1 - 1}"] = (
                lambda mat, a=r0, b=r1: row_band(mat, a, b)
            )
    for c0 in range(0, 16):
        for c1 in range(c0 + 2, 17):
            candidates[f"cols_{c0}_{c1 - 1}_rows10_21"] = (
                lambda mat, a=c0, b=c1: col_band(mat, a, b, 10, 22)
            )
    for r0 in range(8, 22):
        for r1 in range(r0 + 2, 23):
            for c0 in range(0, 16):
                for c1 in range(c0 + 2, 17):
                    if (r1 - r0) * (c1 - c0) < 9:
                        continue
                    name = f"rect_r{r0}_{r1 - 1}_c{c0}_{c1 - 1}"
                    candidates[name] = (
                        lambda mat, ar0=r0, ar1=r1, ac0=c0, ac1=c1: rect_sum(mat, ar0, ar1, ac0, ac1)
                    )
    for c0 in range(0, 10):
        for c1 in range(c0 + 2, 12):
            for d0 in range(c1, 14):
                for d1 in range(d0 + 2, 17):
                    name = f"col_diff_{c0}_{c1 - 1}_minus_{d0}_{d1 - 1}_rows10_21"
                    candidates[name] = (
                        lambda mat, a=c0, b=c1, d=d0, e=d1:
                        col_band(mat, a, b, 10, 22) - col_band(mat, d, e, 10, 22)
                    )

    feature_values = defaultdict(list)
    labels = []
    for mat, label in samples:
        labels.append(label)
        for name, fn in candidates.items():
            feature_values[name].append(fn(mat))
        for name, value in profile_features(mat).items():
            feature_values[name].append(value)

    results = []
    for name, values in feature_values.items():
        positive = [v for v, y in zip(values, labels) if y == 1]
        negative = [v for v, y in zip(values, labels) if y == 0]
        effect = pooled_effect_size(positive, negative)
        accuracy, threshold, rule = best_threshold_accuracy(values, labels)
        results.append({
            "name": name,
            "effect": effect,
            "abs_effect": abs(effect),
            "accuracy": accuracy,
            "threshold": threshold,
            "rule": rule,
            "mean_pos": mean(positive),
            "mean_neg": mean(negative),
        })
    results.sort(key=lambda item: (item["accuracy"], item["abs_effect"]), reverse=True)
    return results


def mean_map(group):
    acc = zeros(22, 16)
    for mat in group:
        for r in range(22):
            for c in range(16):
                acc[r][c] += mat[r][c]
    count = max(len(group), 1)
    for r in range(22):
        for c in range(16):
            acc[r][c] /= count
    return acc


def top_cells(pos_map, neg_map, top_n=8):
    cells = []
    for r in range(22):
        for c in range(16):
            diff = pos_map[r][c] - neg_map[r][c]
            cells.append((abs(diff), diff, r, c))
    cells.sort(reverse=True)
    return cells[:top_n]


def posture_binary_label(posture, leg_status):
    if posture == "仰卧":
        return 1 if leg_status == "分腿" else 0
    if posture in ("左侧卧", "右侧卧"):
        return 1 if leg_status == "抬腿" else 0
    raise ValueError(f"Unexpected posture: {posture}")


def posture_positive_name(posture):
    if posture == "仰卧":
        return "分腿"
    return "抬腿"


def main():
    master_rows = read_csv_rows(MASTER_CSV)
    averaged = []
    for row in master_rows:
        sensor_path = BASE_DIR / row["sensor_data_file"]
        avg_map = average_recording(sensor_path)
        averaged.append({
            "order": int(row["order"]),
            "posture": row["sleep_posture"],
            "leg_status": row["leg_status"],
            "map": avg_map,
        })

    postures = ["仰卧", "左侧卧", "右侧卧"]
    for posture in postures:
        subset = [item for item in averaged if item["posture"] == posture]
        positive_name = posture_positive_name(posture)
        samples = [(item["map"], posture_binary_label(item["posture"], item["leg_status"])) for item in subset]
        scan = scan_features(samples)
        pos_maps = [item["map"] for item in subset if item["leg_status"] == positive_name]
        neg_name = "并腿"
        neg_maps = [item["map"] for item in subset if item["leg_status"] == neg_name]
        pos_mean = mean_map(pos_maps)
        neg_mean = mean_map(neg_maps)
        print("=" * 88)
        print(f"Posture: {posture} | positive class: {positive_name} | negative class: {neg_name}")
        print("Top discriminative features:")
        for item in scan[:10]:
            direction = positive_name if item["effect"] > 0 else neg_name
            print(
                f"  {item['name']:<36} acc={item['accuracy']:.3f} "
                f"effect={item['effect']:+.2f} higher_for={direction:<4} "
                f"mean_pos={item['mean_pos']:.1f} mean_neg={item['mean_neg']:.1f} "
                f"rule: predict {positive_name} when value {item['rule']} {item['threshold']:.1f}"
            )
        print("Top cell-wise mean differences (positive - negative):")
        for _, diff, r, c in top_cells(pos_mean, neg_mean):
            print(f"  cell(r{r}, c{c}) diff={diff:+.2f}")
        print("Lower-half column sums, mean per class:")
        pos_cols = [sum(pos_mean[r][c] for r in range(10, 22)) for c in range(16)]
        neg_cols = [sum(neg_mean[r][c] for r in range(10, 22)) for c in range(16)]
        print(f"  {positive_name}: " + " ".join(f"{v:6.1f}" for v in pos_cols))
        print(f"  {neg_name}: " + " ".join(f"{v:6.1f}" for v in neg_cols))
        print("Lower-half row sums, mean per class:")
        pos_rows = [sum(pos_mean[r][c] for c in range(16)) for r in range(10, 22)]
        neg_rows = [sum(neg_mean[r][c] for c in range(16)) for r in range(10, 22)]
        print(f"  {positive_name}: " + " ".join(f"{v:6.1f}" for v in pos_rows))
        print(f"  {neg_name}: " + " ".join(f"{v:6.1f}" for v in neg_rows))


if __name__ == "__main__":
    main()
