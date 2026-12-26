import {useEffect,useState} from 'react'
import {api} from './api'

// Shown only while the camera is offline. Says which part of the chain fails.
export default function Offline({state}:any){
 const [link,set]=useState<any>(null)
 const online=!!state?.online
 useEffect(()=>{
  if(online)return
  const load=()=>api('/link').then(set).catch(()=>set(null))
  load();const t=setInterval(load,3000);return()=>clearInterval(t)
 },[online])
 if(online||!link)return null
 const c=link.contact,recent=c.ts&&link.now-c.ts<30
 let used='';try{used=localStorage.getItem('agv-sketch-ip')||''}catch{}
 const moved=used&&link.addresses.length&&!link.addresses.includes(used)
 const cause=recent&&c.status===401?['The camera reaches this laptop, but its pairing key is old.','Open Connect camera, download a new sketch and upload it to the ESP32-CAM. ('+c.ip+')']
  :recent&&c.status>=400?['The camera reaches this laptop, but its sketch does not match this version.','Open Connect camera, download a new sketch and upload it. ('+c.ip+', code '+c.status+')']
  :link.firewall===false?['Windows Firewall has no rule that lets the camera in.','Double-click ALLOW_CAMERA.cmd in the AGV folder and choose Yes. The camera should connect within 15 seconds.']
  :moved?['The laptop address has changed.','Your last sketch was made for '+used+', but the laptop is now '+link.addresses.join(' or ')+'. Download a new sketch and upload it.']
  :c.ts?['The camera was connected and then went silent.','Last contact '+Math.round(link.now-c.ts)+' s ago. Check its power and that the hotspot is still on.']
  :['Nothing from the camera has reached this laptop yet.','Count the white flashes on the ESP32-CAM and use the list below.']
 return <section role="alert" className="card border-l-4 border-l-amber-500 text-sm" aria-label="Camera offline help">
  <h2 className="font-semibold">Why is the camera offline?</h2>
  <p className="mt-2 text-base font-medium">{cause[0]}</p><p className="mt-1">{cause[1]}</p>
  <details className="mt-3" open={!recent&&link.firewall!==false&&!moved}><summary className="cursor-pointer font-medium">What the white flashes mean</summary>
   <ul className="mt-2 list-disc space-y-1 pl-5">
    <li><b>No flashes:</b> not running. Remove the GPIO0 to GND jumper, press RESET and measure 5 V at the ESP32-CAM pins while it starts.</li>
    <li><b>1 flash:</b> no Wi-Fi. Check the hotspot name and password, and that it is 2.4 GHz.</li>
    <li><b>2 flashes:</b> Wi-Fi works, but the laptop does not answer. Check that both are on the same hotspot, the firewall and the laptop address.</li>
    <li><b>3 flashes:</b> connected and ready.</li>
    <li><b>4 flashes:</b> the camera module failed. Reseat its ribbon cable with the power off.</li>
   </ul></details>
  <p className="mt-3 text-xs opacity-75">Laptop address: {link.addresses.join(', ')||'not on a network'} · Firewall rule: {link.firewall==null?'unknown':link.firewall?'present':'missing'} · Last contact: {c.ts?c.ip+' (code '+c.status+')':'none since the server started'}</p>
 </section>
}
