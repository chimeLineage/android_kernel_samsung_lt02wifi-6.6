#!/usr/bin/env python3
"""The power key's two paths, timed from a logcat -v threadtime of the cycles
tecla-power.sh runs (screen off, then on, N times). One CSV line per cycle:

    ciclo,apagar_ms,fade_ms,acender_painel_ms,acender_ms,luz_lenta

apagar_ms          "Going to sleep" (PowerManagerService) to SurfaceFlinger's
                   "Setting power mode 0 on display 0": key up to panel off
fade_ms            "Going to sleep" to "Blocking screen off": what the screen
                   off waits for before the backlight goes to 0 (the ColorFade
                   surface, its EGL context and screenshot, and its 400 ms
                   animation; a few ms without it)
acender_painel_ms  "Waking up" to "Setting power mode 2 on display 0"
acender_ms         "Waking up" to "Unblocked screen on" (the keyguard drawn,
                   the backlight comes on)
luz_lenta          "Excessive delay setting light" lines in the cycle (a
                   setLight call over 50 ms, com_android_server_lights_
                   LightsService.cpp)

A cycle missing one of its lines is an error on stderr and exit 1.

usage: tecla-power.py <logcat.txt>   (CSV on stdout, with the header)
"""
import re
import sys
from datetime import datetime

MARCAS = {
    "dormir": re.compile(r"PowerManagerService: Going to sleep"),
    "fade": re.compile(r"DisplayPowerController: Blocking screen off"),
    "off": re.compile(r"SurfaceFlinger: Setting power mode 0 on display 0"),
    "acordar": re.compile(r"PowerManagerService: Waking up"),
    "on": re.compile(r"SurfaceFlinger: Setting power mode 2 on display 0"),
    "desenho": re.compile(r"DisplayPowerController: Unblocked screen on"),
    "luz": re.compile(r"Excessive delay setting light"),
}
ORDEM = ["dormir", "fade", "off", "acordar", "on", "desenho"]
HORA = re.compile(r"^(\d\d-\d\d \d\d:\d\d:\d\d\.\d{3}) ")


def hora(linha):
    m = HORA.match(linha)
    if not m:
        return None
    return datetime.strptime("2000-" + m.group(1), "%Y-%m-%d %H:%M:%S.%f")


def ciclos(linhas):
    """Yields (marks, slow light count) per cycle, a cycle opening at each
    "Going to sleep"; marks maps each name in ORDEM to its first time."""
    atual = None
    for linha in linhas:
        t = hora(linha)
        if t is None:
            continue
        if MARCAS["dormir"].search(linha):
            if atual is not None:
                yield atual
            atual = ({"dormir": t}, 0)
            continue
        if atual is None:
            continue
        marcas, luz = atual
        if MARCAS["luz"].search(linha):
            atual = (marcas, luz + 1)
            continue
        for nome in ORDEM[1:]:
            if nome not in marcas and MARCAS[nome].search(linha):
                # "on" and "desenho" only count after "Waking up"
                if nome in ("on", "desenho") and "acordar" not in marcas:
                    break
                marcas[nome] = t
                break
    if atual is not None:
        yield atual


def ms(a, b):
    return round((b - a).total_seconds() * 1000)


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: tecla-power.py <logcat.txt>")
    with open(sys.argv[1], errors="replace") as f:
        linhas = f.readlines()
    print("ciclo,apagar_ms,fade_ms,acender_painel_ms,acender_ms,luz_lenta")
    erro = False
    n = 0
    for n, (m, luz) in enumerate(ciclos(linhas), 1):
        falta = [nome for nome in ORDEM if nome not in m]
        if falta:
            print(f"tecla-power: cycle {n} has no {', '.join(falta)}", file=sys.stderr)
            erro = True
            continue
        print(f"{n},{ms(m['dormir'], m['off'])},{ms(m['dormir'], m['fade'])},"
              f"{ms(m['acordar'], m['on'])},{ms(m['acordar'], m['desenho'])},{luz}")
    if n == 0:
        print("tecla-power: no \"Going to sleep\" in the log", file=sys.stderr)
        erro = True
    sys.exit(1 if erro else 0)


if __name__ == "__main__":
    main()
