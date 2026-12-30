"""Compare alternating Stage 3.21 runs. Reject missing trials and reordered pairs."""
from statistics import median
from pathlib import Path
import sys
import path_report


def compare(name, before, after):
    changes = [100 * (y/x - 1) for x,y in zip(before,after,strict=True)]
    print(f'{name:20s} {median(before):8.2f} {median(after):8.2f} '
          f'{median(changes):+6.1f}% [{min(changes):+.1f}%, {max(changes):+.1f}%]')


def check_order(rows, labels, rounds):
    expected = [key for i in range(rounds) for key in (labels if i%2 == 0 else labels[::-1])]
    if rows != expected:
        raise ValueError(f'Incomplete or out-of-order matrix {rows}')


def summarize(path, paced):
    lines = path.read_text().splitlines()
    print(path.name, 'baseline candidate paired median change [range]')
    if not paced:
        versions = ['DTLSv1.2','DTLSv1.3']
        tls = [line.split(',') for line in lines if line.startswith('DTLS')]
        check_order([x[0] for x in tls],versions,6)
        for field,unit in [(2,'handshake ms'),(3,'reference library Mbps')]:
            compare(unit,*[[float(x[field]) for x in tls if x[0]==v] for v in versions])
    rows,failed = path_report.parse(lines)
    modes = ['duplex'] if paced else ['down','up','duplex']
    rounds = 2 if paced else 6
    if failed or len(rows)!=2*rounds*len(modes):
        raise ValueError('failed or incomplete managed trials')
    for direction in modes:
        runs = [r for r in rows if r['direction']==direction]
        widths = ['w64','w8192']
        check_order([r['mode'] for r in runs],widths,rounds)
        if any(r['suite']!='K' or r['size']!=1400 or
               r['offered']!=(20000 if paced else 50000)*(1+(direction=='duplex')) or
               not 0 < r['delivered'] <= r['offered'] for r in runs):
            raise ValueError('unexpected suite or workload')
        groups = [[path_report.metrics(r) for r in runs if r['mode']==w] for w in widths]
        for metric in ['mbit','cpu_us_per_packet']:
            compare(direction+' '+metric,*[[r[metric] for r in g] for g in groups])
        print('loss % (median / worst)',*[f"{100*median(r['loss'] for r in g):.3f} / "
              f"{100*max(r['loss'] for r in g):.3f}" for g in groups])


if __name__=='__main__':
    for file in sys.argv[1:]:
        summarize(Path(file), 'paced' in Path(file).name)
