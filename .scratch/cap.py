import re,sys,collections
ev=[];cur=None
for line in open(sys.argv[1],errors='replace'):
    line=line.rstrip('\n')
    if line.startswith('#') and not line.startswith('# '):
        cur={'h':line,'v':[],'cb':[]}; ev.append(cur)
    elif line.startswith('==='):
        ev.append({'h':line,'v':[],'cb':[]}); cur=None
    elif cur and line.startswith('    ') and not line.startswith('      '):
        cur['v'].append(line.strip())
    elif cur and line.startswith('      c'):
        cur['cb'].append(line.strip())
print(len(ev),'events')
kinds=collections.Counter(e['h'].split()[4] if len(e['h'].split())>4 else '?' for e in ev)
print(kinds.most_common())
import pickle; pickle.dump(ev,open(sys.argv[2],'wb'))
