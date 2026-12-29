"""Supplementary jitter check on four upstream sample images (not reported as LFW accuracy)."""
from pathlib import Path
import dlib, numpy as np, csv, sys, time
def compare(source, models, dst):
    detector=dlib.get_frontal_face_detector()
    predictor=dlib.shape_predictor(str(models/'shape5.dat'))
    net=dlib.face_recognition_model_v1(str(models/'resnet.dat'))
    faces=[]
    for name in ['obama','obama2','obama3','biden']:
        img=dlib.load_rgb_image(str(source/(name+'.jpg')))
        boxes=detector(img,1)
        if len(boxes)!=1:raise ValueError(name)
        faces.append((name,img,predictor(img,boxes[0])))
    with dst.open('w',newline='') as out:
        w=csv.writer(out)
        w.writerow(['jitters','a','b','same','distance','match','seconds_four_images'])
        for j in (0,10,100):
            start=time.monotonic()
            v=[np.asarray(net.compute_face_descriptor(im,s,j,0.25)) for _,im,s in faces]
            seconds=time.monotonic()-start
            for i in range(1,4):
                d=float(np.linalg.norm(v[0]-v[i]))
                w.writerow([j,'obama',faces[i][0],int(i!=3),f'{d:.9f}',int(d<=.6),f'{seconds:.2f}'])
                print(j,faces[i][0],d,round(seconds,2),flush=True)
            out.flush()
if __name__=='__main__': compare(*map(Path,sys.argv[1:]))
