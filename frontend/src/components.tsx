import {COLOR_HEX} from './api'
export const fmt=(n:number)=>n?new Date(n*1000).toLocaleString():'—'
export const Pill=({v}:any)=><span className={v==='failed'?'text-red-500 font-semibold':'font-medium'}>{v||'—'}</span>
export const Toast=({t}:any)=>t?<div role="status" className={'fixed bottom-5 right-6 p-3 text-white rounded-lg shadow-xl '+(t.ok?'bg-teal-700':'bg-red-700')}>{t.msg}</div>:null
export const Swatch=({c}:any)=><i className="inline-block w-3 h-3 rounded-sm" style={{background:COLOR_HEX[c]||c}}/>
