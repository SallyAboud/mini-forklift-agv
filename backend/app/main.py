"""AGV Control Center API. Run: uvicorn app.main:app --reload --port 8000"""
import functools, asyncio, base64, hmac, json, logging, os, time, uuid, cv2, numpy as np
from pathlib import Path
from typing import Optional, Literal
import math
import httpx
from fastapi import FastAPI, HTTPException, WebSocket, WebSocketDisconnect, UploadFile, File, Form, Header
from fastapi.middleware.cors import CORSMiddleware
from fastapi.responses import FileResponse, Response
from pydantic import BaseModel, Field, field_validator
from . import db
from .db import q


db.init()
app = FastAPI(title="AGV Control Center")
LOCAL = os.getenv("AGV_LOCAL") == "1"
COLORS = ["Red", "Blue", "Green", "Yellow", "Orange", "Purple"]
AI_VISION_URL = os.getenv("AGV_AI_VISION_URL", "http://127.0.0.1:8001").rstrip("/")
DEVICE_TOKEN = os.getenv("AGV_DEVICE_TOKEN", "")
CAPTURE_LEASE_SECONDS = int(os.getenv("AGV_CAPTURE_LEASE_SECONDS", "120"))
MAX_IMAGE_BYTES = 5 * 1024 * 1024
MAX_IMAGE_PIXELS = 12_000_000
CAPTURE_DIR = Path(__file__).resolve().parent.parent / "captured_images"
DEVICE_ONLINE_SECONDS = 16
logger = logging.getLogger("agv.device")

class TaskIn(BaseModel):
    action: Literal["check","pick","deliver"] = "check"
    color: str; destination: str; description: str = ""; source_area: str = "Any"; tag_pattern: str = "any"; relative_location: str = "Front"
    @field_validator("color")
    @classmethod
    def c(cls, v):
        if v not in COLORS: raise ValueError("Invalid box colour")
        return v
    @field_validator("destination")
    @classmethod
    def d(cls, v):
        if not v.strip(): raise ValueError("Destination required")
        return v.strip()
    @field_validator("tag_pattern")
    @classmethod
    def p(cls, v):
        if v != "any": raise ValueError("Invalid tag pattern")
        return v
    @field_validator("relative_location")
    @classmethod
    def location(cls, v):
        if v not in ["Front", "Back", "Left", "Right"]: raise ValueError("Invalid box relative location")
        return v

def require_device_token(token: Optional[str]):
    if DEVICE_TOKEN and (not token or not hmac.compare_digest(token, DEVICE_TOKEN)):
        raise HTTPException(401, "Invalid device token")

def public_task(task):
    task = dict(task)
    task.pop("capture_id", None)
    task.pop("capture_claimed_at", None)
    result = task.pop("vision_result", None)
    task["vision_result"] = json.loads(result) if result else None
    task["image_urls"] = {
        "original": f"/api/tasks/{task['id']}/image/original" if task.get("original_image_path") else None,
        "annotated": f"/api/tasks/{task['id']}/image/annotated" if task.get("annotated_image_path") else None,
    }
    task.pop("original_image_path", None)
    task.pop("annotated_image_path", None)
    return task

async def read_image(file: UploadFile, require_jpeg=False):
    content_type = (file.content_type or "").split(";", 1)[0].lower()
    if content_type and not content_type.startswith("image/"):
        raise HTTPException(415, "Please send an image file")
    if require_jpeg and content_type not in ("", "image/jpeg", "image/jpg"):
        raise HTTPException(415, "ESP32 frames must be JPEG images")
    chunks = []
    size = 0
    while True:
        chunk = await file.read(64 * 1024)
        if not chunk:
            break
        size += len(chunk)
        if size > MAX_IMAGE_BYTES:
            raise HTTPException(413, "Image exceeds the 5 MB limit")
        chunks.append(chunk)
    raw = b"".join(chunks)
    if not raw:
        raise HTTPException(400, "The image is empty")
    if require_jpeg and not raw.startswith(b"\xff\xd8"):
        raise HTTPException(400, "The frame is not a valid JPEG")
    image = cv2.imdecode(np.frombuffer(raw, np.uint8), cv2.IMREAD_COLOR)
    if image is None:
        raise HTTPException(400, "Could not decode the uploaded image")
    height, width = image.shape[:2]
    if width * height > MAX_IMAGE_PIXELS:
        raise HTTPException(413, "Image dimensions exceed the 12 megapixel limit")
    media_type = content_type
    if not media_type:
        if raw.startswith(b"\xff\xd8"):
            media_type = "image/jpeg"
        elif raw.startswith(b"\x89PNG\r\n\x1a\n"):
            media_type = "image/png"
        elif raw.startswith(b"RIFF") and raw[8:12] == b"WEBP":
            media_type = "image/webp"
        elif raw.startswith(b"BM"):
            media_type = "image/bmp"
    extensions = {"image/jpeg": ".jpg", "image/jpg": ".jpg", "image/png": ".png",
                  "image/webp": ".webp", "image/bmp": ".bmp"}
    extension = extensions.get(media_type)
    if not extension:
        raise HTTPException(415, "Supported image types are JPEG, PNG, WebP, and BMP")
    return raw, image, media_type, extension

def save_image(raw, extension):
    CAPTURE_DIR.mkdir(parents=True, exist_ok=True)
    name = f"{uuid.uuid4().hex}{extension}"
    (CAPTURE_DIR / name).write_bytes(raw)
    return name

def set_task_error(task_id, error, capture_id=None):
    now = time.time()
    logger.error("Camera/AI processing failed for task %s: %s", task_id, error)
    if capture_id:
        q("UPDATE tasks SET device_state='ERROR', device_error=?, vision_updated_at=? "
          "WHERE id=? AND capture_id=? AND device_state IN ('CAPTURING','PROCESSING')",
          (error[:500], now, task_id, capture_id))
    else:
        q("UPDATE tasks SET device_state='ERROR', device_error=?, vision_updated_at=? WHERE id=?",
          (error[:500], now, task_id))
    q("INSERT INTO task_history(task_id,ts,event) VALUES(?,?,?)",
      (task_id, now, f"Camera/AI error: {error[:300]}"))

def normalize_vision_result(result, requested_color):
    if not isinstance(result, dict):
        raise ValueError("AI Vision response must be a JSON object")
    detections = result.get("detections")
    if not isinstance(detections, list):
        raise ValueError("AI Vision response is missing its detections list")
    if any(not isinstance(detection, dict) for detection in detections):
        raise ValueError("AI Vision returned an invalid detection entry")
    matching = [
        detection for detection in detections
        if isinstance(detection, dict) and str(detection.get("color", "")).upper() == requested_color.upper()
    ]
    if not detections:
        status = "NO_BOXES_DETECTED"
    elif len(matching) > 1:
        status = "MULTIPLE_MATCHES"
    elif len(matching) == 1:
        status = "MATCH_FOUND"
    else:
        status = "NO_MATCH"
    image_width = result.get("image_width")
    image_height = result.get("image_height")
    target = result.get("target")
    if not matching: target=None
    if matching:
        if not isinstance(image_width, int) or image_width <= 0:
            raise ValueError("AI Vision response is missing a valid image width")
        if not isinstance(image_height, int) or image_height <= 0:
            raise ValueError("AI Vision response is missing a valid image height")
        if not isinstance(target, dict):
            raise ValueError("AI Vision response is missing the matching target details")
        required_target_fields = {
            "colour", "confidence", "center_x", "center_y", "width", "height",
            "bearing_deg", "estimated_distance_cm",
        }
        if not required_target_fields.issubset(target):
            raise ValueError("AI Vision target details are incomplete")
        if type(target["bearing_deg"]) not in (int,float) or not math.isfinite(target["bearing_deg"]) or abs(target["bearing_deg"])>90:
            raise ValueError("Invalid numeric target.bearing_deg")
        if str(target["colour"]).upper() != requested_color.upper():
            raise ValueError("AI Vision target colour does not match the request")
    return {
        "requested_color": requested_color.upper(),
        "status": status,
        "number_of_detected_boxes": len(detections),
        "number_of_matching_boxes": len(matching),
        "detections": detections,
        "matching_boxes": matching,
        "selected_box": matching[0] if len(matching) == 1 else None,
        "image_width": image_width,
        "image_height": image_height,
        "target": target,
        "coordinate_unit": "pixels",
    }

def device_frame_response(task_id, requested_color, result):
    response = {
        "task_id": task_id,
        "device_state": "TARGET_FOUND" if result["number_of_matching_boxes"] else result["status"],
        "number_of_detected_boxes": result["number_of_detected_boxes"],
        "number_of_matching_boxes": result["number_of_matching_boxes"],
    }
    logger.info("Frame requested color: %s", requested_color.upper())
    for detection in result["detections"]:
        logger.info(
            "Detected box %s: bbox=%s color=%s confidence=%s",
            detection.get("box_id", "?"),
            detection.get("coordinates"),
            detection.get("color", "UNKNOWN"),
            detection.get("yolo_confidence", 0),
        )
    logger.info("Frame matching count: %s", result["number_of_matching_boxes"])
    target = result.get("target")
    if target is not None:
        logger.info(
            "Chosen target: colour=%s center=(%s,%s) size=%sx%s "
            "bearing_deg=%s estimated_distance_cm=%s",
            target["colour"],
            target["center_x"],
            target["center_y"],
            target["width"],
            target["height"],
            target["bearing_deg"],
            target["estimated_distance_cm"],
        )
        response.update({
            "image_width": result["image_width"],
            "image_height": result["image_height"],
            "target": target,
        })
    logger.info("Frame JSON response: %s", json.dumps(response, separators=(",", ":")))
    return response

async def process_task_image(task_id, raw, media_type, extension, capture_id=None):
    task = q("SELECT * FROM tasks WHERE id=?", (task_id,), one=True)
    if not task:
        raise HTTPException(404, "Task not found")
    original_path = save_image(raw, extension)
    now = time.time()
    if capture_id:
        if not db.begin_device_processing(task_id, capture_id, now, original_path):
            (CAPTURE_DIR / original_path).unlink(missing_ok=True)
            raise HTTPException(409, "Task capture is no longer assigned to this device")
    else:
        if not db.begin_manual_processing(task_id, now, original_path):
            (CAPTURE_DIR / original_path).unlink(missing_ok=True)
            raise HTTPException(409, "This task is already being captured or processed")
    q("INSERT INTO task_history(task_id,ts,event) VALUES(?,?,?)", (task_id, now, "Image received; sending to AI Vision"))
    try:
        if LOCAL:
            from .local_vision import detect
            ai_result = await asyncio.to_thread(detect,raw,task["color"].upper())
        else:
            async with httpx.AsyncClient(timeout=httpx.Timeout(90.0, connect=5.0)) as client:
                response = await client.post(
                    f"{AI_VISION_URL}/process",
                    data={"target_color": task["color"].upper()},
                    files={"file": (f"capture{extension}", raw, media_type)},
                )
                response.raise_for_status()
                ai_result = response.json()
        normalized = normalize_vision_result(ai_result, task["color"])
        encoded = ai_result.get("annotated_image")
        annotated_path = None
        if encoded:
            annotated = base64.b64decode(encoded, validate=True)
            if not annotated.startswith(b"\xff\xd8"):
                raise ValueError("AI Vision returned an invalid annotated JPEG")
            annotated_path = save_image(annotated, ".jpg")
        normalized["model_status"] = ai_result.get("status")
        end_time = time.time()
        ident_result = {
            "MATCH_FOUND": "MATCH",
            "MULTIPLE_MATCHES": "MULTIPLE_MATCHES",
            "NO_BOXES_DETECTED": "NO_BOXES_DETECTED",
            "NO_MATCH": "MISMATCH",
        }[normalized["status"]]
        q("UPDATE tasks SET device_state=?, vision_result=?, annotated_image_path=?, device_error=NULL, "
          "vision_updated_at=?, ident_result=? WHERE id=?",
          (normalized["status"], json.dumps(normalized), annotated_path, end_time, ident_result, task_id))
        aim = normalized["target"] if normalized["number_of_matching_boxes"] == 1 else None
        q("INSERT INTO frames(task_id,ts,image,bearing,share,matches) VALUES(?,?,?,?,?,?)",
          (task_id, end_time, annotated_path or original_path, aim["bearing_deg"] if aim else None,
           aim["width"] / normalized["image_width"] if aim else None, normalized["number_of_matching_boxes"]))
        for detection in normalized["detections"]:
            if not isinstance(detection, dict):
                continue
            details = json.dumps({
                "yolo_confidence": detection.get("yolo_confidence"),
                "color_pixel_ratio": detection.get("color_pixel_ratio"),
                "coordinates": detection.get("coordinates"),
                "width_pixels": detection.get("width_pixels"),
                "height_pixels": detection.get("height_pixels"),
            })
            detected_color = str(detection.get("color", "UNKNOWN")).upper()
            q("INSERT INTO identifications(task_id,box_id,detected_color,detected_pattern,confidence,result,created_at,details) "
              "VALUES(?,?,?,?,?,?,?,?)",
              (task_id, f"AI image box {detection.get('box_id', '?')}", detected_color, None,
               float(detection.get("yolo_confidence", 0) or 0),
               "MATCH" if detected_color == task["color"].upper() else "MISMATCH", end_time, details))
        q("INSERT INTO task_history(task_id,ts,event) VALUES(?,?,?)",
          (task_id, end_time, f"AI Vision: {normalized['status']}; {len(normalized['detections'])} box(es), "
           f"{len(normalized['matching_boxes'])} matching"))
        return normalized
    except (httpx.HTTPError, ValueError, TypeError) as exc:
        logger.exception("AI Vision processing failed for task %s", task_id)
        set_task_error(task_id, f"AI Vision processing failed: {exc}", capture_id)
        raise HTTPException(502, f"AI Vision processing failed: {exc}") from exc

def locked(fn):
    @functools.wraps(fn)
    def guard(*args,**kw):
        with db._lock:
            return fn(*args,**kw)
    return guard

# Keep idle sensor data in memory. Only authenticated device polls add samples.
from collections import deque
recent_ranges = deque(maxlen=12)
def clear_range():
    recent_ranges.clear()

BUILD = 80          # ESP32 sketch that matches this server
STM32 = "AGV4_80"   # STM32 program that matches this server
device = dict(last_seen=None, device_id="esp32-cam-01", held=False, error=None, build=None, stm=None, echo=None, cam=True, rssi=None)

CAMERA_FAILED = "The ESP32-CAM is online, but its camera module did not start. Switch off, reseat the camera ribbon cable and check the 5 V supply."

handed = {}         # task given to a robot that starts without asking back

def setup_problem():
    """Say which board still runs an old program."""
    if (device["build"] or 0) < BUILD:
        return "The ESP32-CAM runs an old sketch. Download a new one from Connect camera and upload it."
    if device["stm"] and device["stm"] != STM32:
        return f"The STM32 runs {device['stm']}. Flash STM32/Core/Src/main.c from this package ({STM32})."
    return None

def expire():
    q("UPDATE tasks SET status='failed',failure_reason='Request expired. Check the course before retrying.' "
      "WHERE action IN ('pick','deliver','release') AND status='pending' AND created_at<?",(time.time()-20,))

@app.get('/api/device/status')
@locked
def device_status():
    expire()
    online=bool(device["last_seen"] and time.time()-device["last_seen"]<=DEVICE_ONLINE_SECONDS)
    job=q("SELECT id,action,status FROM tasks WHERE status IN ('pending','active') ORDER BY created_at LIMIT 1",one=True)
    age = time.monotonic() - recent_ranges[-1][0] if recent_ranges else None
    paused = bool(job and job["status"]=="active")
    fresh = online and not paused and age is not None and age < 4
    return {**device, "setup_problem":setup_problem() if online else None, "online":online, "camera_ready":online and device["cam"],
            "error":CAMERA_FAILED if online and not device["cam"] else None, "server_build":BUILD, "job":job,
            "range_live":device.get("range_capable",False),
            "range_age":round(age,1) if age is not None else None,
            "mm":recent_ranges[-1][1] if fresh else None,
            "recent_mm":[mm for ts,mm in recent_ranges if time.monotonic()-ts < 20] if fresh else []}

def enqueue(action,color,location,description="",origin=""):
    info=device_status()
    if info["job"]:
        raise HTTPException(409,"Finish or cancel the current task first")
    if action!="check" and not info["online"]:
        raise HTTPException(409,"Wait for the ESP32-CAM to connect")
    if action!="release" and info["error"]:
        raise HTTPException(409,info["error"])
    if action in ("pick","deliver") and info["setup_problem"]:
        raise HTTPException(409,info["setup_problem"])
    if action in ("pick","deliver") and info["held"]:
        raise HTTPException(409,"Release the previous box in Camera & results first")
    if action=="release" and not info["held"]:
        raise HTTPException(409,"The gripper is already free")
    if action=="deliver" and color=="Orange":
        raise HTTPException(422,"Orange has no delivery route")
    if action!="deliver" and location!="Front":
        raise HTTPException(422,"Choose Front for this action")
    dest={"deliver":color+" route","pick":"Hold in place","check":"Camera check","release":"Release in place"}[action]
    n=q("SELECT COUNT(*) n FROM tasks",one=True)["n"]+1
    while q("SELECT id FROM tasks WHERE id=?",(f"TSK-{n:04d}",)): n+=1
    tid=f"TSK-{n:04d}"
    q("INSERT INTO tasks(id,color,destination,description,source_area,tag_pattern,status,created_at,relative_location,device_state,action) "
      "VALUES(?,?,?,?, 'Any','any','pending',?,?,'PENDING_CAPTURE',?)",(tid,color,dest,description,time.time(),location,action))
    q("INSERT INTO task_history(task_id,ts,event) VALUES(?,?,?)",(tid,time.time(),"Retry of "+origin if origin else "Queued"))
    return public_task(q("SELECT * FROM tasks WHERE id=?",(tid,),one=True))

@app.post("/api/tasks",status_code=201)
@locked
def create_task(t:TaskIn):
    return enqueue(t.action,t.color,t.relative_location,t.description)

@app.post("/api/tasks/{tid}/retry",status_code=201)
@locked
def retry(tid:str):
    t=q("SELECT * FROM tasks WHERE id=?",(tid,),one=True)
    if not t or t["status"] not in ("failed","stopped") or t["action"] not in ("check","pick","deliver"):
        raise HTTPException(409,"Only interrupted tasks can be retried")
    return enqueue(t["action"],t["color"],t["relative_location"],t["description"],tid)

@app.post("/api/gripper/release",status_code=201)
@locked
def release():
    return enqueue("release","Gripper","Front")

@app.get("/api/tasks")
def list_tasks(): return [public_task(task) for task in q("SELECT * FROM tasks ORDER BY created_at DESC")]

@app.get("/api/tasks/{tid}")
def get_task(tid: str):
    t = q("SELECT * FROM tasks WHERE id=?", (tid,), one=True)
    if not t: raise HTTPException(404, "Task not found")
    return {**public_task(t), "identifications": q("SELECT * FROM identifications WHERE task_id=? ORDER BY id", (tid,)), "history": q("SELECT * FROM task_history WHERE task_id=? ORDER BY id", (tid,)),
            "frames": q("SELECT id,ts,bearing,share,matches FROM frames WHERE task_id=? ORDER BY id", (tid,))}

@app.get("/api/tasks/{tid}/image/{kind}")
def task_image(tid: str, kind: str):
    task = q("SELECT original_image_path, annotated_image_path FROM tasks WHERE id=?", (tid,), one=True)
    if not task: raise HTTPException(404, "Task not found")
    field = {"original": "original_image_path", "annotated": "annotated_image_path"}.get(kind)
    if not field: raise HTTPException(404, "Image not found")
    name = task[field]
    if not name: raise HTTPException(404, "Image not found")
    path = (CAPTURE_DIR / Path(name).name).resolve()
    if path.parent != CAPTURE_DIR.resolve() or not path.is_file():
        raise HTTPException(404, "Image not found")
    media_type = {".png": "image/png", ".webp": "image/webp", ".bmp": "image/bmp"}.get(
        path.suffix.lower(), "image/jpeg"
    )
    return FileResponse(path, media_type=media_type)

@app.get("/api/tasks/{tid}/frames/{fid}")
def frame_image(tid: str, fid: int):
    row = q("SELECT image FROM frames WHERE id=? AND task_id=?", (fid, tid), one=True)
    path = CAPTURE_DIR / Path(row["image"]).name if row else None
    if not path or not path.is_file(): raise HTTPException(404, "Image not found")
    return FileResponse(path)

class CaptureError(BaseModel):
    capture_id: str
    message: str

def add_notes(tid, notes):
    """Progress notes as age_ms~text|age_ms~text| sent along with other requests."""
    now = time.time()
    for part in (notes or "")[:20000].split("|"):
        age, mark, text = part.partition("~")
        if mark and age.isdigit() and text.strip():
            q("INSERT INTO task_history(task_id,ts,event) VALUES(?,?,?)",
              (tid, now - min(int(age), 600000) / 1000, "AGV device (active): " + text.strip()[:300]))

class DeviceTaskStatus(BaseModel):
    notes: str = ""
    own_look: bool = False   # the robot found the box itself; its photo may come late or not at all
    status: str
    message: str = ""
    capture_id: str
    holding: bool

def observe(fw,held,token):
    require_device_token(token)
    if fw!=50: raise HTTPException(409,"Install the paired v5 Classic camera sketch")
    device.update(last_seen=time.time(),held=held)

RESETS = {
    1: "The ESP32-CAM was switched off and on, or lost power completely",
    3: "The ESP32-CAM restarted itself", 4: "The ESP32-CAM program crashed and restarted",
    5: "The ESP32-CAM froze and restarted", 6: "The ESP32-CAM froze and restarted", 7: "The ESP32-CAM froze and restarted",
    9: "The ESP32-CAM restarted because its 5 V dropped too low, usually when the motors start. Give it a stronger or separate 5 V supply",
}
@app.post("/api/device/ready")
@locked
def ready(fw:int, held:bool, build:int=0, cam:bool=True, reset:int=0, token:Optional[str]=Header(None,alias="X-Device-Token")):
    observe(fw,held,token)
    why = (RESETS.get(reset, f"The ESP32-CAM restarted (code {reset})") if reset else "The Wi-Fi connection dropped and came back") + ". Inspect the robot before retrying."
    for t in q("SELECT id FROM tasks WHERE status='active'"):
        q("INSERT INTO task_history(task_id,ts,event) VALUES(?,?,?)", (t["id"], time.time(), "AGV device (failed): " + why))
    device.update(build=build,stm=None,echo=None,cam=cam)
    clear_range()
    device["range_capable"]=False
    q("UPDATE tasks SET status='failed', failure_reason=? "
      "WHERE status='active' OR (status='pending' AND (action!='check' OR device_state='CAPTURING'))", (why,))
    return {"protocol":50}

@app.get("/api/device/next-task")
@locked
def next_device_task(fw:int, held:bool, mm:Optional[int]=None, build:int=0, cam:bool=True, echo:Optional[int]=None, stm:str="", rssi:Optional[int]=None, own:bool=False, token:Optional[str]=Header(None,alias="X-Device-Token")):
    observe(fw,held,token)
    device.update(build=build,stm=stm[:20] or None,echo=echo,cam=cam,rssi=rssi)
    expire()
    running = q("SELECT id FROM tasks WHERE status='active'", one=True)
    if running and running["id"] == handed.get("id"):
        # The robot asks for work only when it is idle, so the task never reached it.
        why = "The task was lost on the way to the robot (weak Wi-Fi). It did not move. Create the task again."
        q("UPDATE tasks SET status='failed',failure_reason=?,completed_at=? WHERE id=?", (why, time.time(), running["id"]))
        q("INSERT INTO task_history(task_id,ts,event) VALUES(?,?,?)", (running["id"], time.time(), "AGV device (failed): " + why))
        handed.clear()
        return {}
    if running:return {}
    capture_id = uuid.uuid4().hex
    task = db.claim_next_device_task(capture_id, time.time(), CAPTURE_LEASE_SECONDS)
    if not task:
        device["range_capable"]=mm is not None
        now = time.monotonic()
        if mm is None or (recent_ranges and now-recent_ranges[-1][0] >= 4):
            clear_range()
        if mm is not None:
            recent_ranges.append((now,mm if -1 <= mm <= 5000 else -1))
        return {}
    clear_range()
    handed.clear()
    if own and task["action"] in ("pick", "deliver"):
        # This robot starts at once, without a separate "starting" message.
        q("UPDATE tasks SET status='active' WHERE id=?", (task["id"],))
        handed["id"] = task["id"]
    q("INSERT INTO task_history(task_id,ts,event) VALUES(?,?,?)",
      (task["id"], time.time(), f"Leased to ESP32-CAM (capture attempt {task['capture_count']})"))
    return {
        "task_id": task["id"], "protocol":50,
        "capture_id": capture_id,
        "requested_color": task["color"].upper(),
        "destination": task["destination"],
        "relative_location": task["relative_location"] or "Front",
        "source_area": task["source_area"],
        "tag_pattern": task["tag_pattern"],
        "description": task["description"] or "",
        "capture_attempt": task["capture_count"],
        "action":task["action"],
        "movement_enabled": task["action"] in ("pick","deliver","release"),
    }

@app.post("/api/device/{tid}/frame")
async def receive_device_frame(
    tid: str,
    file: UploadFile = File(...),
    x_capture_id: Optional[str] = Header(None, alias="X-Capture-ID"),
    x_device_token: Optional[str] = Header(None, alias="X-Device-Token"),
    x_note: Optional[str] = Header(None, alias="X-Note"),
    x_photo_age: int = Header(0, alias="X-Photo-Age"),
):
    require_device_token(x_device_token)
    task = q("SELECT * FROM tasks WHERE id=?", (tid,), one=True)
    if not task:
        raise HTTPException(404, "Task not found")
    if task["action"]=="release" or task["status"]!="active": raise HTTPException(409,"No active capture")
    if not x_capture_id:
        raise HTTPException(422, "X-Capture-ID header is required")
    if task["capture_id"] != x_capture_id:
        raise HTTPException(409, "Capture lease is missing or expired")
    if task["device_state"] not in (
        "CAPTURING",
        "NO_MATCH",
        "NO_BOXES_DETECTED",
        "MATCH_FOUND",
        "MULTIPLE_MATCHES",
    ):
        raise HTTPException(409, f"Task is not awaiting a frame ({task['device_state']})")
    device["last_seen"] = time.time()
    add_notes(tid, x_note)
    raw, _, media_type, extension = await read_image(file, require_jpeg=True)
    result = await process_task_image(tid, raw, media_type, extension, x_capture_id)
    if x_photo_age > 0:   # taken earlier, sent after the work
        q("UPDATE frames SET ts=ts-? WHERE id=(SELECT MAX(id) FROM frames WHERE task_id=?)", (min(x_photo_age, 600000) / 1000, tid))
    reply = device_frame_response(tid, task["color"], result)
    reply["capture_id"] = x_capture_id
    reply["movement_enabled"] = task["action"] in ("pick","deliver") and result["number_of_matching_boxes"]==1
    return reply

@app.post("/api/device/{tid}/capture-error")
def device_capture_error(
    tid: str,
    error: CaptureError,
    x_device_token: Optional[str] = Header(None, alias="X-Device-Token"),
):
    require_device_token(x_device_token)
    task = q("SELECT device_state, capture_id FROM tasks WHERE id=?", (tid,), one=True)
    if not task:
        raise HTTPException(404, "Task not found")
    if task["device_state"] != "CAPTURING" or task["capture_id"] != error.capture_id:
        raise HTTPException(409, "Capture lease is missing or expired")
    set_task_error(tid, error.message, error.capture_id)
    return {"task_id": tid, "device_state": "ERROR"}

@app.post("/api/device/task/{tid}/status")
@locked
def device_task_status(
    tid: str,
    update: DeviceTaskStatus,
    x_device_token: Optional[str] = Header(None, alias="X-Device-Token"),
):
    require_device_token(x_device_token)
    task = q("SELECT * FROM tasks WHERE id=?", (tid,), one=True)
    if not task:
        raise HTTPException(404, "Task not found")
    expire()
    task=q("SELECT * FROM tasks WHERE id=?",(tid,),one=True)
    if task["status"] not in ("pending","active") or not update.capture_id or task["capture_id"]!=update.capture_id:
        raise HTTPException(409,"Expired or duplicate attempt")
    mapped="active" if update.status=="in_progress" else update.status
    now=time.time()
    if mapped not in ("active","failed"):
        expected={"deliver":"completed","pick":"picked","release":"released","check":"checked"}
        if task["status"]!="active" or mapped!=expected.get(task["action"]):
            raise HTTPException(409,"Unexpected completion")
        if mapped in ("picked","completed") and task["device_state"]!="MATCH_FOUND" and not update.own_look:
            raise HTTPException(409,"Missing colour match")
        if mapped!="checked" and update.holding!=(mapped=="picked"):
            raise HTTPException(409,"Gripper state mismatch")
    add_notes(tid, update.notes)
    clear_range()
    device.update(held=update.holding,last_seen=now)
    terminal=mapped!="active"
    q("UPDATE tasks SET status=?, completed_at=?, failure_reason=?, device_state=CASE "
      "WHEN ? AND device_state IN ('CAPTURING','PROCESSING') THEN 'NOT_QUEUED' ELSE device_state END WHERE id=?",
      (mapped,now if terminal else None,update.message[:500] if mapped=="failed" else None,terminal,tid))
    msg = update.message.strip() if update.message else mapped
    q("INSERT INTO task_history(task_id,ts,event) VALUES(?,?,?)", (tid, now, f"AGV device ({mapped}): {msg[:300]}"))
    return {"task_id": tid, "status": mapped}

@app.post("/api/tasks/{tid}/manual-frame")
async def manual_task_frame(tid: str, file: UploadFile = File(...)):
    task = q("SELECT * FROM tasks WHERE id=?", (tid,), one=True)
    if not task:
        raise HTTPException(404, "Task not found")
    raw, _, media_type, extension = await read_image(file)
    if task["action"]!="check" or task["status"]!="pending": raise HTTPException(409,"Manual frames require camera check mode")
    result = await process_task_image(tid, raw, media_type, extension)
    q("UPDATE tasks SET status='checked',completed_at=? WHERE id=?",(time.time(),tid))
    return result

@app.post("/api/tasks/{tid}/cancel-queued")
def cancel_queued(tid:str):
    with db._lock:
        row=db._c.execute("UPDATE tasks SET status='stopped',failure_reason='Cancelled before capture' WHERE id=? AND status='pending' AND device_state='PENDING_CAPTURE'",(tid,)).rowcount
        db._c.commit()
    if not row: raise HTTPException(409,"Already started or no longer queued")
    return {"cancelled":True}
