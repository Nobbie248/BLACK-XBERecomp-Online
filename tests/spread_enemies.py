import re
from pathlib import Path
sets=[]
for i in (1,2):
    text=(Path(__file__).resolve().parents[1]/'out'/f'p{i}'/'combat.log').read_text(errors='replace')
    samples=[set(re.findall(r'^pose (\w+) ',segment,re.M)) for segment in text.split('\neyes ')[1:-1]]
    print(f'P{i} peak tracked {max(map(len,samples))}, latest {len(samples[-1])}, shots {text.count("enemy shot ")}')
    sets.append(samples[-1])
print('Matching active IDs',len(sets[0]&sets[1]),'unmatched',sets[0]^sets[1])
