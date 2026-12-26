import { useEffect, useRef, useState } from 'react'
export const api = async (path: string, opts: any = {}) => {
  const isForm = opts.body instanceof FormData
  const r = await fetch('/api' + path, { ...opts, headers: isForm ? undefined : { 'Content-Type': 'application/json' }, body: opts.body && !isForm ? JSON.stringify(opts.body) : opts.body })
  const j = await r.json().catch(() => ({}))
  if (!r.ok) throw new Error(typeof j.detail === 'string' ? j.detail : Array.isArray(j.detail) ? j.detail.map((d: any) => d.msg).join('; ') : 'Request failed')
  return j
}
export const COLOR_HEX: Record<string, string> = {
  Red: '#dc2626', Blue: '#2563eb', Green: '#16a34a',
  Yellow: '#eab308', Orange: '#f97316', Purple: '#9333ea'
}
export function useAgv(){
  const [state,set]=useState<any>(null)
  useEffect(()=>{
    let dead=false,t:any
    const poll=async()=>{
      try{const x=await api('/device/status',{cache:'no-store',signal:AbortSignal.timeout(3000)});if(!dead)set(x)}
      catch{if(!dead)set(null)}
      if(!dead)t=setTimeout(poll,500)
    }
    poll();return()=>{dead=true;clearTimeout(t)}
  },[])
  return {state,online:!!state?.online}
}
export const useToast = () => {
  const [toast, set] = useState<{ ok: boolean; msg: string } | null>(null); const timer = useRef<any>()
  return { toast, show: (msg: string, ok = true) => { set({ ok, msg }); clearTimeout(timer.current); timer.current = setTimeout(() => set(null), 3500) } }
}

