import { useEffect, useState } from 'react'
import { X } from 'lucide-react'
import { api } from '../api'
import { Pill, Swatch, fmt } from '../components'
export default function HistoryPage({ state }: any) {
  const [tasks, setTasks] = useState<any[]>([]); const [q, setQ] = useState(''); const [st, setSt] = useState(''); const [sel, setSel] = useState<any>(null)
  useEffect(() => { api('/tasks').then(setTasks).catch(() => {}) }, [state?.last_seen])
  const rows = tasks.filter(t => (!st || t.status === st) && (`${t.id} ${t.color} ${t.destination} ${t.ident_result ?? ''}`).toLowerCase().includes(q.toLowerCase()))
  return (<div className="space-y-4"><h1 className="text-xl font-semibold">Task history</h1>
    <div className="flex flex-wrap gap-2"><input className="input max-w-xs" placeholder="Search tasks…" value={q} onChange={e => setQ(e.target.value)} /><select className="input max-w-[11rem]" value={st} onChange={e => setSt(e.target.value)}><option value="">All statuses</option>{['checked', 'picked', 'released', 'pending', 'active', 'completed', 'failed', 'stopped'].map(s => <option key={s}>{s}</option>)}</select></div>
    <div className="card overflow-x-auto"><table className="w-full min-w-[720px] text-left text-sm"><thead className="text-xs opacity-60"><tr><th className="py-1">Task</th><th>Colour</th><th>Destination</th><th>Created</th><th>Completed</th><th>Identification</th><th>Status</th></tr></thead>
      <tbody>{rows.map(t => <tr key={t.id} onClick={() => api('/tasks/' + t.id).then(setSel)} className="cursor-pointer border-t border-steel-200 hover:bg-steel-100 dark:border-steel-700 dark:hover:bg-steel-800"><td className="py-2 font-mono">{t.id}</td><td><Swatch c={t.color} /> {t.color}</td><td>{t.destination}</td><td>{fmt(t.created_at)}</td><td>{fmt(t.completed_at)}</td><td><Pill v={t.ident_result} /></td><td><Pill v={t.status} /></td></tr>)}
        {!rows.length && <tr><td colSpan={7} className="py-6 text-center opacity-60">No tasks match. Clear the filters or create a task.</td></tr>}</tbody></table></div>
    {sel && <div className="fixed inset-0 z-50 flex items-center justify-center bg-black/60 p-4" onClick={() => setSel(null)}><div className="card max-h-[85vh] w-full max-w-2xl space-y-3 overflow-auto" onClick={e => e.stopPropagation()}>
      <div className="flex items-center justify-between"><h2 className="font-mono text-lg">{sel.id}</h2><button onClick={() => setSel(null)} aria-label="Close"><X /></button></div>
      <div className="text-sm">{sel.color} → {sel.destination} · position {sel.relative_location || 'Front'} · camera {sel.device_state || '—'} · <Pill v={sel.status} />{sel.failure_reason && <span className="ml-2 text-red-500">{sel.failure_reason}</span>}{sel.description && <p className="mt-1 opacity-70">{sel.description}</p>}</div>
      <div><div className="mb-1 text-sm font-medium">Identification attempts</div>{sel.identifications.length ? sel.identifications.map((i: any) => <div key={i.id} className="flex flex-wrap items-center gap-2 border-t border-steel-200 py-1 text-xs dark:border-steel-700"><span className="font-mono">{i.box_id}</span><Pill v={i.result} />{(i.confidence * 100).toFixed(0)}% <span className="opacity-70">{i.details}</span></div>) : <p className="text-xs opacity-60">None recorded.</p>}</div>
      <div><div className="mb-1 text-sm font-medium">Timeline</div><ul className="space-y-0.5 font-mono text-xs">{sel.history.map((h: any) => <li key={h.id}>{new Date(h.ts * 1000).toLocaleTimeString()} {h.event}</li>)}</ul></div></div></div>}
  </div>)
}
