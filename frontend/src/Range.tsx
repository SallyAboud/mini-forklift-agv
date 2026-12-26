import { Radio, Waves } from 'lucide-react'

type RangeState = {
  online: boolean
  job?: {status: string}
  range_live: boolean
  range_age: number | null
  mm: number | null
  recent_mm?: number[]
  echo?: number | null
  setup_problem?: string | null
}

function reading(mm:number) {
  if (mm < 0) return 'STM32 link error'
  if (mm === 0) return 'No echo'
  return (mm / 10).toFixed(1) + ' cm'
}

export default function Range({state}: {state: RangeState | null}) {
  const mm=state?.mm ?? null
  const paused=state?.job?.status==='active'
  const values=state?.recent_mm ?? []
  const valid=mm!==null && mm>0
  const inRange=valid && mm>=20 && mm<=1000
  const fresh=mm!==null
  const label=paused?'Paused':!state?.online?'Offline':fresh?'Live':state.range_age!=null?'Stale':'Waiting'
  const value=mm===null?'—':reading(mm)
  const hint=paused?'Live readings resume when the task ends.'
    :!state?'Waiting for the laptop server…'
    :!state.online?'Waiting for the ESP32-CAM to connect.'
    :mm===null?(state.range_age!=null?'No fresh sample. Check the ESP32-CAM connection.'
        :state.range_live?'Waiting for the next reading…':'Waiting for readings. Use the Classic Live ESP32 sketch.')
    :mm<0?'Check STM32 power, shared ground and serial wiring.'
    :mm===0?(state.echo===1?'Wiring problem: ECHO is stuck high. Check the ECHO wire to PB11 and the sensor.'
        :state.echo===2?'Wiring problem: the sensor does not answer. Check its 5 V, ground, TRIG to PB10 and ECHO to PB11.'
        :state.echo===3?'The sensor works, but no sound came back. Nothing within about 4 m, or the surface is angled or soft.'
        :'No return pulse. Check sensor power and aim at a flat surface.')
    :mm<20?'Too close for pickup. Move the box farther away.'
    :mm>1000?'Farther than 100 cm. The robot uses the camera to come closer first.'
    :mm<=60?'At or inside the 6 cm stop distance · Keep hands clear.'
    :'In pickup range · 2–100 cm · Stop at 6 cm'
  const badge=!fresh?'bg-slate-500/15 text-slate-600 dark:text-slate-300'
    :inRange?'bg-emerald-500/15 text-emerald-800 dark:text-emerald-300'
    :'bg-amber-500/15 text-amber-800 dark:text-amber-300'
  return <section className="card" aria-label="Ultrasonic distance">
    <div className="flex flex-wrap items-center gap-3">
      <h2 className="flex items-center gap-2 font-semibold"><Waves className="text-teal-600 dark:text-teal-300" size={19}/>Ultrasonic distance</h2>
      <span className={'flex items-center gap-1 rounded px-2 py-1 text-xs font-semibold '+badge}>{fresh && <Radio size={14}/>}{label}</span>
      {fresh && <span className="ml-auto text-xs tabular-nums opacity-70">Received {state?.range_age?.toFixed(1)} s ago</span>}
    </div>
    <div className="mt-3 grid items-end gap-4 md:grid-cols-2">
      <div>
        <output className="text-3xl font-semibold tracking-tight tabular-nums" aria-live="off">{value}</output>
        <p className="mt-1 text-sm opacity-80">{hint}</p>
      </div>
      {fresh && <div>
        <div className="flex items-end gap-1 h-12" aria-label="Recent readings, oldest first">
          {values.map((d,i)=><div key={i} title={reading(d)} className="flex flex-1 h-full items-end rounded-sm bg-steel-100 dark:bg-steel-800">
            {d<=0 ? <span className="w-full self-center text-center text-amber-600 dark:text-amber-400">×</span> :
              <div className={'w-full rounded-sm '+(d<20||d>1000?'bg-amber-500':'bg-teal-500')} style={{height:Math.max(2,Math.min(100,d/10))+'%'}}/>}
          </div>)}
        </div>
        <div className="mt-1 flex justify-between text-xs opacity-70"><span>Recent readings · 0–100 cm scale</span><span>Latest →</span></div>
      </div>}
    </div>
    {state?.setup_problem && <p role="alert" className="mt-3 rounded border border-red-500 p-3 text-sm font-medium">{state.setup_problem}</p>}
  </section>
}
