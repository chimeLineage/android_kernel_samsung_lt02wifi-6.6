#!/usr/bin/env python3
"""Summary of one lt02/tools/gpu-s2idle.sh run, read from the tablet's dmesg.

Only the lines between "gpu-s2idle <id> inicio" and "gpu-s2idle <id> fim"
count. Prints one CSV line:

  ciclos,suspensoes,abortos,gpu_recusou,travadas,resets_falhos,dispositivos

  ciclos         cycles the script started ("ciclo <i>" markers)
  suspensoes     cycles that really slept: a "suspend entry" followed by a
                 "suspend exit" with no "Abort:" in between
  abortos        "Abort: Device <dev> failed to suspend" lines
  gpu_recusou    aborts by the GPU itself (c0400000.gpu), the guard of
                 drm/etnaviv "suspend the GPU before the system sleeps"
  travadas       "recover hung GPU!" lines
  resets_falhos  "GPU failed to reset" lines
  dispositivos   the devices that aborted, "+"-joined, sorted

usage: gpu_s2idle_resumo.py <dmesg file> <run id>
Exits 1 if the GPU hung or failed to reset, 2 on bad usage or when the run
has no start or no end marker.
"""
import re
import sys

ABORTO = re.compile(r'Abort: Device (\S+) failed to suspend')


def main():
    if len(sys.argv) != 3:
        print(__doc__.split('\n\n')[-1], file=sys.stderr)
        sys.exit(2)
    caminho, rid = sys.argv[1], sys.argv[2]
    linhas = open(caminho, errors='replace').read().splitlines()
    inicio = [i for i, ln in enumerate(linhas) if f'gpu-s2idle {rid} inicio' in ln]
    fim = [i for i, ln in enumerate(linhas) if f'gpu-s2idle {rid} fim' in ln]
    if not inicio or not fim or fim[-1] < inicio[0]:
        print(f'PARE: a rodada {rid} nao tem inicio e fim no dmesg', file=sys.stderr)
        sys.exit(2)
    trecho = linhas[inicio[0]:fim[-1] + 1]

    ciclos = sum(1 for ln in trecho if re.search(rf'gpu-s2idle {rid} ciclo \d+', ln))
    suspensoes = abortos = gpu = travadas = falhos = 0
    dispositivos = set()
    dormindo = abortou = False
    for ln in trecho:
        if 'PM: suspend entry' in ln:
            dormindo, abortou = True, False
        elif 'PM: suspend exit' in ln:
            if dormindo and not abortou:
                suspensoes += 1
            dormindo = False
        m = ABORTO.search(ln)
        if m:
            abortos += 1
            abortou = True
            dispositivos.add(m.group(1))
            if m.group(1).endswith('.gpu'):
                gpu += 1
        if 'recover hung GPU!' in ln:
            travadas += 1
        if 'GPU failed to reset' in ln:
            falhos += 1
    print(f'{ciclos},{suspensoes},{abortos},{gpu},{travadas},{falhos},{"+".join(sorted(dispositivos))}')
    sys.exit(1 if travadas or falhos else 0)


if __name__ == '__main__':
    main()
