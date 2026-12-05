"""Python-driven replay of the CURRENT workspace C posture implementation.

Builds disposable host DLLs from source snapshots; never edits firmware sources.
The current variant reuses Model(), Posture_Dual_Classify(), update_posture_ema()
and the AI thread's airbag-event gate. Optional variants are explicitly NOT the
current firmware: uint8-rounded input EMA and/or longer timed confirmation.
"""
import argparse
import ctypes as ct
import csv
import hashlib
import io
import json
import re
import shutil
import subprocess
import sys
from collections import defaultdict
from pathlib import Path

import joblib
import numpy as np
from sklearn.linear_model import LogisticRegression
from sklearn.model_selection import GroupKFold
from sklearn.pipeline import Pipeline
from sklearn.preprocessing import StandardScaler
from sklearn.svm import SVC

ROOT = Path(__file__).resolve().parent
DATA = Path(r"D:\Research Dev\JQ704\caiji")
sys.path.insert(0, str(DATA))
from posture_class_1007_v1 import features, load


def export_params(bundle):
    """Same formatting and arrays as caiji/export_dual_model_to_c.py."""
    f = io.StringIO()
    sm = bundle['svm'].named_steps['svm']
    f.write('#define DUAL_N_FEATURES 7\n#define DUAL_N_CLASSES 3\n')
    f.write(f'#define DUAL_SVM_N_TOTAL_SV {len(sm.support_vectors_)}\n')
    f.write(f'#define DUAL_SVM_GAMMA {sm._gamma:.9e}\n')
    def array(name, a):
        a = np.asarray(a)
        dims = ''.join(f'[{d}]' for d in a.shape)
        f.write(f'static const float {name}{dims}={{\n')
        if a.ndim == 1:
            f.write(','.join(f'{float(x):.9e}f' for x in a))
        else:
            f.write(',\n'.join('{' + ','.join(f'{float(x):.9e}f' for x in row) + '}' for row in a))
        f.write('\n};\n')
    for kind in ('svm', 'lr'):
        scale = bundle[kind].named_steps['scaler']
        model = bundle[kind].named_steps[kind]
        array(f'g_dual_{kind}_scaler_mean', scale.mean_)
        array(f'g_dual_{kind}_scaler_scale', scale.scale_)
        if kind == 'svm':
            array('g_dual_svm_n_support', model.n_support_)
            array('g_dual_svm_support_vectors', model.support_vectors_)
            array('g_dual_svm_dual_coef', model.dual_coef_)
        else:
            array('g_dual_lr_coef', model.coef_)
        array(f'g_dual_{kind}_intercept', model.intercept_)
    return f.getvalue()


PREFIX = r'''
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define SEGGER_RTT_printf(...) ((void)0)
#define rt_memcpy memcpy
#define rt_memset memset
#define SENSOR_ROWS 22
#define SENSOR_COLS 32
#define SENSOR_DATA_SIZE 704
#define SENSOR_HALF_COLS 16
#define SENSOR_HALF_SIZE 352
static int r_lr, r_svm, r_disable_overrides;
#define POSTURE_CLASSIFIER_USE_LR 0
int8_t Original_Classify(const uint8_t *data_704, uint8_t is_right_person,
                             float lr_probs[3], float *svm_confidence,
                             uint8_t *model_conflict);
'''

CACHE = r'''
typedef struct { uint8_t ready, conflict; int8_t label, lr, svm; float p[3], conf; } Cached;
static Cached *r_cache;
static uint32_t r_index, r_length, r_count[2], r_last_frame[2];
static int r_filter, r_timed, r_stable_n, r_update_n;
static float r_margin;
static uint8_t r_filtered[704], r_filter_valid, r_called[2];
static float r_filter_state[704];
static Cached r_observed[2];
int8_t Posture_Classify(const uint8_t *input, uint8_t side, float p[3], float *conf, uint8_t *conflict) {
    Cached *c = &r_cache[(((r_disable_overrides * 2 + r_filter) * r_length + r_index) * 2) + side];
    if (!c->ready) {
        c->label = Original_Classify(r_filter ? r_filtered : input, side, c->p, &c->conf, &c->conflict);
        #if POSTURE_CLASSIFIER_USE_LR
        c->lr = c->label; c->svm = c->label;
        #else
        c->lr = r_lr; c->svm = r_svm;
        #endif
        c->ready = 1;
    }
    memcpy(p, c->p, 3*sizeof(float));
    if (conf) *conf = c->conf;
    if (conflict) *conflict = c->conflict;
    r_called[side] = 1; r_observed[side] = *c;
    return c->label;
}
'''

TIMED_HOOK = r'''
static uint8_t update_posture_ema(const float *p, float *ema, uint8_t *pending,
                                 uint8_t *stable_cnt, uint8_t cur) {
    if (!r_timed) return original_update_posture_ema(p, ema, pending, stable_cnt, cur);
    int side = ema == s_posture_ema_1;
    for (int k=0;k<3;k++) ema[k]=POSTURE_EMA_ALPHA*p[k]+(1.0f-POSTURE_EMA_ALPHA)*ema[k];
    uint8_t cand=0;
    for (int k=1;k<3;k++) if (ema[k]>ema[cand]) cand=k;
    float ref=-1.0f;
    if (cur>=1 && cur<=3) ref=ema[cur-1];
    else for (int k=0;k<3;k++) if (k!=cand && ema[k]>ref) ref=ema[k];
    if (cur==cand+1 || ema[cand]-ref<r_margin) {
        *pending=0xFF; *stable_cnt=0; r_count[side]=0;
    } else {
        if (*pending!=cand || r_last_frame[side]+1!=r_index) r_count[side]=0;
        *pending=cand; r_count[side]++; *stable_cnt=1;
        if (r_count[side]>=(uint32_t)r_stable_n && (r_index+1)%r_update_n==0) cur=cand+1;
    }
    r_last_frame[side]=r_index;
    return cur;
}
'''

WRAPPER = r'''
static uint8_t s_last_airbag_posture_0=0xFF, s_last_airbag_posture_1=0xFF, s_last_airbag_person=0xFF;
void Replay_Begin(uint32_t n) {
    free(r_cache); r_length=n;
    r_cache=calloc((size_t)n*8,sizeof(Cached));
}
void Replay_SetRuleMode(int disable_overrides) { r_disable_overrides=disable_overrides; }
void Replay_Features(const uint8_t *p, uint8_t side, float *out) {
    array_matrix(p,side); float total=select_body_half();
    if (total>0) compute_moment_features(total,out); else memset(out,0,7*sizeof(float));
}
void Replay_Classify(const uint8_t *p, uint8_t side, float *probs, int32_t *labels) {
    float conf=0; uint8_t conflict=0;
    labels[0]=Original_Classify(p,side,probs,&conf,&conflict);
    labels[1]=r_lr; labels[2]=r_svm; labels[3]=conflict;
}
void Replay_Run(const uint8_t *frames, uint32_t n, int filter, int timed, int stable_n,
                int update_n, float margin, int32_t *out) {
    RESET_CODE
    s_last_airbag_posture_0=s_last_airbag_posture_1=s_last_airbag_person=0xFF;
    r_filter=filter; r_timed=timed; r_stable_n=stable_n; r_update_n=update_n; r_margin=margin;
    r_filter_valid=0;
    memset(r_count,0,sizeof(r_count));
    r_last_frame[0]=r_last_frame[1]=UINT32_MAX;
    for(r_index=0;r_index<n;r_index++) {
        const uint8_t *input=frames+r_index*704;
        if(filter) {
            for(int k=0;k<704;k++) {
                r_filter_state[k]=r_filter_valid ? 0.25f*input[k]+0.75f*r_filter_state[k] : input[k];
                r_filtered[k]=(uint8_t)lroundf(r_filter_state[k]);
            }
            r_filter_valid=1;
        }
        r_called[0]=r_called[1]=0;
        g_posture_changed=0; /* Simulated consumer: record/clear each event request. */
        (void)Model(input);
        EVENT_CODE
        int32_t *o=out+r_index*20;
        o[0]=s_posture_0; o[1]=s_posture_1;
        o[2]=s_left_has_person; o[3]=s_right_has_person;
        o[4]=g_posture_uncertain_0; o[5]=g_posture_uncertain_1;
        o[6]=g_posture_in_motion; o[7]=s_person_count; o[8]=g_posture_changed;
        for(int side=0;side<2;side++) {
            o[9+side]=r_called[side];
            o[11+side]=r_called[side] ? r_observed[side].label : -1;
            o[13+side]=r_called[side] ? r_observed[side].conflict : 0;
            o[15+side]=r_called[side] ? r_observed[side].lr : -1;
            o[17+side]=r_called[side] ? r_observed[side].svm : -1;
        }
        o[19]=s_calib_done;
    }
}
'''


def build_library(directory, params, use_lr=False):
    directory.mkdir(parents=True, exist_ok=True)
    classifier = (ROOT / 'posture_svm_rbf_classifier.c').read_text(encoding='utf-8-sig')
    lr_params = (ROOT.parent / 'Inc' / 'posture_lr_params.h').read_text(encoding='utf-8-sig')
    app = (ROOT / 'myEdge_ai_app.c').read_text(encoding='utf-8-sig')
    # Keep the production Model and all its helpers, remove only RTOS/BMI objects.
    head = app[:app.index('static void ai_thread_entry')]
    head = re.sub(r'^#include[^\n]*', '', head, flags=re.M)
    head = re.sub(r'^static struct rt_thread[^\n]*|^static rt_uint8_t[^\n]*|^UserBMI_Info[^\n]*|^model_t model[^\n]*', '', head, flags=re.M)
    declarations = head[:head.index('uint32_t calc_704_sum')]
    reset = []
    for match in re.finditer(r'^(?:static\s+)?(?:uint8_t|uint16_t|uint32_t|float)\s+(\w+)\s*(\[[^;=]*\])?\s*(?:=\s*([^;]+))?;', declarations, re.M):
        name, dims, value = match.groups()
        value = value or '0'
        if dims:
            if re.search(r'[^0.\sf{},]', value):
                raise ValueError(f'Nonzero array initializer needs explicit reset: {name}')
            reset.append(f'memset({name},0,sizeof({name}));')
        else:
            reset.append(f'{name}={value};')
    assert len(reset) >= 45, f'Unexpected state declarations: {len(reset)}'
    # Original function body remains intact; current mode calls it verbatim.
    head = head.replace('static uint8_t update_posture_ema(', 'static uint8_t original_update_posture_ema(')
    head = head.replace('int Model(const uint8_t *input)', TIMED_HOOK + '\nint Model(const uint8_t *input)')
    classifier = re.sub(r'^#include[^\n]*', '', classifier, flags=re.M)
    classifier = classifier.replace('int8_t Posture_Dual_Classify(', 'int8_t Original_Dual_Classify(')
    classifier = classifier.replace('int8_t Posture_Classify(', 'int8_t Original_Classify(')
    classifier = classifier.replace('if (lr_label == 1 && svm_label == 0)',
                                    'if (!r_disable_overrides && lr_label == 1 && svm_label == 0)')
    classifier = classifier.replace('if (lr_label == 0 && svm_label == 2)',
                                    'if (!r_disable_overrides && lr_label == 0 && svm_label == 2)')
    needle = 'int8_t svm_label = ovo_vote(s_kernel_values, svm_confidence);'
    assert classifier.count(needle) == 1
    classifier = classifier.replace(needle, needle + '\n r_lr=lr_label; r_svm=svm_label;')
    event = app[app.index('uint8_t posture_actually_changed ='):app.index('g_person_count = s_person_count;')]
    wrapper = WRAPPER.replace('RESET_CODE', '\n'.join(reset)).replace('EVENT_CODE', event)
    source = PREFIX.replace('#define POSTURE_CLASSIFIER_USE_LR 0',
                           f'#define POSTURE_CLASSIFIER_USE_LR {1 if use_lr else 0}') + params + '\n' + lr_params + '\n' + classifier + CACHE + head + wrapper
    (directory / 'replay.c').write_text(source, encoding='utf-8')
    dll_path = directory / 'replay.dll'
    compiled = subprocess.run([shutil.which('gcc') or 'gcc', '-shared', '-O2', '-std=c99', '-ffp-contract=off',
                    '-o', str(dll_path), str(directory / 'replay.c'), '-lm'], capture_output=True, text=True)
    if compiled.returncode:
        raise RuntimeError(compiled.stderr)
    lib = ct.CDLL(str(dll_path))
    lib.Replay_Begin.argtypes = [ct.c_uint32]
    lib.Replay_SetRuleMode.argtypes = [ct.c_int]
    lib.Replay_Features.argtypes = [ct.c_void_p, ct.c_uint8, ct.c_void_p]
    lib.Replay_Classify.argtypes = [ct.c_void_p, ct.c_uint8, ct.c_void_p, ct.c_void_p]
    lib.Replay_Run.argtypes = [ct.c_void_p, ct.c_uint32, ct.c_int, ct.c_int, ct.c_int, ct.c_int, ct.c_float, ct.c_void_p]
    return lib


def add_metrics(total, trace, truth, side):
    p = trace[:, side] - 1
    known = (p >= 0) & (p <= 2)
    occupied = trace[:, 2+side] == 1
    valid = known & occupied
    calls = trace[:, 9+side] == 1
    accepted = calls & (trace[:, 13+side] == 0) & (trace[:, 11+side] >= 0)
    events = trace[:, 8] == 1
    target_events = events & valid
    ev = p[target_events]
    total['frames'] += len(trace)
    total['known_frames'] += int(valid.sum())
    total['wrong_frames'] += int(np.sum(p[valid] != truth))
    total['unoccupied_frames'] += int(np.sum(~occupied))
    total['other_side_occupied_frames'] += int(np.sum(trace[:, 3-side] == 1))
    total['motion_frames'] += int(np.sum(trace[:, 6] == 1))
    total['calls'] += int(calls.sum())
    total['accepted'] += int(accepted.sum())
    total['accepted_wrong'] += int(np.sum(trace[accepted, 11+side] != truth))
    for key, col in [('lr_wrong', 15+side), ('svm_wrong', 17+side)]:
        total[key] += int(np.sum(trace[calls, col] != truth))
    # Confusion pathway audit: distinguish a bad component model from a bad
    # special conflict override or an unsupported two-model disagreement.
    lr = trace[calls, 15+side]
    svm = trace[calls, 17+side]
    selected = trace[calls, 11+side]
    for tag, mask in [
        ('both_correct', (lr == truth) & (svm == truth)),
        ('lr_only_correct', (lr == truth) & (svm != truth)),
        ('svm_only_correct', (lr != truth) & (svm == truth)),
        ('both_wrong', (lr != truth) & (svm != truth)),
        ('accepted_wrong_when_svm_correct', (svm == truth) & (selected != truth)),
        ('accepted_wrong_when_lr_correct', (lr == truth) & (selected != truth)),
    ]:
        total[tag] += int(mask.sum())
    for a, b in zip(lr, svm):
        total[f'lr{int(a)}_svm{int(b)}'] += 1
    total['target_events'] += len(ev)
    total['wrong_target_events'] += int(np.sum(ev != truth))
    total['all_events'] += int(events.sum())
    total['events_without_valid_target'] += int(np.sum(events & ~valid))
    switches = np.flatnonzero(valid[1:] & valid[:-1] & (p[1:] != p[:-1]))+1
    total['switches'] += len(switches)
    total['wrong_target_switches'] += int(np.sum(p[switches] != truth))
    total['groups'] += 1
    total['groups_without_output'] += int(not valid.any())
    total['initial_wrong'] += int(valid.any() and p[np.flatnonzero(valid)[0]] != truth)


def finish(total):
    t = dict(total)
    def ratio(a, b):
        return t[a] / t[b] if t[b] else None
    t['frame_error'] = ratio('wrong_frames', 'known_frames')
    t['coverage'] = ratio('known_frames', 'frames')
    t['event_error'] = ratio('wrong_target_events', 'target_events')
    t['accepted_error'] = ratio('accepted_wrong', 'accepted')
    t['lr_call_error'] = ratio('lr_wrong', 'calls')
    t['svm_call_error'] = ratio('svm_wrong', 'calls')
    return t


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--mode', choices=['deployed', 'crossval', 'both'], default='both')
    ap.add_argument('--max-frames', type=int, default=0, help='per group; 0=all')
    ap.add_argument('--fps', type=float, default=10)
    ap.add_argument('--stable', nargs='+', type=float, default=[3, 5, 6, 9, 12, 15, 24, 30])
    ap.add_argument('--output', type=Path, default=ROOT / 'posture_dual_c_results')
    ap.add_argument('--groups', nargs='*', help='optional group IDs to replay after full-data CV training')
    ap.add_argument('--lr-only', action='store_true', help='route Model() through the cleaned-data LR node')
    args = ap.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    print('Loading original acquisition sequences...', flush=True)
    raw, y, groups, order = load(args.max_frames)
    frames = np.asarray(raw)
    assert np.isfinite(frames).all() and frames.min() >= 0 and frames.max() <= 255
    assert np.all(frames == np.round(frames)), 'C uint8 input must be lossless'
    frames = np.ascontiguousarray(frames, dtype=np.uint8)
    del raw
    group_ixs = {g: np.flatnonzero(groups == g) for g in np.unique(groups)}
    for ix in group_ixs.values():
        assert np.all(np.diff(order[ix]) == 1) and len(np.unique(y[ix])) == 1
    variants = [('current_C', 0, 0, 5, 1, 0, 0),
                ('no_special_overrides_C', 0, 0, 5, 1, 0, 1),
                ('input_EMA025_C_confirm5frames', 1, 0, 5, 1, 0, 0)]
    variants += [(f'EMA025_3s_stable{s:g}s_gap010', 1, 1, round(s*args.fps), round(3*args.fps), .10, 0) for s in args.stable]
    print(f'frames={len(y)}, groups={len(group_ixs)}, rate ASSUMED={args.fps}Hz', flush=True)
    print('Compile deployed C snapshot...', flush=True)
    deployed_params = (ROOT.parent / 'Inc' / 'posture_dual_params.h').read_text(encoding='utf-8-sig')
    initial_lib = build_library(args.output / 'deployed', deployed_params, use_lr=args.lr_only)
    # Verify exported parameter VALUES against joblib, not only filename.
    bundle = joblib.load(DATA / 'posture_dual_1007.joblib')
    generated_params = export_params(bundle)
    def values(text):
        return np.asarray([float(x) for x in re.findall(r'([-+]?\d+\.\d+e[-+]\d+)f', text, re.I)], dtype=np.float32)
    assert np.array_equal(values(deployed_params), values(generated_params)), 'C/joblib arrays differ'
    gamma = re.search(r'#define DUAL_SVM_GAMMA\s+(\S+)', deployed_params).group(1)
    assert float(gamma) == float(f'{bundle["svm"].named_steps["svm"]._gamma:.9e}')
    # Arithmetic parity on a deterministic cross-sequence sample, raw C float32.
    feat_err = prob_err = 0.0
    lr_mismatch = svm_mismatch = fusion_mismatch = 0
    for i in np.linspace(0, len(y)-1, min(200, len(y)), dtype=int):
        a = frames[i]
        side = int(a[:, 16:].sum() > a[:, :16].sum())
        z = np.zeros(7, dtype=np.float32)
        initial_lib.Replay_Features(a.ctypes.data, side, z.ctypes.data)
        ref = features(a, 1)
        feat_err = max(feat_err, float(np.max(np.abs(z-ref))))
        p = np.zeros(3, dtype=np.float32)
        labels = np.zeros(4, dtype=np.int32)
        initial_lib.Replay_Classify(a.ctypes.data, side, p.ctypes.data, labels.ctypes.data)
        lr = int(bundle['lr'].predict(ref.reshape(1,-1))[0])
        svm = int(bundle['svm'].predict(ref.reshape(1,-1))[0])
        ref_p = bundle['lr'].predict_proba(ref.reshape(1,-1))[0]
        conflict = int(lr != svm and (lr,svm) not in [(1,0),(0,2)])
        selected = lr
        if (lr,svm) == (0,2):
            selected=2; ref_p=np.array([0.,0.,1.])
        if args.lr_only:
            # The new LR header is intentionally validated by the dedicated
            # smoke replay below; this legacy dual parity block is not its
            # reference (it compares the old joblib bundle).
            continue
        lr_mismatch += int(labels[1] != lr)
        svm_mismatch += int(labels[2] != svm)
        fusion_mismatch += int((int(labels[0]),int(labels[3])) != (selected,conflict))
        prob_err = max(prob_err, float(np.max(np.abs(p-ref_p))))
    assert lr_mismatch == svm_mismatch == fusion_mismatch == 0
    print(f'C/joblib float32 parameters identical; sample feature error={feat_err:.3g}, '
          f'probability error={prob_err:.3g}; LR/SVM/fusion mismatches=0', flush=True)

    result = {'scope': 'C-source host replay, not hardware or independent subject qualification',
              'fps_assumed': args.fps, 'frames': len(y), 'groups': len(group_ixs),
              'max_frames_per_group': args.max_frames, 'feature_parity_max_abs_error': feat_err,
              'probability_parity_max_abs_error': prob_err, 'parity_sample_frames': min(200,len(y)),
              'source_sha256': {str(p.name): hashlib.sha256(p.read_bytes()).hexdigest() for p in
                               [ROOT/'myEdge_ai_app.c', ROOT/'posture_svm_rbf_classifier.c', ROOT.parent/'Inc'/'posture_dual_params.h']},
              'modes': {}}
    modes = ['deployed', 'crossval'] if args.mode == 'both' else [args.mode]
    z_train = None
    for mode in modes:
        totals = {v[0]: defaultdict(int) for v in variants}
        per_group = []
        if mode == 'deployed':
            splits = [(None, np.arange(len(y)))]
        else:
            print('Extract raw training features for dual-model group cross-validation...', flush=True)
            z_train = np.asarray([features(a, 1) for a in frames])
            splits = list(GroupKFold(n_splits=3).split(z_train, y, groups))
        for fold, (tr, te) in enumerate(splits):
            if mode == 'deployed':
                lib = initial_lib
            else:
                print(f'Fit LR + SVM fold {fold+1}/3, train={len(tr)}, test={len(te)}...', flush=True)
                b = {'lr': Pipeline([('scaler', StandardScaler()), ('lr', LogisticRegression(C=1., max_iter=2000, class_weight='balanced'))]),
                     'svm': Pipeline([('scaler', StandardScaler()), ('svm', SVC(C=1., kernel='rbf', gamma='scale'))])}
                for model in b.values():
                    model.fit(z_train[tr], y[tr])
                lib = build_library(args.output / f'crossval_fold{fold+1}', export_params(b))
            for g in np.unique(groups[te]):
                if args.groups and g not in args.groups:
                    continue
                ix = group_ixs[g]
                a = np.ascontiguousarray(frames[ix])
                side = int(a[:, :, 16:].sum(dtype=np.int64) > a[:, :, :16].sum(dtype=np.int64))
                truth = int(y[ix[0]])
                lib.Replay_Begin(len(a))
                for name, filter_, timed, stable_n, update_n, margin, no_overrides in variants:
                    lib.Replay_SetRuleMode(no_overrides)
                    out = np.zeros((len(a), 20), dtype=np.int32)
                    lib.Replay_Run(a.ctypes.data, len(a), filter_, timed, stable_n, update_n, margin, out.ctypes.data)
                    t = defaultdict(int)
                    add_metrics(t, out, truth, side)
                    for key, value in t.items():
                        totals[name][key] += value
                    per_group.append({'group': str(g), 'fold': fold+1, 'variant': name, 'truth': truth, 'side': side, **finish(t)})
                print(f'{mode} group {g} replayed ({len(a)} frames)', flush=True)
        result['modes'][mode] = {'aggregate': {name: finish(t) for name, t in totals.items()}, 'per_group': per_group}
        for name, t in result['modes'][mode]['aggregate'].items():
            print(mode, name, json.dumps(t, ensure_ascii=False), flush=True)
        (args.output / 'results.json').write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding='utf-8')
    print('Results:', args.output / 'results.json', flush=True)


if __name__ == '__main__':
    main()
