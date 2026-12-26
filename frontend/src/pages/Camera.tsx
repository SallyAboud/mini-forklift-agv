import Range from '../Range'
import Offline from '../Offline'
import { useEffect, useState } from 'react'
import { api, COLOR_HEX } from '../api'

type Task = {
  id: string
  color: string
  destination: string
  relative_location?: string
  status: string
  device_state?: string
}

type Detection = {
  box_id: number
  color: string
  yolo_confidence: number | null
  color_pixel_ratio: number
  coordinates: number[]
  width_pixels: number
  height_pixels: number
}

type VisionResult = {
  requested_color: string
  status: string
  number_of_detected_boxes: number
  number_of_matching_boxes: number
  detections: Detection[]
  target?: {bearing_deg?:number} | null
  model_status?:string
  selected_box: Detection | null
  coordinate_unit: string
}

type DeviceStatus = {
  held?:boolean; job?:any;
  online: boolean
  camera_ready: boolean
  last_seen: number | null
  device_id: string | null
  error: string | null
}

const stateText: Record<string, string> = {
  PENDING_CAPTURE: 'Waiting for ESP32-CAM',
  CAPTURING: 'Capturing image',
  PROCESSING: 'AI Vision processing',
  MATCH_FOUND: 'One matching box identified',
  NO_MATCH: 'Requested colour not found',
  NO_BOXES_DETECTED: 'No boxes detected',
  MULTIPLE_MATCHES: 'Multiple matching boxes - no target selected',
  ERROR: 'Capture or AI processing failed',
  NOT_QUEUED: 'Not queued for camera capture',
}

export default function Camera({ show,go,state }: any) {
  const [tasks, setTasks] = useState<Task[]>([])
  const [taskId, setTaskId] = useState('')
  const [taskDetail, setTaskDetail] = useState<any>(null)
  const device: DeviceStatus = state ?? {online:false,camera_ready:false,last_seen:null,device_id:null,error:null}
  const [manualMode, setManualMode] = useState(false)
  const [file, setFile] = useState<File | null>(null)
  const [busy, setBusy] = useState(false)
  const [error, setError] = useState('')
  const task = tasks.find(t => t.id === taskId)
  const color = task?.color?.toUpperCase() || ''
  const result = taskDetail?.vision_result as VisionResult | null

  useEffect(() => {
    api('/tasks').then((loaded: Task[]) => {
      setTasks(loaded)
      const savedId = localStorage.getItem('agv-selected-task') || ''
      const chosen = loaded.find(t => t.id === savedId) ||
        loaded.find(t => ['PENDING_CAPTURE', 'CAPTURING', 'PROCESSING'].includes(t.device_state || '')) ||
        loaded[0]
      if (chosen) setTaskId(chosen.id)
    }).catch((e: any) => setError(`Could not load tasks: ${e.message}`))
  }, [])

  useEffect(() => {
    let active = true
    const refresh = async () => {
      if (taskId) {
        try {
          const current = await api(`/tasks/${encodeURIComponent(taskId)}`)
          if (active) {
            setTaskDetail(current)
            setTasks(previous => previous.map(item => item.id === current.id ? { ...item, ...current } : item))
          }
        } catch (e: any) {
          if (active) setError(`Could not refresh task results: ${e.message}`)
        }
      }
    }
    refresh()
    const timer = window.setInterval(refresh, 2000)
    return () => { active = false; window.clearInterval(timer) }
  }, [taskId])

  const selectTask = (id: string) => {
    setTaskId(id)
    localStorage.setItem('agv-selected-task', id)
    setTaskDetail(null)
    setFile(null)
    setError('')
  }

  const uploadManualImage = async () => {
    if (!task || !file) return
    setBusy(true)
    setError('')
    const form = new FormData()
    form.append('file', file)
    try {
      await api(`/tasks/${encodeURIComponent(task.id)}/manual-frame`, { method: 'POST', body: form })
      show?.(`Image sent to AI Vision for task ${task.id}`)
      setFile(null)
      const current = await api(`/tasks/${encodeURIComponent(task.id)}`)
      setTaskDetail(current)
    } catch (e: any) {
      setError(e.message || 'Could not process the uploaded image.')
    } finally {
      setBusy(false)
    }
  }

  const statusText = result?.status
    ? stateText[result.status] || result.status.replace(/_/g, ' ')
    : stateText[taskDetail?.device_state || task?.device_state || ''] || 'No camera result yet'
  const statusTone = result?.status === 'MATCH_FOUND'
    ? 'bg-emerald-500/15 text-emerald-700 dark:text-emerald-300'
    : ['NO_MATCH', 'NO_BOXES_DETECTED', 'MULTIPLE_MATCHES', 'ERROR'].includes(result?.status || '')
      ? 'bg-amber-500/15 text-amber-800 dark:text-amber-200'
      : 'bg-steel-100 dark:bg-steel-800'
  const issue=async (release:boolean)=>{
    const text=release?'Support the load and clear the jaws. Open the gripper now?':'Return the robot to its original start mark and heading. Place the box in the camera view within range of the sensor, clear the path and start a fresh attempt?'
    if(!window.confirm(text))return
    setBusy(true);setError('')
    try{
      const t=await api(release?'/gripper/release':'/tasks/'+taskId+'/retry',{method:'POST'})
      setTasks(prev=>[t,...prev]);selectTask(t.id);show('Queued '+t.id)
    }catch(e:any){setError(e.message)}finally{setBusy(false)}
  }
  const deviceEvent=taskDetail?.history?.filter((v:any)=>v.event.startsWith('AGV device')).at(-1)?.event
  const failure=taskDetail?.failure_reason || ''
  const log=[
    ...(taskDetail?.history||[]).filter((v:any)=>v.event.startsWith('AGV device')).map((v:any)=>({key:'h'+v.id,ts:v.ts,
      text:v.event.replace(/^AGV device \((\w+)\): /,(_:string,s:string)=>s==='active'?'':s[0].toUpperCase()+s.slice(1)+': '),bad:v.event.startsWith('AGV device (failed)')})),
    ...(taskDetail?.frames||[]).map((f:any,i:number)=>({key:'f'+f.id,ts:f.ts,img:`/api/tasks/${taskDetail.id}/frames/${f.id}`,
      text:`Photo ${i+1}: `+(f.matches===1?(Math.abs(f.bearing)<=5?'box centered':'box '+Math.abs(f.bearing).toFixed(1)+'° '+(f.bearing>0?'right':'left'))+`, fills ${Math.round(f.share*100)}% of the width`:f.matches?f.matches+' matching boxes':'no matching box')})),
  ].sort((a:any,b:any)=>a.ts-b.ts)
  const quiet=log.length?Math.max(0,Math.round(Date.now()/1000-log[log.length-1].ts)):0
  const help:Record<string,string>={'1':'Echo lost or unstable. Face a flat surface directly at the sensor.','2':'Range outside 2–100 cm or target lost during pickup. Check that the sensor faces the flat side of one box.','3':'The robot could not come closer. Push it by hand until the box sits between the jaws and read the live distance. If that is more than 6 cm, the stop distance must be larger.','4':'Disconnect the ST-Link and restart the STM32.','5':'Check shared ground, GPIO14 to PA10, GPIO13 to PA9 and power.','6':'Stop or unexpected serial data. Check UART wiring and other senders.','7':'The gripper must start open.','8':'Invalid timed movement.'}
  const hint=(/at full power/.test(failure)?help['3']:help[failure.match(/ERR ([1-8])\b/)?.[1]||'']) || (/off center|in the photo|sight of the box/i.test(failure)?'Look at the photos in the step log below to see where the box was each time.':'')
  const imageVersion = taskDetail?.vision_updated_at || taskDetail?.captured_at || ''

  return (
    <div className="space-y-4">
      <div>
        <h1 className="text-xl font-semibold">Camera &amp; results</h1>
        <p className="mt-1 text-sm opacity-70">Live distance updates while idle. Task results refresh every two seconds.</p>
      </div>

      <Offline state={state}/>
      <Range state={state}/>
      <div className="grid gap-3 lg:grid-cols-2">
        <div className="card flex flex-wrap items-center justify-between gap-3">
          <div><div className="text-sm font-medium">ESP32-CAM connection</div><div className="text-xs opacity-70">{device.device_id || 'esp32-cam-01'}{device.last_seen ? ` · seen ${new Date(device.last_seen * 1000).toLocaleTimeString()}` : ''}</div></div>
          <span className={`rounded px-2 py-1 text-xs font-semibold ${device.online ? 'bg-emerald-500/15 text-emerald-700 dark:text-emerald-300' : 'bg-red-500/15 text-red-700 dark:text-red-300'}`}>
            {device.online ? (device.camera_ready ? 'ONLINE · CAMERA READY' : 'ONLINE · CAMERA ERROR') : 'OFFLINE'}
          </span>
        </div>
        <div className="card">
          <div className="text-sm font-medium">Selected task</div>
          <div className="mt-1 font-mono text-sm">{task?.id || 'No task selected'}</div>
          <div className="mt-1 text-xs opacity-70">{task ? `${task.color} · ${task.destination} · ${task.relative_location || 'Front'}` : 'Create a task to queue a camera capture.'}</div>
        </div>
      </div>

      {device.held && !device.job && <div className="card flex flex-wrap items-center justify-between gap-3 text-sm"><span>Grip commanded or uncertain. Support any load before opening.</span><button className="btn-primary" disabled={!device.online||busy} onClick={()=>issue(true)}>Release gripper</button></div>}
      {device.error && <p className="rounded border border-red-500/40 bg-red-500/10 p-3 text-sm text-red-600">{device.error}</p>}

      {taskDetail && log.length>0 && <section className="card" aria-label="Step log">
        <h2 className="font-semibold">Step log · {taskDetail.id}</h2>
        <p className="mt-1 text-xs opacity-70">Every photo and move, in order. If a task fails, the last lines show where it stopped.</p>
        <ol className="mt-3 max-h-96 space-y-2 overflow-y-auto text-sm">
          {log.map((e:any)=><li key={e.key} className={'flex items-center gap-3 border-t border-steel-200 pt-2 dark:border-steel-700 '+(e.bad?'font-semibold text-red-600 dark:text-red-400':'')}>
            <span className="w-14 shrink-0 text-xs tabular-nums opacity-70">+{Math.max(0,e.ts-log[0].ts).toFixed(1)} s</span>
            {e.img && <a href={e.img} target="_blank" rel="noreferrer"><img src={e.img} alt={e.text} loading="lazy" className="w-24 rounded"/></a>}
            <span className="min-w-0 break-words">{e.text}</span></li>)}
        </ol>
        {taskDetail.status==='active' && <p role="status" className="mt-3 border-t border-steel-200 pt-2 text-sm dark:border-steel-700">
          {quiet<45?`Robot is working. The photo and step lines arrive when it finishes (last news ${quiet} s ago).`
            :<b className="text-amber-600 dark:text-amber-400">No news for {quiet} s. The ESP32-CAM may have restarted or lost Wi-Fi. If the white light starts flashing in groups again, it restarted.</b>}</p>}
      </section>}

      <div className="grid gap-4 lg:grid-cols-2">
        <section className="card space-y-4">
          <div>
            <label className="mb-2 block text-sm font-medium">Task</label>
            <select className="input" value={taskId} onChange={e => selectTask(e.target.value)}>
              <option value="">Choose a task…</option>
              {tasks.map(t => <option key={t.id} value={t.id}>{t.id} · {t.color} · {t.destination} ({t.status})</option>)}
            </select>
            {task && <div className="mt-2 rounded bg-steel-100 p-3 text-sm dark:bg-steel-800">
              <div><span className="opacity-70">Requested box colour:</span> <b>{task.color}</b></div>
              <div><span className="opacity-70">Destination:</span> <b>{task.destination}</b></div>
              <div><span className="opacity-70">Relative position:</span> <b>{task.relative_location || 'Front'}</b></div>
              <div><span className="opacity-70">Capture / AI state:</span> <b>{stateText[taskDetail?.device_state || task.device_state || ''] || taskDetail?.device_state || 'Waiting'}</b></div>
            </div>}
          </div>

          <div className="rounded border border-steel-200 p-3 text-sm dark:border-steel-700">
            <div className="font-medium">Robot task</div>
            <p className="mt-1 opacity-70">{taskId ? (taskDetail?.action || 'Camera') + ' · ' + (taskDetail?.status || 'Loading') : 'No task needed for live distance.'}</p>
            {deviceEvent && <p className="mt-2 break-words">{deviceEvent}</p>}
            {failure && <div role="alert" className="mt-3 rounded border border-red-500 p-3"><b>{failure}</b><p>{hint}</p></div>}
            {taskDetail?.status==='pending' && taskDetail?.device_state==='PENDING_CAPTURE' && <button className="btn-ghost mt-3" onClick={()=>api('/tasks/'+taskId+'/cancel-queued',{method:'POST'}).catch(e=>setError(e.message))}>Cancel queued task</button>}
            {['failed','stopped'].includes(taskDetail?.status) && taskDetail.action!=='release' && <div className="mt-3 space-y-2"><p>Fix the issue and restore the starting position. Retry takes a new photo and checks distance again. Leave power on.</p>
            <button className="btn-primary w-full" disabled={busy||!device.online||!!device.job||(device.held && taskDetail.action!=='check')} onClick={()=>issue(false)}>Retry task</button></div>}
            <button className="btn-ghost mt-3 w-full" onClick={()=>go('new')}>New task</button>
            <p className="mt-2 text-xs">Use the physical power switch to stop the robot.</p>
          </div>

          {taskDetail?.action==='check' && taskDetail?.status==='pending' && <button className="btn-ghost w-full" onClick={() => { setManualMode(!manualMode); setFile(null); setError('') }}>
            {manualMode ? 'Return to automatic camera workflow' : 'Use manual image fallback'}
          </button>}
          {manualMode && taskDetail?.status==='pending' && <>
            <div>
              <label className="mb-2 block text-sm font-medium">Upload a test image for the selected task</label>
              <input type="file" accept="image/*" className="input" onChange={e => setFile(e.target.files?.[0] || null)} />
              {file && <p className="mt-1 text-xs opacity-70">{file.name} · {(file.size / 1024 / 1024).toFixed(2)} MB (5 MB maximum)</p>}
            </div>
            <button className="btn-primary w-full" onClick={uploadManualImage} disabled={!task || !file || busy}>
              {busy ? 'Sending to AI Vision…' : 'Process manual test image'}
            </button>
          </>}
          {error && <p className="rounded border border-red-500/40 bg-red-500/10 p-3 text-sm text-red-600 dark:text-red-300">{error}</p>}
        </section>

        <section className="card space-y-3">
          <h2 className="font-semibold">Camera result</h2>
          {!task ? <p className="text-sm opacity-70">Select or create a task to view camera results.</p> : <>
            <div className={`rounded p-3 text-center text-base font-bold ${statusTone}`}>{statusText}</div>
            {taskDetail?.device_error && <p className="rounded border border-red-500/40 bg-red-500/10 p-3 text-sm text-red-600">{taskDetail.device_error}</p>}
            {result ? <>
              <div className="grid grid-cols-2 gap-3 text-center">
                <div className="rounded bg-steel-100 p-3 dark:bg-steel-800"><div className="text-2xl font-bold">{result.number_of_detected_boxes}</div><div className="text-xs opacity-70">Boxes detected</div></div>
                <div className="rounded bg-steel-100 p-3 dark:bg-steel-800"><div className="text-2xl font-bold">{result.number_of_matching_boxes}</div><div className="text-xs opacity-70">{color} matches</div></div>
              </div>
              {result.selected_box && <div className="rounded border border-emerald-500/40 bg-emerald-500/5 p-3 text-sm">
                One {color} box is uniquely identified (box {result.selected_box.box_id}). {typeof result.target?.bearing_deg==='number' ? 'Bearing '+result.target.bearing_deg.toFixed(1)+'° · '+(Math.abs(result.target.bearing_deg)<=5?'Centered':result.target.bearing_deg<0?'Left of center':'Right of center'):'Bearing unavailable'}
              </div>}
              {result.status === 'MULTIPLE_MATCHES' && <p className="text-sm text-amber-700 dark:text-amber-300">More than one box matches {color}; no box was selected.</p>}
              {result.status === 'NO_MATCH' && <p className="text-sm opacity-70">Boxes were detected, but none matched {color}.</p>}
              {result.status === 'NO_BOXES_DETECTED' && <p className="text-sm opacity-70">No colour regions were detected in the captured image.</p>}
              <div className="grid gap-3 lg:grid-cols-2">
                {taskDetail.image_urls?.original && <div><h3 className="mb-1 text-sm font-medium">Original captured image</h3><img src={`${taskDetail.image_urls.original}?v=${imageVersion}`} alt="Original camera capture" className="w-full rounded border border-steel-200 dark:border-steel-700" /></div>}
                {taskDetail.image_urls?.annotated && <div><h3 className="mb-1 text-sm font-medium">{result.model_status || "Annotated image"}</h3><img src={`${taskDetail.image_urls.annotated}?v=${imageVersion}`} alt="AI annotated camera capture" className="w-full rounded border border-steel-200 dark:border-steel-700" /></div>}
              </div>
              <div>
                <h3 className="mb-2 text-sm font-medium">Detected box details (coordinates are pixels)</h3>
                {result.detections.length === 0 ? <p className="text-sm opacity-70">No detection details.</p> : <div className="overflow-x-auto">
                  <table className="w-full min-w-[560px] text-left text-xs">
                    <thead><tr className="border-b border-steel-200 dark:border-steel-700"><th className="py-2">Box</th><th>Colour</th><th>YOLO confidence</th><th>Colour pixel ratio</th><th>Coordinates (x1,y1,x2,y2)</th><th>Size (px)</th><th>Target</th></tr></thead>
                    <tbody>{result.detections.map(d => <tr key={d.box_id} className="border-b border-steel-100 dark:border-steel-800">
                      <td className="py-2">{d.box_id}</td>
                      <td><span className="mr-1 inline-block h-2.5 w-2.5 rounded-full" style={{ backgroundColor: COLOR_HEX[d.color[0] + d.color.slice(1).toLowerCase()] || '#888' }} />{d.color}</td>
                      <td>{d.yolo_confidence==null?'—':(d.yolo_confidence*100).toFixed(1)+'%'}</td><td>{(d.color_pixel_ratio * 100).toFixed(1)}%</td>
                      <td className="font-mono">{d.coordinates?.join(', ')}</td><td>{d.width_pixels} × {d.height_pixels}</td>
                      <td>{result.selected_box?.box_id === d.box_id ? 'Selected' : d.color === color ? 'Match' : '—'}</td>
                    </tr>)}</tbody>
                  </table>
                </div>}
              </div>
            </> : <>
              <p className="text-sm opacity-70">{taskDetail?.device_state === 'PROCESSING' ? 'AI Vision is processing the captured image.' : 'Waiting for the ESP32-CAM to capture this task. Results update automatically.'}</p>
              {taskDetail?.image_urls?.original && <div><h3 className="mb-1 text-sm font-medium">Original captured image</h3><img src={`${taskDetail.image_urls.original}?v=${imageVersion}`} alt="Original camera capture" className="w-full rounded border border-steel-200 dark:border-steel-700" /></div>}
            </>}
          </>}
        </section>
      </div>
    </div>
  )
}
