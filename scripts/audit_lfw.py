"""Recompute both LFW evaluations. Python 3.9+, standard library only.
Usage: python scripts/audit_lfw.py results
All percentages in the CSV exports are FRACTIONS, not 0..100.
"""
from collections import Counter
import csv, json, math, statistics, sys, struct
from pathlib import Path

def require(condition, what):
    if not condition: raise ValueError(what)

def read_csv(path):
    with path.open(encoding="utf-8-sig",newline="") as f:
        return list(csv.DictReader(f))

def write_csv(path,rows):
    with path.open('w',encoding='utf8',newline='') as f:
        w=csv.DictWriter(f,fieldnames=rows[0].keys(),lineterminator='\n')
        w.writeheader()
        w.writerows(rows)

def names(line):
    t=line.split()
    return t[0]+'_%04d.jpg'%int(t[1]),t[0 if len(t)==3 else 2]+'_%04d.jpg'%int(t[-1])

def check_status(rows,labels,control=False):
    counts={}
    single=set()
    unknown=[]
    detailed='faces_a' in rows[0] or 'faces_b' in rows[0]
    require(not control or detailed,'missing detection fields')
    for r in rows:
        i=int(r['pair_id'])
        pair=names(labels[i])
        if detailed:
            require(all(str(r.get(k,'')).isdecimal() for k in ('faces_a','faces_b')),f'face counts at {i}')
            a,b=int(r['faces_a']),int(r['faces_b'])
            for key,n in zip(pair,(a,b)):
                require(counts.setdefault(key,n)==n,f'conflicting detection at {i}')
            status='ok' if a==b==1 else ('face_count' if control else ('zero_face' if min(a,b)==0 else 'multi_face'))
            require(status==r['status'],f'inconsistent status at {i}')
        elif r['status']=='ok':single.update(pair)
        else:
            require(r['status']=='face_count',f'legacy status at {i}')
            unknown.append(pair)
    # Legacy rows constrain both endpoints of every successful pair.
    require(not any(a in single and b in single for a,b in unknown),'contradictory legacy status')

def validate(path,labels,control):
    rows=read_csv(path)
    require(len(rows)==6000,'need 6000 pairs')
    fields=['euclidean128','cosine128','match_distance','match_cosine']
    thresh=.6 if control else struct.unpack('f',struct.pack('f',.6))[0]
    for i,r in enumerate(rows):
        require(int(r['pair_id'])==i and int(r['fold'])==i//600+1,f'order at {i}')
        require(int(r['same'])==int(i%600<300)==int(len(labels[i].split())==3),f'label at {i}')
        if control:
            require((r['faces_a']==r['faces_b']=='1')==(r['status']=='ok'),f'face count at {i}')
        if r['status']=='ok':
            d,c=map(float,[r['euclidean128'],r['cosine128']])
            require(math.isfinite(d) and 0<=d and abs(c)<=1.00001,f'range at {i}')
            if not control:
                d,c=struct.unpack('ff',struct.pack('ff',d,c))
            require((int(d<=thresh),int(c>thresh))==(int(r['match_distance']),int(r['match_cosine'])),f'rule at {i}')
        else:
            require(r['status'] in ('face_count','zero_face','multi_face') and all(r[k]=='' for k in fields),f'abstention at {i}')
    check_status(rows,labels,control)
    return rows

def auc(rows,metric):
    # Mann-Whitney AUC with tie credit 0.5. Larger score = more likely same.
    group=Counter()
    for r in rows:
        key=-float(r['euclidean128']) if metric=='distance' else float(r['cosine128'])
        group[key,int(r['same'])]+=1
    neg=pos=0
    right=0.0
    for key in sorted(set(k[0] for k in group)):
        a,b=group[key,1],group[key,0]
        right+=a*(neg+.5*b)
        neg+=b
        pos+=a
    return right/(pos*neg)

def measure(rows,metric):
    ok=[r for r in rows if r['status']=='ok']
    c=Counter((int(r['same']),int(r['match_'+metric])) for r in ok)
    tp,tn,fp,fn=c[1,1],c[0,0],c[0,1],c[1,0]
    ns=sum(int(r['same']) for r in rows)
    n=len(rows)
    return dict(attempts=n,same=ns,different=n-ns,scored=len(ok),failed_same=ns-tp-fn,
        failed_different=n-ns-tn-fp,TP=tp,TN=tn,FP=fp,FN=fn,coverage=len(ok)/n,
        accuracy=(tp+tn)/len(ok),correct_per_attempt=(tp+tn)/n,
        false_match_rate=fp/(fp+tn),false_nonmatch_rate=fn/(tp+fn),
        precision=tp/(tp+fp) if tp+fp else None,recall=tp/(tp+fn),
        specificity=tn/(fp+tn),F1=2*tp/(2*tp+fp+fn),roc_auc=auc(ok,metric))

def run(folder,out=None):
    out=out or folder/'audit-v10'
    require(out.resolve()!=folder.resolve(),'use a separate output directory')
    out.mkdir(parents=True,exist_ok=True)
    lines=(folder/'pairs.txt').read_text(encoding='utf8').splitlines()
    require(lines[0].split()==['10','300'] and len(lines)==6001,'labels')
    labels=lines[1:]
    a=validate(folder/'lfw6000.csv',labels,False)
    b=validate(folder/'lfw6000_control5.csv',labels,True)
    summary={}
    summary['distinct_images']=len({x for l in labels for x in names(l)})
    summary['identities']=len({x.rsplit('_',1)[0] for l in labels for x in names(l)})
    counts={}
    for l,r in zip(labels,b):
        for k,x in zip(('faces_a','faces_b'),names(l)):
            require(counts.setdefault(x,int(r[k]))==int(r[k]),'conflicting face count')
    summary['control_images']={'zero':sum(v==0 for v in counts.values()),'multiple':sum(v>1 for v in counts.values()),'single':sum(v==1 for v in counts.values())}
    both=[i for i in range(6000) if a[i]['status']==b[i]['status']=='ok']
    old=read_csv(folder/'lfw300.csv')
    require([int(r['pair_id']) for r in old]==[i for i in range(6000) if i%300<15],'original sample')
    summary['old_rows_identical']=sum(a[int(r['pair_id'])]==r for r in old)
    summary['old_decisions_identical']=sum(all(a[int(r['pair_id'])][k]==r[k] for k in ['same','status','match_distance','match_cosine']) for r in old)
    summary['both_scored']=len(both)
    summary['shared_decision_agreement']=sum(a[i]['match_distance']==b[i]['match_distance'] for i in both)
    summary['shared_joint_correct']=sum(a[i]['match_distance']==b[i]['match_distance']==a[i]['same'] for i in both)
    summary['shared_joint_wrong']=sum(a[i]['match_distance']==b[i]['match_distance']!=a[i]['same'] for i in both)
    summary['distance_exact_0_6']=sum(float(r['euclidean128'])==0.6 for r in a+b if r['status']=='ok')
    stats=[]
    for model,rows in [('cpp68',a),('python5',b)]:
        for metric in ['distance','cosine']:
            tag=model+'_'+metric
            summary[tag]=measure(rows,metric)
            summary[tag+'_shared']=measure([rows[i] for i in both],metric)
            summary[tag+'_new5700']=measure([r for i,r in enumerate(rows) if i%300>=15],metric)
            stats.append(dict(pipeline=model,rule=metric,fold='all',**summary[tag]))
            acc=[]
            for f in range(10):
                part=measure(rows[600*f:600*f+600],metric)
                stats.append(dict(pipeline=model,rule=metric,fold=f+1,**part))
                acc.append(part['accuracy'])
            summary[tag]['fold_mean']=statistics.mean(acc)
            summary[tag]['fold_sd']=statistics.stdev(acc)
    mistakes=[]
    for i,r in enumerate(a):
        if r['status']=='ok' and r['same']==r['match_distance']:continue
        p,q=names(labels[i])
        mistakes.append(dict(pair_id=i,fold=r['fold'],same=r['same'],image_a=p,image_b=q,
            cpp68_outcome=('no_decision' if r['status']!='ok' else ('FN' if r['same']=='1' else 'FP')),
            cpp68_distance=r['euclidean128'],control5_distance=b[i]['euclidean128'],
            control5_prediction=b[i]['match_distance']))
    write_csv(out/'by_fold.csv',stats)
    write_csv(out/'review_cases.csv',mistakes)
    (out/'metrics.json').write_text(json.dumps(summary,indent=2,allow_nan=False)+'\n',encoding='utf8')
    print(json.dumps(summary,indent=2))
if __name__=='__main__':run(Path(sys.argv[1]), Path(sys.argv[2]) if len(sys.argv)>2 else None)
