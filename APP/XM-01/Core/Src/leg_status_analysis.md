# Leg Status Analysis

## Scope

This analysis uses:

- Label source: `C:\Users\Lenovo\Desktop\stm32-yiao\caiji\data_0205\master_settings.csv`
- Sensor source: the corresponding raw `.csv` files in `C:\Users\Lenovo\Desktop\stm32-yiao\caiji\data_0205`
- Sensor region: left side of the bed only
- Sensor columns: 1-16 only
- Strategy: use the existing posture classification result first, then do a posture-conditioned `leg_status` decision

Important label constraint:

- `仰卧` only uses `并腿` and `分腿`
- `左侧卧` only uses `并腿` and `抬腿`
- `右侧卧` only uses `并腿` and `抬腿`

So `leg_status` should not be treated as one global 3-class problem. It should be split into 3 posture-specific binary problems.

## Preprocessing

Each frame is processed as follows:

1. Read the `sensor_data` array of length 1024.
2. Reshape it to `32 x 32`.
3. Convert it to the same `22 x 32` orientation used in the existing analysis code.
4. Mirror the second half as in the current preprocessing function.
5. Keep only the left-half map: `22 x 16`.
6. Average all frames in one recording to get one mean pressure map per sample.

All row and column indices below are written in 1-based form for readability.

## Dataset Structure

- `仰卧`: `并腿` 20 samples, `分腿` 20 samples
- `左侧卧`: `并腿` 20 samples, `抬腿` 20 samples
- `右侧卧`: `并腿` 20 samples, `抬腿` 20 samples

## Main Conclusion

The useful pattern is not a single global pressure magnitude feature. The useful pattern is a posture-conditioned redistribution pattern on the left-half lower-body pressure map.

Ranking of difficulty:

- easiest: `右侧卧` `并腿` vs `抬腿`
- medium: `左侧卧` `并腿` vs `抬腿`
- hardest: `仰卧` `并腿` vs `分腿`

Reason:

- In side-lying postures, the lifted leg changes load concentration more strongly on the left-half sensor map.
- In supine posture, left-only sensing loses part of the bilateral symmetry, so `并腿` vs `分腿` is weaker.

## Posture-Specific Statistical Patterns

### 1. Supine: `仰卧`

Binary task:

- negative class: `并腿`
- positive class: `分腿`

Best feature family:

- lower-body column balance
- this is better than total lower-body pressure

Best rule from the analysis:

- Feature:
  `sum(rows 11-22, cols 4-6) - sum(rows 11-22, cols 11-12)`
- Decision:
  predict `分腿` when the feature is `<= 2355.5`
- Best in-sample accuracy:
  `72.5%`

Also strong variants:

- `sum(rows 11-22, cols 5-8) - sum(rows 11-22, cols 10-14)`
- `sum(rows 11-22, cols 5-8) - sum(rows 11-22, cols 10-13)`
- `sum(rows 11-22, cols 5-8) - sum(rows 11-22, cols 10-15)`

Interpretation:

- `分腿` does not change total lower-body pressure much.
- Instead, it shifts pressure distribution toward the higher-index columns on the left-side map.
- Row totals are very similar between `并腿` and `分腿`, so the feature should focus on left-right balance inside the lower-body region rather than on total energy.

Observed lower-half column means:

- `分腿`: `394.6 434.7 603.5 824.9 962.4 1018.2 929.3 959.8 937.7 632.3 415.1 263.4 118.6 27.1 52.9 12.3`
- `并腿`: `428.2 474.3 629.1 841.5 973.3 1029.4 938.9 952.8 880.9 550.1 352.2 230.3 109.2 22.8 49.7 12.6`

Interpretation of the column means:

- `分腿` tends to be higher around columns 9-13.
- `并腿` tends to be relatively stronger in the more central-lower columns 1-8.

### 2. Left Side: `左侧卧`

Binary task:

- negative class: `并腿`
- positive class: `抬腿`

Best feature family:

- bottom-row tail load

Best rule from the analysis:

- Feature:
  `sum(rows 21-22, cols 1-16)`
- Decision:
  predict `抬腿` when the feature is `>= 1142.8`
- Best in-sample accuracy:
  `72.5%`

Secondary pattern:

- `抬腿` also increases pressure on the extreme left edge, especially column 1.

Interpretation:

- For `左侧卧`, the lifted-leg condition increases load near the lower edge of the left-half map.
- The difference is moderate, not extremely sharp, but it is consistent enough to be useful.

Observed lower-half column means:

- `抬腿`: `278.6 211.1 319.2 564.4 803.6 1000.8 1015.3 1052.0 963.0 589.4 263.1 78.1 14.3 4.0 3.4 3.5`
- `并腿`: `162.8 218.5 327.2 582.1 824.0 1007.2 985.6 1033.2 923.5 598.0 265.8 98.2 16.8 4.5 5.2 3.3`

Interpretation of the column means:

- `抬腿` clearly raises column 1.
- Mid columns remain broadly similar.
- Higher columns above 12 stay weak in both classes.

### 3. Right Side: `右侧卧`

Binary task:

- negative class: `并腿`
- positive class: `抬腿`

Best feature family:

- localized hotspot in the higher-index columns

Best rule from the analysis:

- Feature:
  `sum(rows 9-13, cols 13-14)`
- Decision:
  predict `抬腿` when the feature is `>= 158.7`
- Best in-sample accuracy:
  `80.0%`

Other strong variants:

- `sum(rows 9-22, cols 13-14)`
- `sum(rows 9-21, cols 13-14)`
- `sum(rows 10-22, cols 13-14)`

Interpretation:

- This is the clearest leg-status branch in the dataset.
- `右侧卧抬腿` produces a strong localized increase in columns 13-16, especially around rows 9-13.
- This feature is much more stable than a global lower-body sum.

Observed lower-half column means:

- `抬腿`: `165.7 215.5 347.8 605.1 794.5 926.6 839.1 831.6 809.8 560.1 443.2 308.4 243.1 70.6 124.1 134.2`
- `并腿`: `202.8 271.1 400.9 636.5 861.8 950.8 838.1 816.6 762.5 492.5 361.1 198.6 113.6 36.0 58.1 33.5`

Interpretation of the column means:

- `抬腿` strongly increases columns 11-16.
- The biggest separation is around columns 12-16.
- This matches the hotspot feature found by the rectangular scan.

## Recommended Practical Model Logic

Use a two-stage pipeline:

1. Run posture classification first.
2. Based on the predicted posture, run one posture-specific binary leg-status rule.

Suggested simple feature rules:

### If posture is `仰卧`

- Compute:
  `F_supine = sum(rows 11-22, cols 5-8) - sum(rows 11-22, cols 10-14)`
- Rule:
  if `F_supine <= 2718.5`, predict `分腿`, else predict `并腿`

Reason:

- This version is slightly easier to explain and close to the best-performing family from the scan.

### If posture is `左侧卧`

- Compute:
  `F_left_side = sum(rows 21-22, cols 1-16)`
- Rule:
  if `F_left_side >= 1142.8`, predict `抬腿`, else predict `并腿`

### If posture is `右侧卧`

- Compute:
  `F_right_side = sum(rows 9-13, cols 13-14)`
- Rule:
  if `F_right_side >= 158.7`, predict `抬腿`, else predict `并腿`

## Engineering Notes

- These thresholds are from this dataset only.
- They are in-sample thresholds, not cross-validated deployment thresholds.
- Before firmware finalization, it is better to validate them on a held-out subject set or a new collection session.
- `仰卧` is the weakest branch, so if one branch needs extra smoothing or temporal voting, it should be the supine branch.
- `右侧卧` is the strongest branch and is the best candidate for a direct rule-based implementation.

## Files

- Analysis script:
  `C:\Users\Lenovo\Desktop\stm32-yiao\stm32_yiao(2)\stm32_yiao\APP\XM-01\Core\Src\analyze_leg_status.py`
- This summary:
  `C:\Users\Lenovo\Desktop\stm32-yiao\stm32_yiao(2)\stm32_yiao\APP\XM-01\Core\Src\leg_status_analysis.md`
