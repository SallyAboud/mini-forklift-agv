import Range from '../Range'
import Offline from '../Offline'
import {useEffect,useState} from 'react'
import {api} from '../api'
import {Pill, Swatch, fmt} from '../components'
export default function Dashboard({state,go}:any){
 const [tasks,set]=useState<any[]>([])
 useEffect(()=>{api('/tasks').then(set).catch(()=>{})},[state?.job?.id,state?.job?.status,state?.online])
 const open=(id:string)=>{localStorage.setItem('agv-selected-task',id);go('camera')}
 return <div className="space-y-4"><div className="flex items-center justify-between"><h1 className="text-xl font-semibold">Dashboard</h1><button className="btn-primary" onClick={()=>go('new')}>Create task</button></div>
 <Offline state={state}/>
 <Range state={state}/>
 <div className="grid gap-4 md:grid-cols-2">
 <div className="card text-sm">ESP32-CAM<div className="mt-2 text-xl font-semibold">{state?.online?'Online':'Offline'}</div><div className="mt-2 opacity-75">{state?.job?state.job.id+' · '+state.job.status:state?.online?'Waiting for tasks':'Check power and Wi-Fi'}</div></div>
 
 <div className="card text-sm">Gripper<div className="mt-2 text-xl font-semibold">{!state?.online?'Unknown':state.job?'Task in progress':state.held?'Check load':'Ready'}</div>
 <button className="mt-2 underline" onClick={()=>go('camera')}>{state?.held?'Review and release':'Camera & results'} →</button></div></div>
 <div className="card overflow-x-auto"><h2 className="mb-3 font-medium">Recent tasks</h2><table className="w-full min-w-[560px] text-left text-sm"><thead><tr><th>Task</th><th>Box</th><th>Destination</th><th>Created</th><th>Status</th></tr></thead>
 <tbody>{tasks.slice(0,10).map(t=><tr key={t.id} className="border-t border-steel-200 dark:border-steel-700"><td className="py-3"><button className="font-mono underline" onClick={()=>open(t.id)}>{t.id}</button></td><td><Swatch c={t.color}/> {t.color}</td><td>{t.destination}</td><td>{fmt(t.created_at)}</td><td><Pill v={t.status}/></td></tr>)}</tbody></table>
 {!tasks.length&&<p className="mt-3 text-sm opacity-70">No tasks yet. Start with a camera check.</p>}</div></div>
}
