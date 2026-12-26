import { useEffect, useState } from 'react'
import Setup from './pages/Setup'
import { Radio, LayoutDashboard, PlusSquare, ScanEye, History, Sun, Moon, Menu, Forklift, Wifi, WifiOff } from 'lucide-react'
import { useAgv, useToast } from './api'
import { Toast } from './components'
import Dashboard from './pages/Dashboard'; import NewTask from './pages/NewTask'
import Camera from './pages/Camera'; import HistoryPage from './pages/History'

const NAV = [['setup','Connect camera',Radio],['dashboard', 'Dashboard', LayoutDashboard], ['new', 'Create Task', PlusSquare], ['camera', 'Camera & results', ScanEye], ['history', 'Task History', History]] as const

export default function App() {
  const [page, setPage] = useState(location.hash.slice(1) || 'setup'); const [open, setOpen] = useState(false)
  const [dark, setDark] = useState(() => localStorage.getItem('theme') !== 'light')
  const { state, online } = useAgv(); const { toast, show } = useToast()
  useEffect(() => { document.documentElement.classList.toggle('dark', dark); localStorage.setItem('theme', dark ? 'dark' : 'light') }, [dark])
  useEffect(() => { const h = () => setPage(location.hash.slice(1) || 'setup'); addEventListener('hashchange', h); return () => removeEventListener('hashchange', h) }, [])
  const go = (p: string) => { location.hash = p; setOpen(false) }
  const props = { state, show, go, dark, setDark }
  return (
    <div className="min-h-screen md:flex">
      <aside className={`${open ? 'block' : 'hidden'} fixed inset-y-0 left-0 z-40 w-60 border-r border-steel-700 bg-steel-900 p-4 text-steel-100 md:static md:block`}>
        <div className="mb-6 flex items-center gap-2"><span className="rounded bg-hazard p-1.5 text-black"><Forklift size={20} /></span><div className="leading-tight"><div className="font-semibold">AGV Control Center</div><div className="text-xs text-steel-200">Classic Live · 6 cm stop{state?.server_build?' · build '+state.server_build:''}</div></div></div>
        <nav className="space-y-1">{NAV.map(([id, label, Icon]) => <button key={id} onClick={() => go(id)} className={`flex w-full items-center gap-3 rounded px-3 py-2 text-sm ${page === id ? 'bg-hazard text-black font-medium' : 'hover:bg-steel-800'}`}><Icon size={17} />{label}</button>)}</nav>
        <div className="absolute bottom-4 left-4 right-4 text-xs text-steel-200">{online ? <span className="flex items-center gap-1.5 text-emerald-400"><Wifi size={14} />ESP32-CAM online{state?.rssi?<span className={state.rssi<-72?'text-amber-400':''}> · Wi-Fi {state.rssi<-80?'very weak':state.rssi<-72?'weak':'good'} ({state.rssi} dBm)</span>:null}</span> : <span className="flex items-center gap-1.5 text-red-400"><WifiOff size={14} />ESP32-CAM offline</span>}</div>
      </aside>
      <div className="min-w-0 flex-1">
        <header className="sticky top-0 z-30 flex items-center gap-3 border-b border-steel-200 bg-white/90 px-4 py-2.5 backdrop-blur dark:border-steel-700 dark:bg-steel-950/90">
          <button className="md:hidden" onClick={() => setOpen(!open)} aria-label="Menu"><Menu /></button>
          <div className="flex-1 text-sm">{!state?'Connecting to laptop…':!online?'Waiting for ESP32-CAM':state.job?state.job.id+' · '+state.job.action+' · '+state.job.status:state.held?'Check gripper · Release in Camera & results':'Ready for a task'}</div>
          <button className="btn-ghost" onClick={() => setDark(!dark)} aria-label="Toggle theme">{dark ? <Sun size={16} /> : <Moon size={16} />}</button>
        </header>
        <main className="mx-auto max-w-7xl p-4 md:p-6">
          {page === 'setup' && <Setup {...props} />}{page === 'dashboard' && <Dashboard {...props} />}{page === 'new' && <NewTask {...props} />}
          {page === 'camera' && <Camera {...props} />}{page === 'history' && <HistoryPage {...props} />}
        </main>
      </div>
      <Toast t={toast} />
    </div>)
}
