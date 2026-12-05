#!/usr/bin/env python3
"""Print numeric-only jitter summaries; never emit raw log lines or identities.

Percentiles below are medians of periodic quantiles, not pooled frame quantiles.
Stream numbers are local aliases. --skip-seconds excludes fake-run startup.
"""
import argparse
from collections import Counter, defaultdict
from datetime import datetime
import json
from pathlib import Path
import re
from statistics import median

LINE = re.compile(r'(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+) \[([^]]+)\] (.*)')
TAGS = {'perf-stream', 'perf-window', 'perf-cpu', 'gui-stall', 'gui-stall-sample', 'video-upload'}

def read(path):
    rows = []
    for line in path.read_text().splitlines():
        match = LINE.match(line)
        if match and match[2] in TAGS:
            rows.append((datetime.fromisoformat(match[1]).timestamp(), match[2],
                         dict(re.findall(r'(\w+)=([^ ]+)', match[3]))))
    return rows

def number(fields, key):
    return float(fields.get(key, 0))

def med(rows, key):
    values = [number(d, key) for _, _, d in rows if key in d]
    return round(median(values), 3) if values else None

def summarize(rows, skip=0):
    start = min(t for t, _, _ in rows)
    end = max(t for t, tag, _ in rows if tag=='perf-window')
    eligible = [r for r in rows if r[0]-number(r[2], 'seconds') >= start+skip and r[0]<=end]
    stalls = [r for r in rows if r[1]=='gui-stall' and r[0]<=end]
    samples = [r for r in rows if r[1]=='gui-stall-sample' and r[0]<=end]
    windows = [r for r in eligible if r[1]=='perf-window']
    uploads = [r for r in rows if r[1]=='video-upload' and start+skip<=r[0]<=end]
    result = dict(measured_seconds=round(end-start-skip, 3),
        stalls=len(stalls), stall_median_ms=med(stalls, 'late_ms'),
        stall_max_ms=max((number(d, 'late_ms') for _, _, d in stalls), default=0),
        sampler={k:sum(int(d[k]) for _, _, d in samples) for k in
            ['samples', 'running', 'futex', 'poll_epoll', 'ioctl', 'other', 'unavailable']},
        window={k:med(windows,k) for k in ['rendered_fps','frame_p95_ms','render_p95_ms']},
        zero_swap_windows=sum(number(d,'rendered_fps')==0 for _,_,d in windows),
        zero_swap_exposed_windows=(sum(number(d,'rendered_fps')==0 and number(d,'qt_exposed')==1 for _,_,d in windows)
            if windows and all('qt_exposed' in d for _,_,d in windows) else None),
        cpu_pct=med([r for r in eligible if r[1]=='perf-cpu'], 'process_pct'),
        new_nodes=len(uploads),
        nodes_per_minute=round(len(uploads)*60/(end-start-skip),3),
        nodes_by_minute=dict(Counter(datetime.fromtimestamp(t).strftime('%H:%M') for t,_,_ in uploads)))
    groups = defaultdict(list)
    for r in eligible:
        if r[1]=='perf-stream':
            groups[(r[2]['user'], r[2]['kind'])].append(r)
    result['streams'] = []
    for alias, ((_, kind), reports) in enumerate(sorted(groups.items())):
        arrivals = [r for r in reports if number(r[2],'delivered_fps')>0]
        paired = [r for r in arrivals if number(r[2],'presented_samples')>0]
        frozen = [r for r in arrivals if number(r[2],'delivered_fps')>10 and number(r[2],'uploaded_fps')==0]
        result['streams'].append(dict(alias=alias, kind=kind, reports=len(reports), paired=len(paired),
            medians={k:med(paired,k) for k in ['delivered_fps','uploaded_fps','interval_p95_ms',
                'ts_interval_p95_ms','arrival_ts_jitter_p95_ms','presented_interval_p95_ms','target_delay_ms','ts_rate']},
            modes=dict(Counter(r[2].get('playout','unknown') for r in arrivals)),
            drops={k:sum(int(r[2].get(k,0)) for r in reports) for k in ['pinned','unread','late_drops','overflow_drops']},
            frozen_windows=len(frozen), frozen_seconds=round(sum(number(r[2],'seconds') for r in frozen),3)))
    return result

if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    parser.add_argument('--skip-seconds', type=float, default=0)
    args = parser.parse_args()
    print(json.dumps(summarize(read(args.log), args.skip_seconds), indent=2))
