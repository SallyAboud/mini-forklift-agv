"""Test small, distant-looking targets without connecting hardware."""
import sys
from pathlib import Path
import cv2
import numpy as np
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'backend'))
from app.local_vision import detect

def targets(rects, size=(640,480)):
    w,h=size
    image=np.full((h,w,3),80,np.uint8)
    for x,y,dx,dy in rects:
        image[y:y+dy,x:x+dx]=(20,20,235)
    frame=cv2.imencode('.jpg',image)[1].tobytes()
    return [r for r in detect(frame,'RED')['detections'] if r['color']=='RED']

assert len(targets([(298,218,44,44)])) == 1
assert len(targets([(149,109,22,22)],(320,240))) == 1
assert not targets([(305,225,30,30)])
assert not targets([(260,230,120,20)])
assert not targets([(280,200,50,16),(280,200,16,50)])
assert len(targets([(100,200,44,44),(320,200,44,44)])) == 2
assert len(targets([(200,130,210,195)])) == 1
print("Small and large colour targets, clutter rejection and duplicate detection passed")
