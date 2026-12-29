"""Independent 5-point Python dlib control evaluator. Outputs per-pair scores and detection counts.
Optional --cache stores descriptors keyed by model, path, and file bytes (keep in a private directory); defaults to in-memory only.
"""
import argparse, csv, hashlib, multiprocessing as mp, os, tempfile
from pathlib import Path
import dlib
import numpy as np

def load_labels(path):
    raw = path.read_text(encoding="utf-8").splitlines()
    if len(raw)!=6001 or raw[0].split()!=["10","300"]:
        raise ValueError("LFW header")
    pairs=[]
    for i,line in enumerate(raw[1:]):
        v=line.split()
        if len(v)!=(3 if i%600<300 else 4):
            raise ValueError(i)
        pairs.append((v[0]+"_%04d.jpg"%int(v[1]),v[0 if len(v)==3 else 2]+"_%04d.jpg"%int(v[-1]),int(len(v)==3)))
    return pairs

def init(images,models,cache):
    global detector,sp,net,folder,saved,namespace
    folder,saved=images,cache
    namespace=hashlib.sha256((dlib.__version__+'|rgb-up1-5pt-0.25-v1').encode())
    if saved:
        saved.mkdir(parents=True,exist_ok=True,mode=0o700)
        for file in ['shape5.dat','resnet.dat']:
            namespace.update((models/file).read_bytes())
    detector=dlib.get_frontal_face_detector()
    sp=dlib.shape_predictor(str(models/"shape5.dat"))
    net=dlib.face_recognition_model_v1(str(models/"resnet.dat"))

def encode(name):
    imgpath=folder/name
    if not imgpath.exists():
        imgpath=folder/name.rsplit("_",1)[0]/name
    if saved:
        key=namespace.copy()
        key.update(imgpath.resolve().as_posix().encode())
        key.update(imgpath.read_bytes())
        item=saved/(key.hexdigest()+".npy")
        if item.exists():
            v=np.load(item,allow_pickle=False)
            if v.shape!=(128,) or not np.isfinite(v).all():raise ValueError(name)
            return name,v,1
    im=dlib.load_rgb_image(str(imgpath))
    boxes=detector(im,1)
    if len(boxes)!=1:return name,None,len(boxes)
    shape=sp(im,boxes[0])
    v=np.asarray(net.compute_face_descriptor(im,shape,0,0.25),dtype=np.float32)
    if v.shape!=(128,) or not np.isfinite(v).all():raise ValueError(name)
    if saved:
        with tempfile.NamedTemporaryFile(dir=saved,delete=False) as f:
            np.save(f,v,allow_pickle=False)
        os.replace(f.name,item)
    return name,v,1

def main():
    p=argparse.ArgumentParser()
    for arg in ["images","pairs","models","out"]:p.add_argument(arg,type=Path)
    p.add_argument("--cache",type=Path)
    p.add_argument("--jobs",default=4,type=int)
    args=p.parse_args()
    pairs=load_labels(args.pairs)
    images=sorted({s for a,b,_ in pairs for s in (a,b)})
    table={}
    with mp.Pool(args.jobs,initializer=init,initargs=(args.images,args.models,args.cache)) as pool:
        for name,v,n in pool.imap_unordered(encode,images,chunksize=8):
            table[name]=(v,n)
            if len(table)%1000==0:print("checked",len(table),flush=True)
    if set(table)!=set(images):raise ValueError("image count")
    zero=sum(n==0 for _,n in table.values())
    many=sum(n>1 for _,n in table.values())
    print("dlib",dlib.__version__,"numpy",np.__version__,"zero",zero,"multiple",many,"single",len(table)-zero-many)
    with args.out.open("w",newline="",encoding="utf-8") as out:
        w=csv.writer(out,lineterminator="\n")
        w.writerow(["pair_id","fold","same","euclidean128","cosine128","match_distance","match_cosine","status","faces_a","faces_b"])
        for i,(a,b,y) in enumerate(pairs):
            x,na=table[a]
            z,nb=table[b]
            if na==1 and nb==1:
                d=float(np.linalg.norm(x-z))
                c=float(x.dot(z)/(np.linalg.norm(x)*np.linalg.norm(z)))
                line=[format(d,".9g"),format(c,".9g"),int(d<=.6),int(c>.6),"ok"]
            else:
                line=["","","","","face_count"]
            w.writerow([i,i//600+1,y,*line,na,nb])
if __name__=="__main__":main()
