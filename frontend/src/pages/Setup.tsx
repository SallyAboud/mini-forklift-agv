import {useState,useEffect} from 'react'
import {api} from '../api'
import Offline from '../Offline'
export default function Setup({go,state}:any){
 const [cfg,set]=useState<any>(),[ip,addr]=useState(''),[ssid,name]=useState(''),[key,pw]=useState(''),[msg,note]=useState(''),[online,connected]=useState(false)
 useEffect(()=>{
   api('/setup').then(c=>{set(c);addr(c.addresses[0]||'')}).catch(()=>note('Restart the laptop server.'))
   const check=()=>api('/device/status').then(x=>connected(x.online)).catch(()=>connected(false))
   check();const t=setInterval(check,3000);return()=>clearInterval(t)
 },[])
 const save=()=>{
   if(!/^([0-9]{1,3}\.){3}[0-9]{1,3}$/.test(ip)||ip.split('.').some(x=>+x>255))return note('Enter the laptop Wi-Fi IPv4 address.')
   if(!ssid||!key)return note('Enter the hotspot name and password.')
   const values:Record<string,string>={__SSID__:ssid,__PASS__:key,__URL__:'http://'+ip+':8000'}
   const sketch=cfg.sketch.replace(/__SSID__|__PASS__|__URL__/g,(v:string)=>JSON.stringify(values[v]).slice(1,-1))
   // A new name each time. Otherwise Windows adds (2), which Arduino IDE rejects.
   const now=new Date(),two=(n:number)=>String(n).padStart(2,'0')
   const file='AGV_Camera_'+two(now.getDate())+two(now.getMonth()+1)+'_'+two(now.getHours())+two(now.getMinutes())+two(now.getSeconds())+'.ino'
   const link=document.createElement('a');link.href=URL.createObjectURL(new Blob([sketch],{type:'application/octet-stream'}));link.download=file;link.click();try{localStorage.setItem('agv-sketch-ip',ip)}catch{};setTimeout(()=>URL.revokeObjectURL(link.href),5000)
   pw('');note('Open '+file+' in Arduino IDE. Accept the prompt to create the sketch folder.')
 }
 return <div className="space-y-5 max-w-4xl">
 <div className="flex flex-wrap items-center gap-3"><h1 className="text-2xl font-semibold">Connect ESP32-CAM</h1><span className={'rounded-full px-3 py-1 text-xs font-bold '+(online?'bg-emerald-100 text-emerald-900':'bg-steel-200 text-steel-700')}>{online?'CAMERA ONLINE':'WAITING FOR CAMERA'}</span></div>
 <p className="text-sm opacity-80">Laptop server · {cfg?.vision} · Port 8000</p>
 <Offline state={state}/>
 <div className="grid gap-4 md:grid-cols-2">
 <section className="card space-y-4"><h2 className="font-semibold">1. Join the same hotspot</h2>
 <p className="text-sm">Use 2.4 GHz. On an iPhone, enable Maximize Compatibility. Select your laptop’s Wi-Fi address below.</p>
 <label className="block text-sm">Laptop IPv4<input className="input mt-1" value={ip} list="addr" onChange={e=>addr(e.target.value.trim())}/></label>
 <datalist id="addr">{cfg?.addresses.map((a:string)=><option key={a} value={a}/>)}</datalist>
 <label className="block text-sm">Hotspot name<input className="input mt-1" value={ssid} autoComplete="off" onChange={e=>name(e.target.value)}/></label>
 <label className="block text-sm">Hotspot password<input className="input mt-1" type="password" autoComplete="new-password" value={key} onChange={e=>pw(e.target.value)}/></label>
 <button className="btn-primary w-full" disabled={!cfg} onClick={save}>Download ESP32 sketch</button>
 <p className="text-sm font-medium" role="status">{msg}</p>
 <p className="text-xs opacity-75">The browser writes the credentials directly into the downloaded sketch. Keep the file private. Download and upload it again if your IP or hotspot changes.</p>
 </section>
 <section className="card space-y-4 text-sm"><h2 className="text-base font-semibold">2. Upload to the ESP32-CAM</h2>
 <p>Switch off the robot and isolate its power before connecting your programmer. Choose AI Thinker ESP32-CAM and ArduinoJson 6.21.5. Flash STM32/Core/Src/main.c from this package in your existing CubeIDE project. Upload the new Classic Live sketch generated here to the ESP32-CAM. Use the matching 6 cm stop versions on both boards.</p>
 <p>After uploading, remove the programming jumper and programmer. Connect GPIO14 to PA10, GPIO13 to PA9 and common ground. Raise the wheels and keep the jaws clear. The STM32 opens them at startup.</p>
 <h2 className="text-base font-semibold">3. Check one yellow box</h2>
 <p>Switch on, wait for three quick flashes, then choose Camera check. Center one box within 2–100 cm of the sensor against a plain background. At longer distances, align it directly ahead and verify a steady echo. Check the picture and angle. Open Dashboard or Camera & results for live ultrasonic readings while idle.</p>
 <button className="btn-ghost w-full" onClick={()=>go('new')}>Create a camera check →</button>
 <p className="text-xs opacity-80">One flash indicates Wi-Fi trouble. Two mean the backend could not be reached or rejected the request. Allow incoming connections on your private hotspot.</p>
 </section></div></div>
}
