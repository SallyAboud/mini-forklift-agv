import {useState} from 'react'
import {api,COLOR_HEX} from '../api'
const routes:Record<string,string>={Purple:'50',Red:'67 + 20',Blue:'84 + 40',Yellow:'101 + 60',Green:'118 + 80'}
export default function NewTask({go,show,state}:any){
 const [action,act]=useState('check'),[color,choose]=useState('Red'),[position,face]=useState('Front')
 const [busy,wait]=useState(false),[err,error]=useState('')
 const real=action!=='check', delivery=action==='deliver'
 const send=async()=>{
   if(real && !window.confirm('Start real movement? Check the start mark, clear the path and keep the physical power switch within reach.'))return
   wait(true);error('')
   try{
     const data=await api('/tasks',{method:'POST',body:{color,action,relative_location:position,destination:delivery?color+' route':real?'Hold in place':'Camera check'}})
     localStorage.setItem('agv-selected-task',data.id)
     show('Queued '+data.id);go('camera')
   }catch(e:any){error(e.message)}finally{wait(false)}
 }
 return <div className="mx-auto max-w-2xl space-y-4">
  <h1 className="text-xl font-semibold">Create task</h1>
  <section className="card space-y-5 text-sm">
   <label className="block font-medium">Action<select className="input mt-2" value={action} onChange={e=>{act(e.target.value);face('Front');if(color==='Orange')choose('Red');error('')}}>
    <option value="check">Camera check · no motion</option><option value="pick">Pickup only · hold in place</option><option value="deliver">Full delivery · real robot</option>
   </select></label>
   <fieldset><legend className="mb-2 font-medium">Box colour</legend><div className="flex flex-wrap gap-2">
    {Object.keys(COLOR_HEX).filter(c=>!delivery||routes[c]).map(c=><button key={c} aria-pressed={c===color} className={'btn-ghost '+(c===color?'ring-2 ring-hazard':'')} onClick={()=>choose(c)}><span className="h-4 w-4 rounded" style={{background:COLOR_HEX[c]}}/>{c}</button>)}
   </div></fieldset>
   {delivery&&<label className="block font-medium">Box position<select className="input mt-2" value={position} onChange={e=>face(e.target.value)}>{['Front','Left','Right','Back'].map(p=><option key={p}>{p}</option>)}</select></label>}
   <p>{!real?'Photograph one box and check the ultrasonic readings. The wheels stay still.':position==='Front'?'The robot takes a photo, turns toward the box and takes another to check. Once centered it moves a little closer and repeats. Start with the box fully in the camera view.':'The robot turns toward the selected side and corrects its aim using the camera.'}</p>
   {delivery&&<div className="rounded-lg border border-steel-500/40 p-4"><b>{color} route · {routes[color]} cm</b><p className="mt-1">After pickup, return to the start. Turn right 90° before each leg, release the box and retrace the route.</p></div>}
   {real&&<p className="rounded border border-amber-500 p-3">Real motion follows three warning flashes. Place one box where the camera can see it clearly. The robot targets a 6 cm stop before commanding the gripper to 70°. Clear the approach and return paths and keep the power switch within reach. {delivery?'Timed travel requires calibration.':'Use Release gripper after pickup.'}</p>}
   {state?.held&&<button className="btn-ghost w-full" onClick={()=>go('camera')}>Check the held box in Camera &amp; results →</button>}
   {err&&<p role="alert" className="text-red-500">{err}</p>}
   <button className="btn-primary w-full" disabled={busy||(real&&state?.held)} onClick={send}>{busy?'Queuing…':'Create task'}</button>
  </section>
 </div>
}
