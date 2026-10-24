#!/usr/bin/env python3
"""Time-weighted GPU clock and rail voltage from an ftrace text dump of the SM-T210 (kernel 6.6).

lt02/tools/rail-trace.sh records the events: clk_enable_complete and clk_disable_complete of gc_clk (the
GPU core clock gate: on or off), clk_set_rate_complete of gc_mix and gc_clk (its rate),
regulator_set_voltage_complete of vcc_main (BUCK1, the rail of the cores, the DDR and the GPU) and
cpu_frequency of cpu 0. A trace_marker line "estado gpu_on=0|1 gpu_hz=N uv=N cpu_khz=N" written before the
events gives the state at the start; without it the trace is refused, since an unknown start would be
attributed to some state.

usage: rail_trace.py <trace.txt>
Prints key=value lines: the span, the GPU-on time, the share of the whole span at each rail voltage and
the number of rail changes (each one a write on the power I2C), then for the GPU-on time the share at each
GPU rate and at each rail voltage, and the time-weighted rail voltage overall and with the GPU on.
Exit 2 with a usage error or a trace without the start marker or without events.
"""
import re
import sys

LINE = re.compile(r'^\s*\S+-\d+\s+\[\d+\]\s+\S+\s+(\d+\.\d+):\s+(\S+):\s+(.*)$')
START = re.compile(r'estado gpu_on=([01]) gpu_hz=(\d+) uv=(\d+) cpu_khz=(\d+)')


def parse(text):
    state = None
    t_prev = None
    span = 0.0
    gpu_on_time = 0.0
    by_rate = {}
    by_uv_on = {}
    by_uv = {}
    rail_changes = 0
    uv_area = 0.0
    uv_area_on = 0.0
    events = 0
    for raw in text.splitlines():
        m = LINE.match(raw)
        if not m:
            continue
        t, name, args = float(m.group(1)), m.group(2), m.group(3)
        if state is None:
            s = START.search(args)
            if name.startswith('tracing_mark') and s:
                state = {'on': s.group(1) == '1', 'hz': int(s.group(2)), 'uv': int(s.group(3)),
                         'khz': int(s.group(4))}
                t_prev = t
            continue
        dt = t - t_prev
        span += dt
        uv_area += dt * state['uv']
        by_uv[state['uv']] = by_uv.get(state['uv'], 0.0) + dt
        if state['on']:
            gpu_on_time += dt
            by_rate[state['hz']] = by_rate.get(state['hz'], 0.0) + dt
            by_uv_on[state['uv']] = by_uv_on.get(state['uv'], 0.0) + dt
            uv_area_on += dt * state['uv']
        t_prev = t
        if name == 'clk_enable_complete' and args.strip() == 'gc_clk':
            state['on'] = True
        elif name == 'clk_disable_complete' and args.strip() == 'gc_clk':
            state['on'] = False
        elif name == 'clk_set_rate_complete':
            r = re.match(r'(\S+) (\d+)', args.strip())
            if r and r.group(1) in ('gc_clk', 'gc_mix'):
                state['hz'] = int(r.group(2))
        elif name == 'regulator_set_voltage_complete':
            r = re.match(r'name=(\S+), val=(\d+)', args.strip())
            if r and r.group(1) == 'vcc_main':
                state['uv'] = int(r.group(2))
                rail_changes += 1
        elif name == 'cpu_frequency':
            r = re.match(r'state=(\d+) cpu_id=0', args.strip())
            if r:
                state['khz'] = int(r.group(1))
        else:
            continue
        events += 1
    if state is None or not events or span <= 0:
        return None
    return {'span': span, 'gpu_on': gpu_on_time, 'by_rate': by_rate, 'by_uv_on': by_uv_on,
            'by_uv': by_uv, 'rail_changes': rail_changes,
            'uv_avg': uv_area / span, 'uv_avg_on': uv_area_on / gpu_on_time if gpu_on_time else 0.0,
            'events': events}


def main():
    if len(sys.argv) != 2:
        print(__doc__.strip().split('\n\n')[2], file=sys.stderr)
        return 2
    with open(sys.argv[1], errors='replace') as f:
        r = parse(f.read())
    if r is None:
        print(f'{sys.argv[1]}: no start marker or no events', file=sys.stderr)
        return 2
    print(f"span_s={r['span']:.2f} events={r['events']} gpu_on_s={r['gpu_on']:.2f}")
    for uv, t in sorted(r['by_uv'].items()):
        print(f"rail_at_uv {uv} {100 * t / r['span']:.1f}%")
    print(f"rail_changes={r['rail_changes']}")
    for hz, t in sorted(r['by_rate'].items()):
        print(f"gpu_on_at_hz {hz} {100 * t / r['gpu_on']:.1f}%")
    for uv, t in sorted(r['by_uv_on'].items()):
        print(f"gpu_on_at_uv {uv} {100 * t / r['gpu_on']:.1f}%")
    print(f"uv_avg={r['uv_avg']:.0f} uv_avg_gpu_on={r['uv_avg_on']:.0f}")
    return 0


if __name__ == '__main__':
    sys.exit(main())
