import { FormEvent, useEffect, useMemo, useState } from "react";
import { CartesianGrid, Line, LineChart, ReferenceArea, ResponsiveContainer, Tooltip, XAxis, YAxis } from "recharts";
import { api } from "./api";
import type { I18n, TranslationKey } from "./i18n";
import type { HistoryRange, HistoryRequest, HistorySample } from "./types";

type Bounds = { start: string; end: string };
type Series = { key: keyof HistorySample; label: TranslationKey; unit: string; color: string };
const groups: { title: TranslationKey; series: Series[] }[] = [
  { title: "soc", series: [{ key: "soc_percent", label: "soc", unit: "%", color: "#57d6b1" }] },
  { title: "power", series: [{ key: "pack_power_w", label: "power", unit: "W", color: "#edbc73" }] },
  { title: "voltage", series: [
    { key: "pack_voltage_v", label: "voltage", unit: "V", color: "#57d6b1" },
    { key: "pack_current_a", label: "current", unit: "A", color: "#7caaff" },
  ] },
  { title: "minmax", series: [
    { key: "min_cell_voltage_v", label: "minCell", unit: "V", color: "#7caaff" },
    { key: "max_cell_voltage_v", label: "maxCell", unit: "V", color: "#57d6b1" },
    { key: "cell_delta_mv", label: "delta", unit: "mV", color: "#edbc73" },
  ] },
  { title: "temperatures", series: [
    { key: "mos_temperature_c", label: "mosTemperature", unit: "°C", color: "#edbc73" },
    { key: "battery_t1_c", label: "batteryT1", unit: "°C", color: "#57d6b1" },
    { key: "battery_t2_c", label: "batteryT2", unit: "°C", color: "#7caaff" },
  ] },
];
function localInput(iso: string) {
  const d = new Date(iso), pad = (n: number) => String(n).padStart(2, "0");
  return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())}T${pad(d.getHours())}:${pad(d.getMinutes())}:${pad(d.getSeconds())}`;
}
export function History({ i18n }: { i18n: I18n }) {
  const [range, setRange] = useState<HistoryRange | "custom">("24h");
  const [request, setRequest] = useState<HistoryRequest>({ range: "24h" });
  const [bounds, setBounds] = useState<Bounds | null>(null);
  const [start, setStart] = useState(""), [end, setEnd] = useState("");
  const [zoomOrigin, setZoomOrigin] = useState<HistoryRequest | null>(null);
  const [samples, setSamples] = useState<HistorySample[]>([]);
  const [error, setError] = useState("");
  const [loading, setLoading] = useState(true);
  const [refresh, setRefresh] = useState(0);
  const t = i18n.t;
  useEffect(() => {
    const controller = new AbortController();
    let running = false;
    const load = async () => {
      if (running) return;
      running = true;
      try {
        const data = await api.history(request, controller.signal);
        if (!controller.signal.aborted) {
          setSamples(data.samples); setBounds({ start: data.start, end: data.end }); setError("");
        }
      } catch (error) {
        if (!controller.signal.aborted) setError(error instanceof Error ? error.message : "History unavailable");
      } finally { running = false; if (!controller.signal.aborted) setLoading(false); }
    };
    setLoading(true); setSamples([]); setBounds(null); void load();
    const timer = "range" in request ? setInterval(() => void load(), 30000) : undefined;
    return () => { controller.abort(); if (timer) clearInterval(timer); };
  }, [request, refresh]);
  const selectFixed = (next: Bounds, preserveZoom = false) => {
    setRange("custom"); setStart(localInput(next.start)); setEnd(localInput(next.end)); setError("");
    if (!preserveZoom) setZoomOrigin(null);
    setRequest(next);
  };
  const custom = (event: FormEvent) => {
    event.preventDefault();
    const a = new Date(start), b = new Date(end), span = b.getTime() - a.getTime();
    if (!Number.isFinite(span) || span <= 0 || span > 30 * 86400000) { setError(t("customError")); return; }
    selectFixed({ start: a.toISOString(), end: b.toISOString() });
  };
  const move = (direction: number) => {
    if (!bounds) return;
    const a = Date.parse(bounds.start), b = Date.parse(bounds.end), shift = (b - a) * direction;
    selectFixed({ start: new Date(a + shift).toISOString(), end: new Date(b + shift).toISOString() });
  };
  const zoom = (a: number, b: number) => {
    if (a === b) return;
    if (!zoomOrigin) setZoomOrigin(request);
    selectFixed({ start: new Date(Math.min(a, b)).toISOString(), end: new Date(Math.max(a, b)).toISOString() }, true);
  };
  const reset = () => {
    if (!zoomOrigin) return;
    if ("range" in zoomOrigin) { setRange(zoomOrigin.range); setRequest(zoomOrigin); }
    else selectFixed(zoomOrigin);
    setZoomOrigin(null);
  };
  return <section>
    <div className="section-heading"><h2>{t("history")}</h2><div className="history-actions">
      <label>{t("range")}<select value={range} onChange={(event) => {
        const next = event.target.value as HistoryRange | "custom";
        setRange(next); setError(""); setZoomOrigin(null);
        if (next !== "custom") setRequest({ range: next });
        else if (bounds) { setStart(localInput(bounds.start)); setEnd(localInput(bounds.end)); }
      }}>{["1h", "6h", "24h", "7d", "30d", "custom"].map((value) => <option key={value} value={value}>{value === "custom" ? t("custom") : value}</option>)}</select></label>
      <button className="quiet" onClick={() => move(-1)} disabled={!bounds}>{t("previousRange")}</button>
      <button className="quiet" onClick={() => move(1)} disabled={!bounds}>{t("nextRange")}</button>
      {zoomOrigin && <button className="quiet" onClick={reset}>{t("resetZoom")}</button>}
      <button className="quiet" onClick={() => setRefresh((value) => value + 1)}>{t("refresh")}</button>
    </div></div>
    {range === "custom" && <form className="custom-range" onSubmit={custom}>
      <label>{t("start")}<input type="datetime-local" step="1" value={start} onChange={(event) => setStart(event.target.value)} required /></label>
      <label>{t("end")}<input type="datetime-local" step="1" value={end} onChange={(event) => setEnd(event.target.value)} required /></label>
      <button>{t("apply")}</button>
    </form>}
    {error && <p className="notice error" role="alert">{error}</p>}
    {loading ? <p>{t("loading")}</p> : samples.length === 0 ? <div className="panel">{t("empty")}</div> : <>
      <p className="subtle">{t("zoomHint")}</p>
      {groups.map((group) => <Trend key={group.title} {...group} samples={samples} i18n={i18n} onZoom={zoom} />)}
    </>}
  </section>;
}
function Trend({ title, series, samples, i18n, onZoom }: { title: TranslationKey; series: Series[]; samples: HistorySample[]; i18n: I18n; onZoom: (a: number, b: number) => void }) {
  const [hidden, setHidden] = useState<string[]>([]);
  const [dragStart, setDragStart] = useState<number | null>(null), [dragEnd, setDragEnd] = useState<number | null>(null);
  const data = useMemo(() => samples.map((sample) => ({ ...sample, time: Date.parse(sample.captured_at) })), [samples]);
  const units = [...new Set(series.filter((s) => !hidden.includes(s.key)).map((s) => s.unit))];
  const t = i18n.t;
  return <article className="panel"><h3>{t(title)}</h3>
    <div className="series-controls">{series.map((s) => <label key={s.key} style={{ color: s.color }}>
      <input type="checkbox" checked={!hidden.includes(s.key)} onChange={() => setHidden((old) => old.includes(s.key) ? old.filter((key) => key !== s.key) : [...old, s.key])} /> {t(s.label)} ({s.unit})
    </label>)}</div>
    <div className="chart"><ResponsiveContainer width="100%" height="100%"><LineChart data={data} margin={{ right: 12, left: 0 }}
      onMouseDown={(e) => { if (typeof e?.activeLabel === "number") { setDragStart(e.activeLabel); setDragEnd(e.activeLabel); } }}
      onMouseMove={(e) => { if (dragStart !== null && typeof e?.activeLabel === "number") setDragEnd(e.activeLabel); }}
      onMouseUp={() => { if (dragStart !== null && dragEnd !== null) onZoom(dragStart, dragEnd); setDragStart(null); setDragEnd(null); }}>
      <CartesianGrid stroke="#ffffff0c" />
      <XAxis dataKey="time" type="number" scale="time" domain={["dataMin", "dataMax"]} minTickGap={50} tickFormatter={(value: number) => new Date(value).toLocaleString(i18n.locale, { month: "short", day: "numeric", hour: "2-digit", minute: "2-digit" })} />
      {units.map((unit, index) => <YAxis key={unit} yAxisId={unit} orientation={index ? "right" : "left"} domain={["auto", "auto"]} unit={` ${unit}`} width={65} />)}
      <Tooltip contentStyle={{ background: "#182a30", border: "1px solid #345057", borderRadius: 8 }} labelFormatter={(value) => new Date(Number(value)).toLocaleString(i18n.locale)} />
      {series.filter((s) => !hidden.includes(s.key)).map((s) => <Line key={s.key} name={`${t(s.label)} (${s.unit})`} yAxisId={s.unit} dataKey={s.key} stroke={s.color} dot={false} isAnimationActive={false} strokeWidth={2} connectNulls={false} />)}
      {dragStart !== null && dragEnd !== null && units.length > 0 && <ReferenceArea yAxisId={units[0]} x1={Math.min(dragStart, dragEnd)} x2={Math.max(dragStart, dragEnd)} fill="#7caaff" fillOpacity={0.2} />}
    </LineChart></ResponsiveContainer></div>
    <p className="subtle">{t("sampleStats")}</p><div className="history-stats">{series.filter((s) => !hidden.includes(s.key)).map((s) => {
      const values = samples.map((sample) => sample[s.key]).filter((value): value is number => typeof value === "number" && Number.isFinite(value));
      const format = (value: number) => value.toLocaleString(i18n.locale, { maximumFractionDigits: 3 });
      return <div key={s.key}><strong>{t(s.label)} ({s.unit})</strong><span>{values.length ? `${t("minimum")}: ${format(Math.min(...values))} · ${t("maximum")}: ${format(Math.max(...values))} · ${t("average")}: ${format(values.reduce((a, b) => a + b, 0) / values.length)}` : "—"}</span></div>;
    })}</div>
  </article>;
}
