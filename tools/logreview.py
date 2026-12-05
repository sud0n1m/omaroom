#!/usr/bin/env python3
"""Offline, stdlib-only session review. Unknown metadata stays unknown."""
import argparse
from collections import Counter
from datetime import datetime, timedelta
import json
import os
from pathlib import Path
import re
import shlex

STAMP = re.compile(r'^\[?(\d{4}-\d\d-\d\d[ T]\d\d:\d\d:\d\d(?:\.\d+)?)\]?\s*:?[ ]*(.*)$')
SECRET = re.compile(r'''(?ix)(\b(?:pwd|passcode|password|access_token|refresh_token|id_token|client_secret|sdk_secret|token|zak)\b["']?\s*[:=]\s*)("[^"]*"|'[^']*'|[^\s&,;]+)''')
# SDKError values from the public SDK enum; an explicit name in a log wins.
ERRORS = ['SUCCESS', 'NO_IMPL', 'WRONG_USAGE', 'INVALID_PARAMETER', 'MODULE_LOAD_FAILED',
          'MEMORY_FAILED', 'SERVICE_FAILED', 'UNINITIALIZE', 'UNAUTHENTICATION',
          'NORECORDINGINPROCESS', 'TRANSCODER_NOFOUND', 'VIDEO_NOTREADY', 'NO_PERMISSION',
          'UNKNOWN', 'OTHER_SDK_INSTANCE_RUNNING', 'INTERNAL_ERROR', 'NO_AUDIODEVICE_ISFOUND',
          'NO_VIDEODEVICE_ISFOUND', 'TOO_FREQUENT_CALL', 'FAIL_ASSIGN_USER_PRIVILEGE',
          'MEETING_DONT_SUPPORT_FEATURE', 'MEETING_NOT_SHARE_SENDER', 'MEETING_YOU_HAVE_NO_SHARE',
          'MEETING_VIEWTYPE_PARAMETER_IS_WRONG', 'MEETING_ANNOTATION_IS_OFF', 'SETTING_OS_DONT_SUPPORT',
          'EMAIL_LOGIN_IS_DISABLED', 'HARDWARE_NOT_MEET_FOR_VB', 'NEED_USER_CONFIRM_RECORD_DISCLAIMER',
          'NO_SHARE_DATA', 'SHARE_CANNOT_SUBSCRIBE_MYSELF', 'NOT_IN_MEETING', 'NOT_JOIN_AUDIO',
          'HARDWARE_DONT_SUPPORT', 'DOMAIN_DONT_SUPPORT', 'MEETING_REMOTE_CONTROL_IS_OFF',
          'FILETRANSFER_ERROR', 'BREAKOUT_ROOM_NOT_CREATED']


def redact(text, ids=False):
    text = SECRET.sub(r'\1[redacted]', text)
    text = re.sub(r'Bearer\s+[^\s,;]+', 'Bearer [redacted]', text, flags=re.I)
    if ids:
        text = re.sub(r'(?<!\d)\d{9,11}(?!\d)', lambda m: '…' + m[0][-4:], text)
    return text


def parse(path, ids=False):
    sessions = []
    current = None
    for number, raw in enumerate(path.read_text(errors='replace').splitlines(), 1):
        match = STAMP.match(raw)
        when, body = (datetime.fromisoformat(match[1]), match[2]) if match else (None, raw)
        tagged = re.match(r'^\[([^]]+)\]\s*(.*)', body)
        tag, message = (tagged[1].lower(), tagged[2]) if tagged else ('legacy', body)
        # Historical UI logs appended multiple launches to the same file.
        # A launch begins with the [ttm] process-start line, then [session], then [app].
        new = tag == 'session' or (tag == 'app' and any(name + ' starting' in message for name in ('Omaroom', 'Omazoom'))) or (
            tag == 'ttm' and 'phase=process start' in message)
        if current is None or (new and current['events'] and not (
                (tag == 'app' and current['events'][-1]['tag'] == 'session') or
                (tag == 'session' and current['events'][-1]['tag'] == 'ttm'))):
            current = {'file': str(path), 'start': None, 'duration_s': None,
                       'backend': 'unknown', 'version': 'unknown', 'sdk': 'unknown',
                       'theme': 'unknown', 'events': []}
            sessions.append(current)
        if when and current['start'] is None:
            current['start'] = when.isoformat(sep=' ')
        if when:
            current['duration_s'] = max(0, (when - datetime.fromisoformat(current['start'])).total_seconds())
        if tag == 'session':
            try:
                for field in shlex.split(message):
                    key, _, value = field.partition('=')
                    if key in ('backend', 'version', 'sdk', 'theme'):
                        current[key] = redact(value, ids)
            except ValueError:
                pass
        elif tag == 'app':
            current['backend'] = 'fake' if 'fake backend' in message else 'sdk'
        rel = (when - datetime.fromisoformat(current['start'])).total_seconds() if when else None
        current['events'].append({'line': number, 'time': when.isoformat(sep=' ') if when else None,
                                  'relative_s': rel, 'tag': tag, 'message': redact(message, ids)})
    return [analyze(s) for s in sessions]


def percentile(values, p):
    return sorted(values)[int((len(values)-1)*p)] if values else None


def smoothness(events):
    streams, windows, stalls = {}, [], []
    def fields(message):
        result = {}
        for key, value in re.findall(r'(\w+)=([^ ]+)', message):
            try: result[key] = float(value)
            except ValueError: result[key] = value
        return result
    for event in events:
        row = fields(event['message'])
        if event['tag'] == 'perf-stream':
            streams.setdefault(f"{int(row.get('user',0))}:{row.get('kind')}", []).append(row)
        elif event['tag'] == 'perf-window': windows.append(row)
        elif event['tag'] == 'gui-stall': stalls.append(row)
    results = []
    for key, rows in streams.items():
        fps = [r['delivered_fps'] for r in rows if 'delivered_fps' in r]
        decoded = sum(r.get('decoded', 0) for r in rows)
        dropped = sum(r.get('dropped', 0) for r in rows)
        duplicated = sum(r.get('duplicated', 0) for r in rows)
        expected = decoded - duplicated + dropped
        timing = {}
        for field in ('interval_p50_ms', 'interval_p95_ms', 'interval_max_ms',
                      'ts_interval_p50_ms', 'ts_interval_p95_ms', 'ts_interval_max_ms',
                      'arrival_ts_jitter_p50_ms', 'arrival_ts_jitter_p95_ms',
                      'presented_interval_p50_ms', 'presented_interval_p95_ms', 'presented_interval_max_ms',
                      'target_delay_ms', 'ts_rate', 'ts_tick_ms_ratio'):
            values = [r[field] for r in rows if isinstance(r.get(field), (float, int))
                      and (not field.startswith('ts_interval') or r.get('ts_samples', 0) > 0)
                      and (not field.startswith('arrival_ts_jitter') or r.get('jitter_samples', r.get('ts_samples', 0)) > 0)
                      and (not field.startswith('presented_interval') or r.get('presented_samples', 0) > 0)]
            timing[field + '_median'] = percentile(values, .5)
        timing['target_delay_ms_max'] = max((r['target_delay_ms'] for r in rows if 'target_delay_ms' in r), default=None)
        results.append(dict(timing=timing, stream=key, samples=len(rows), fps_p05=percentile(fps,.05),
                            fps_p50=percentile(fps,.5), fps_p95=percentile(fps,.95),
                            uploaded_fps_p50=percentile([r['uploaded_fps'] for r in rows if 'uploaded_fps' in r],.5),
                            max_gap_ms=max(r.get('interval_max_ms',0) for r in rows),
                            decoded=decoded, dropped=dropped,
                            dropped_pct=100*dropped/expected if expected else None,
                            duplicated=duplicated,
                            unread=sum(r.get('unread',0) for r in rows), capped=sum(r.get('capped',0) for r in rows)))
    return dict(streams=sorted(results,key=lambda r:r['fps_p50'] if r['fps_p50'] is not None else -1),
                window_samples=len(windows),
                rendered_fps_p50=percentile([r['rendered_fps'] for r in windows if 'rendered_fps' in r],.5),
                render_p95_ms=max((r.get('render_p95_ms',0) for r in windows),default=None),
                frame_p95_ms=max((r.get('frame_p95_ms',0) for r in windows),default=None),
                stall_count=len(stalls), max_stall_ms=max((r.get('late_ms',0) for r in stalls),default=0))


def memory_pressure(events):
    """Correlate recovered stall intervals with overlapping 10-second PSI windows.

    Count each event once in its highest overlapping bucket; stale/missing PSI
    remains unknown. These are associations, not proof of memory causation.
    """
    buckets = {name: dict(samples=0, gui_stalls=0, frame_gaps=0)
               for name in ('none', 'some', 'high', 'unknown')}
    samples = []
    def number(message, key):
        match = re.search(r'\b' + key + r'=([0-9.]+)(?:\s|$)', message)
        return float(match[1]) if match else None
    def stamp(event):
        return datetime.fromisoformat(event['time']).timestamp() if event.get('time') else None
    for event in events:
        if event['tag'] not in ('perf-mem', 'perf-cpu'):
            continue
        some = number(event['message'], 'psi_some_avg10')
        full = number(event['message'], 'psi_full_avg10')
        if event['tag'] == 'perf-cpu' and some is None and full is None:
            continue
        bucket = ('unknown' if some is None or full is None else
                  'high' if some >= 10 or full >= 1 else 'some' if some > 0 or full > 0 else 'none')
        buckets[bucket]['samples'] += 1
        when = stamp(event)
        if when is not None: samples.append((when, bucket))
    for event in events:
        if event['tag'] not in ('gui-stall', 'frame-gap'): continue
        end = stamp(event)
        duration = number(event['message'], 'late_ms' if event['tag'] == 'gui-stall' else 'gap_ms') or 0
        matches = [bucket for when, bucket in samples
                   if end is not None and when >= end-duration/1000 and when-10 <= end]
        known = [bucket for bucket in matches if bucket != 'unknown']
        bucket = max(known, key=('none', 'some', 'high').index) if known else 'unknown'
        buckets[bucket]['gui_stalls' if event['tag'] == 'gui-stall' else 'frame_gaps'] += 1
    return buckets


def backend_stats(events):
    result = smoothness(events)
    result['memory_pressure'] = memory_pressure(events)
    gaps = [float(m[1]) for e in events if e['tag'] == 'frame-gap'
            for m in [re.search(r'gap_ms=([0-9.]+)', e['message'])] if m]
    cpu = [(float(m[1]), float(m[2])) for e in events if e['tag'] == 'perf-cpu'
           for m in [re.search(r'seconds=([0-9.]+) process_pct=([0-9.]+)', e['message'])] if m]
    result.update(frame_gap_count=len(gaps), frame_gap_max_ms=max(gaps, default=0),
                  cpu_percent=sum(t * v for t, v in cpu) / sum(t for t, v in cpu)
                  if sum(t for t, v in cpu) else None)
    return result


def group_backends(sessions):
    groups = {}
    for session in sessions:
        backend = 'unknown'
        for event in session['events']:
            if event['tag'] == 'render':
                match = re.search(r'backend=(\w+)', event['message'])
                backend = match[1] if match else 'unknown'
                groups.setdefault(backend, [])
            if event['tag'] in ('perf-window', 'perf-stream', 'perf-cpu', 'perf-mem', 'gui-stall', 'frame-gap'):
                groups.setdefault(backend, []).append(event)
    return {key: backend_stats(events) for key, events in sorted(groups.items())}


def compare_backends(sessions):
    lines = ['| Graphics backend | Stalls | Max stall ms | Rendered fps (median window) | Frame p95 ms (worst window) | CPU % (one core) | Frame gaps | Max gap ms |',
             '| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |']
    for backend, stats in group_backends(sessions).items():
        values = [stats[key] for key in ('stall_count', 'max_stall_ms', 'rendered_fps_p50',
                  'frame_p95_ms', 'cpu_percent', 'frame_gap_count', 'frame_gap_max_ms')]
        lines.append('| ' + backend + ' | ' + ' | '.join('unknown' if v is None else f'{v:.2f}' for v in values) + ' |')
    return '\n'.join(lines) + '\n'


def analyze(session):
    timeline, media, timings, warnings, findings = [], [], [], [], []
    errors = Counter()
    pauses, gaps = [], []
    pending_pause = None
    joining = sharing = False
    for event in session['events']:
        tag, msg = event['tag'], event['message']
        text = tag + ' ' + msg
        if tag == 'video-activity':
            reason = re.search(r'reason=([\w-]+)', msg)
            if msg.startswith('suspended'):
                pending_pause = {'reason': reason[1] if reason else 'unknown', 'duration_ms': None,
                                 'relative_s': event['relative_s']}
                pauses.append(pending_pause)
            elif msg.startswith('resumed') and pending_pause is not None:
                duration = re.search(r'pause_ms=(\d+)', msg)
                pending_pause['duration_ms'] = int(duration[1]) if duration else (
                    round((event['relative_s'] - pending_pause['relative_s']) * 1000)
                    if event['relative_s'] is not None and pending_pause['relative_s'] is not None else None)
                pending_pause = None
        if tag == 'frame-gap':
            gap = re.search(r'user=(\d+) kind=(video|share) gap_ms=(\d+)', msg)
            if gap:
                gaps.append(dict(user=int(gap[1]), kind=gap[2], gap_ms=int(gap[3])))
        if tag in ('state', 'join', 'role', 'owner', 'host') or re.search(r'\b(state |route |Self role:|role change|meeting[ _]id)', msg, re.I):
            timeline.append(event)
        if tag == 'audio-tx' or '[audio-tx]' in msg:
            if 'verdict=' in msg:
                timeline.append(event)
                findings.append('Audio transmit: ' + msg)
            if 'warning' in msg.lower():
                findings.append('Audio transmit warning: ' + msg)
        state = msg if tag == 'state' else msg.removeprefix('state ')
        if (tag == 'state' or msg.startswith('state ')):
            if state.startswith('Connecting'):
                joining = True
            if re.match(r'In\s?Meeting|In meeting', state):
                joining = False
            if 'SDK audio settings ready' in state:
                joining = False
            if state.startswith(('Failed', 'Ended', 'Idle', 'Ready to join', 'Meeting ended')) and joining:
                findings.append('Connection attempt never reached In meeting')
                joining = False
        for error in re.finditer(r'(?:SDKError|SDK error)\s*=\s*(-?\d+)(?:\s*\(([^)]+)\))?', msg):
            code = int(error[1])
            if not code:
                continue
            prefix = msg[:error.start()].removeprefix('SDK ').strip()
            call_match = re.search(r'call=([^\s]+)', prefix)
            call = call_match[1] if call_match else prefix or 'unknown'
            name = error[2] or ('SDKERR_' + ERRORS[code] if 0 <= code < len(ERRORS) else 'UNKNOWN_ENUM')
            errors[(call, code, name)] += 1
        if re.search(r'share|camera|video|audio|microphone|speaker|smart_summary|\bAI\b|waiting.?room|admit', text, re.I):
            media.append(event)
        share_text = re.sub(r'(share state) \w+ -> ', r'\1 ', text, flags=re.I)
        if re.search(r'share.*(?:PickerOpen|Capturing|Requesting|starting|start requested)', share_text, re.I):
            sharing = True
        if re.search(r'share.*\bSending\b', share_text, re.I):
            sharing = False
        elapsed = re.search(r'elapsed_ms[=: ]+(\d+(?:\.\d+)?)', msg)
        if elapsed:
            timings.append(dict(event, elapsed_ms=float(elapsed[1])))
            if float(elapsed[1]) > 2000:
                findings.append(f'Slow call ({elapsed[1]} ms): {msg}')
        if re.search(r'warning|qml:|qrc:|ReferenceError|TypeError|binding loop', text, re.I):
            warnings.append(event)
        if re.search(r'retry|retrying|fallback|reconnecting', text, re.I):
            findings.append('Retry/fallback: ' + msg)
        if re.search(r'permission.*(?:denied|false|request|not granted)|NO_PERMISSION|permission gate|NeedsReconsent|insufficient.scope', text, re.I):
            findings.append('Permission gate: ' + msg)
        if tag in ('error', 'inline-error') or re.search(r'\bERROR\b|\bFailed\b', msg):
            findings.append('Error: ' + msg)
    if joining:
        findings.append('Connection attempt never reached In meeting (log ended)')
    if sharing:
        findings.append('Share attempt never reached Sending (cancelled, failed, or log ended)')
    if errors:
        findings.append(f'{sum(errors.values())} nonzero SDK error(s); see grouped calls')
    if warnings:
        findings.append(f'{len(warnings)} UI warning(s)')
    pause_summary = {}
    for pause in pauses:
        row = pause_summary.setdefault(pause['reason'], {'count': 0, 'duration_ms': 0, 'unfinished': 0})
        row['count'] += 1
        row['duration_ms'] += pause['duration_ms'] or 0
        row['unfinished'] += pause['duration_ms'] is None
    session["memory_pressure"] = memory_pressure(session["events"])
    session["smoothness"] = smoothness(session["events"])
    session["graphics_backends"] = group_backends([session])
    session.update(pauses=pauses, pauses_by_reason=pause_summary, frame_gaps=gaps)
    session.update(timeline=timeline, media=media, rest_timings=timings, warnings=warnings,
                   sdk_errors=[dict(call=k[0], code=k[1], name=k[2], count=v) for k, v in sorted(errors.items())],
                   findings=list(dict.fromkeys(findings)))
    return session


def markdown(sessions):
    def cell(value):
        return str(value if value is not None else 'unknown').replace('|', '\\|').replace('<', '&lt;').replace('>', '&gt;')
    lines = ['# Omaroom log review', '', 'Duration is first-to-last logged event; missing historical metadata is unknown.', '',
             '| Session | Start | Duration (s) | Backend | Version | SDK | Theme |',
             '| --- | --- | ---: | --- | --- | --- | --- |']
    for i, s in enumerate(sessions, 1):
        lines.append('| ' + ' | '.join(cell(v) for v in (i, s['start'], s['duration_s'], s['backend'], s['version'], s['sdk'], s['theme'])) + ' |')
    lines += ['', '## Graphics backend comparison', '', compare_backends(sessions)]
    for i, s in enumerate(sessions, 1):
        lines += ['', f'## Session {i}: {cell(Path(s["file"]).name)}', '', '### SDK errors', '',
                  '| Call | Code | Enum | Count |', '| --- | ---: | --- | ---: |']
        for e in s['sdk_errors']:
            lines.append('| ' + ' | '.join(cell(e[k]) for k in ('call', 'code', 'name', 'count')) + ' |')
        if not s['sdk_errors']:
            lines.append('| None | | | 0 |')
        lines += ['', '### Smoothness (5-second samples; worst stream first)', '',
                  '```json', json.dumps(s['smoothness'], indent=2), '```']
        lines += ['', '### Memory pressure (overlapping 10-second PSI windows)', '',
                  '| Pressure | Samples | GUI stalls | Frame gaps |', '| --- | ---: | ---: | ---: |']
        for bucket, row in s['memory_pressure'].items():
            lines.append(f"| {bucket} | {row['samples']} | {row['gui_stalls']} | {row['frame_gaps']} |")
        lines += ['', 'High: some avg10 >=10% or full avg10 >=1%; some: nonzero below those thresholds. Missing or stale samples are unknown; correlation does not establish causation.']
        lines += ['', '### Video pauses by reason', '']
        for reason, row in s['pauses_by_reason'].items():
            lines.append(f"- {reason}: {row['count']} pauses, {row['duration_ms']} ms completed, {row['unfinished']} unfinished")
        lines += ['', '### Frame gaps (recovered, rate-limited)', '']
        for gap in s['frame_gaps']:
            lines.append(f"- user={gap['user']} kind={gap['kind']} gap_ms={gap['gap_ms']}")
        for title, key in [('Join/start timeline (route, role, meeting ID)', 'timeline'),
                           ('Share / camera / audio / AI / waiting room', 'media'),
                           ('REST timings', 'rest_timings'), ('UI warnings', 'warnings')]:
            lines += ['', '### ' + title, '']
            for e in s[key]:
                relative = f'+{e["relative_s"]:.3f}s' if e['relative_s'] is not None else 'untimed'
                lines.append(f'- {relative} [{cell(e["tag"])}] {cell(e["message"])}')
            if not s[key]:
                lines.append('- None recorded.')
    lines += ['', '## Findings', '']
    for i, s in enumerate(sessions, 1):
        lines += [f'- Session {i}: {cell(f)}' for f in s['findings']]
    if not any(s['findings'] for s in sessions):
        lines.append('- No rule-based anomalies found.' if sessions else '- No matching sessions.')
    return '\n'.join(lines) + '\n'


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('paths', nargs='*', type=Path)
    group = parser.add_mutually_exclusive_group()
    group.add_argument('--since', help='look back, e.g. 2h, 30m, 7d')
    group.add_argument('--today', action='store_true')
    parser.add_argument('--json', action='store_true')
    parser.add_argument('--compare-backends', action='store_true')
    parser.add_argument('--redact-meeting-ids', action='store_true')
    args = parser.parse_args(argv)
    now = datetime.now()
    cutoff = now.replace(hour=0, minute=0, second=0, microsecond=0) if args.today else None
    if args.since:
        duration = re.fullmatch(r'(\d+(?:\.\d+)?)([mhd])', args.since)
        if not duration:
            parser.error('--since requires a duration such as 30m, 2h or 7d')
        cutoff = now - timedelta(seconds=float(duration[1]) * {'m': 60, 'h': 3600, 'd': 86400}[duration[2]])
    base = Path(os.environ.get('XDG_STATE_HOME', Path.home() / '.local/state'))
    if not base.is_absolute():
        base = Path.home() / '.local/state'
    paths = args.paths or [base / 'omaroom']
    files = set()
    for path in paths:
        if not path.exists():
            parser.error(f'path does not exist: {path}')
        files.update(p.resolve() for p in path.rglob('*.log') if p.is_file()) if path.is_dir() else files.add(path.resolve())
    try:
        sessions = [s for path in sorted(files) for s in parse(path, args.redact_meeting_ids)]
    except OSError as error:
        parser.error(str(error))
    if cutoff:
        sessions = [s for s in sessions if s['start'] and datetime.fromisoformat(s['start']) + timedelta(seconds=s['duration_s'] or 0) >= cutoff]
    sessions.sort(key=lambda s: s['start'] or '')
    result = group_backends(sessions) if args.compare_backends else sessions
    print(json.dumps(result, indent=2) if args.json else compare_backends(sessions) if args.compare_backends else markdown(sessions), end='\n' if args.json else '')


if __name__ == '__main__':
    main()
