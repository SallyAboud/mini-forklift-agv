"""Offline HSV colour regions for a supervised tabletop test. No object classifier."""
import math, os, base64
import cv2
import numpy as np

HUES = {"RED":[(0,8),(170,179)],"ORANGE":[(9,19)],"YELLOW":[(20,36)],
        "GREEN":[(37,86)],"BLUE":[(87,130)],"PURPLE":[(131,169)]}

def detect(raw, requested):
    im = cv2.imdecode(np.frombuffer(raw, np.uint8),cv2.IMREAD_COLOR)
    h,w=im.shape[:2]
    hsv=cv2.cvtColor(im,cv2.COLOR_BGR2HSV)
    overlay=im.copy()
    detections=[]
    kernel=np.ones((5,5),np.uint8)
    for name, intervals in HUES.items():
        mask=np.zeros((h,w),np.uint8)
        for lo,hi in intervals:
            mask |= cv2.inRange(hsv, (lo,75,50),(hi,255,255))
        clean=cv2.morphologyEx(cv2.morphologyEx(mask,cv2.MORPH_OPEN,kernel),cv2.MORPH_CLOSE,kernel)
        contours,_=cv2.findContours(clean,cv2.RETR_EXTERNAL,cv2.CHAIN_APPROX_SIMPLE)
        for c in sorted(contours,key=cv2.contourArea,reverse=True)[:12]:
            x,y,bw,bh=cv2.boundingRect(c)
            area_fraction = cv2.contourArea(c) / (w*h)
            if area_fraction < .0045 or min(bw,bh)<15 or not .33<=bw/bh<=3.5: continue
            ratio=cv2.countNonZero(mask[y:y+bh,x:x+bw])/(bw*bh)
            if ratio<.55 or bw*bh>.88*w*h: continue
            # At a metre the face can occupy less than 1.2% of the frame.
            # Require a compact, solid patch for these smaller candidates.
            if area_fraction < .012 and (ratio < .72 or not .6 <= bw/bh <= 1.67):
                continue
            detections.append(dict(box_id=len(detections)+1,color=name,yolo_confidence=None,
                color_pixel_ratio=round(ratio,3),coordinates=[x,y,x+bw,y+bh],width_pixels=bw,height_pixels=bh))
            cv2.rectangle(overlay,(x,y),(x+bw-1,y+bh-1),(70,230,80) if name==requested else (225,225,225),2)
            cv2.putText(overlay,name,(x,max(16,y-4)),cv2.FONT_HERSHEY_SIMPLEX,.5,(245,245,245),1)
    target=None
    matches=[d for d in detections if d['color']==requested]
    if matches:
        d=matches[0]
        x,y,x2,y2=d['coordinates']
        cx,cy=(x+x2)/2,(y+y2)/2
        fov=float(os.getenv('AGV_HFOV','60'))
        if not 20<=fov<=120: raise ValueError('HFOV must be 20 to 120 degrees')
        angle=math.degrees(math.atan((2*cx/w-1)*math.tan(math.radians(fov/2))))
        target=dict(colour=requested,confidence=None,center_x=cx,center_y=cy,width=x2-x,height=y2-y,
                    bearing_deg=round(angle,2),estimated_distance_cm=None)
    cv2.line(overlay,(w//2,0),(w//2,h-1),(255,255,255),1)
    return dict(detections=detections,image_width=w,image_height=h,target=target,
        status="OpenCV colour regions",annotated_image=base64.b64encode(cv2.imencode('.jpg',overlay)[1]).decode())
