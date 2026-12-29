"""Validate LFW evaluation CSV row by row and print per-pair verification metrics."""
import csv,sys,collections,struct
from audit_lfw import check_status
threshold=struct.unpack('f',struct.pack('f',0.6))[0]
def as_float(value):return struct.unpack('f',struct.pack('f',float(value)))[0]
from pathlib import Path
rows=list(csv.DictReader(Path(sys.argv[1]).open()))
pairs=Path(sys.argv[2]).read_text().splitlines()
assert pairs[0].split()==['10','300'] and len(pairs)==6001
assert len(rows)>0 and len(rows)%20==0
n=len(rows)//20
assert [int(r['pair_id']) for r in rows]==[i for i in range(6000) if i%300<n]
for r in rows:
    i=int(r['pair_id'])
    assert int(r['fold'])==1+i//600
    assert (r['same']=='1')==(len(pairs[i+1].split())==3)==(i%600<300)
    assert r['status'] in ('ok','face_count','zero_face','multi_face')
    if r['status']=='ok':
        assert (as_float(r['euclidean128'])<=threshold)==(r['match_distance']=='1')
        assert (as_float(r['cosine128'])>threshold)==(r['match_cosine']=='1')
    else:
        assert all(r[x]=='' for x in ('euclidean128','cosine128','match_distance','match_cosine'))
check_status(rows,pairs[1:])
print('status',dict(collections.Counter(r['status'] for r in rows)))
valid=[r for r in rows if r['status']=='ok']
print('total',len(rows),'valid',len(valid),'failed',len(rows)-len(valid))
for rule in ('match_distance','match_cosine'):
    print(rule)
    c=collections.Counter((r['same'],r[rule]) for r in valid)
    tp,tn,fp,fn=[c[tuple(k)] for k in ('11','00','01','10')]
    print('TP TN FP FN',tp,tn,fp,fn)
    print('correct / scored',tp+tn,len(valid),'correct / attempted',tp+tn,len(rows))
    if rule=='match_distance':
        for r in valid:
            if r[rule]!=r['same']:print('mismatch',r['pair_id'],pairs[int(r['pair_id'])+1])
