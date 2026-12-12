import { FormEvent, useEffect, useState } from "react";
import {
  CartesianGrid,
  Legend,
  Line,
  LineChart,
  ResponsiveContainer,
  Tooltip,
  XAxis,
  YAxis,
} from "recharts";
import { ReadingTiming } from "./ReadingTiming";
import { api } from "./api";
import type { I18n } from "./i18n";
import type {
  BmsState,
  HistoryRange,
  HistoryRequest,
  HistorySample,
  SwitchTarget,
  Telemetry,
} from "./types";

const number = (value: number | null | undefined, digits = 2) =>
  value == null ? "—" : value.toFixed(digits);

const level = (value: number | null | undefined, low: number, caution: number) =>
  value == null ? "unknown" : value <= low ? "critical" : value <= caution ? "caution" : "normal";
const cellLevel = (voltage: number) =>
  voltage <= 2.9 || voltage >= 3.65 ? "critical" : voltage <= 3.1 || voltage >= 3.55 ? "caution" : "normal";

export function Overview({
  state,
  live,
  now,
  intervalMs,
  connected,
  i18n,
}: {
  state: BmsState | null;
  live: boolean;
  now: number;
  intervalMs: number | null;
  connected: boolean;
  i18n: I18n;
}) {
  const t = i18n.t,
    bms = state?.telemetry;
  return (
    <>
      <div className={`section-heading ${live ? "" : "muted"}`}>
        <div>
          <span className="eyebrow">JK02_24S</span>
          <h2>{live ? t("live") : bms ? t("stale") : t("awaiting")}</h2>
        </div>
        <ReadingTiming
          capturedAt={bms?.captured_at}
          now={now}
          intervalMs={intervalMs}
          connected={connected}
          live={live}
          i18n={i18n}
        />
      </div>
      {state?.error && (
        <p className="notice error" role="alert">
          {state.error}
        </p>
      )}
      {!!bms?.alarms.length && (
        <aside className="notice warning" role="alert">
          <strong>{t("alarms")}</strong>
          <ul>
            {bms.alarms.map((alarm) => (
              <li key={alarm.bit}>{alarm.label}</li>
            ))}
          </ul>
        </aside>
      )}
      <section className={`dashboard-grid ${live ? "" : "stale"}`} aria-label={t("overview")}>
        <Gauge label={t("voltage")} value={bms?.pack_voltage_v} unit="V" min={20} max={29.2} digits={2} tone={bms?.pack_voltage_v != null && bms.pack_voltage_v >= 29.2 ? "critical" : level(bms?.pack_voltage_v, 23.2, 24.8)} />
        <Gauge label={t("current")} value={bms?.pack_current_a} unit="A" min={-125} max={125} digits={1} tone={bms?.pack_current_a == null ? "unknown" : bms.pack_current_a > 0 ? "charging" : Math.abs(bms.pack_current_a) >= 125 ? "critical" : Math.abs(bms.pack_current_a) >= 100 ? "caution" : "normal"} direction={t(bms?.pack_current_a == null ? "unknown" : bms.pack_current_a > 0 ? "charging" : bms.pack_current_a < 0 ? "discharging" : "standby")} />
        <Gauge label={t("power")} value={bms?.pack_power_w} unit="W" min={-2500} max={2500} digits={0} tone={bms?.pack_power_w == null ? "unknown" : bms.pack_power_w > 0 ? "charging" : Math.abs(bms.pack_power_w) >= 2500 ? "critical" : Math.abs(bms.pack_power_w) >= 2000 ? "caution" : "normal"} direction={t(bms?.pack_power_w == null ? "unknown" : bms.pack_power_w > 0 ? "charging" : bms.pack_power_w < 0 ? "discharging" : "standby")} note={t("dischargeRating")} />
        <article className={`dashboard-card battery-card tone-${level(bms?.soc_percent, 20, 40)}`}>
          <span className="card-label">{t("soc")}</span>
          <div className="battery-content">
            <div className="battery-icon" aria-hidden="true"><div style={{ height: `${Math.max(0, Math.min(100, bms?.soc_percent ?? 0))}%` }} /></div>
            <div><strong className="battery-value">{number(bms?.soc_percent, 0)}<small> %</small></strong>
              <p>{number(bms?.remaining_capacity_ah, 1)} Ah <span className="subtle">{t("remaining")}</span></p>
              <p className="subtle">{t("originalCapacity")}: 105 Ah</p>
              {bms?.soc_percent != null && bms.soc_percent <= 20 && <p className="level-message">{t("lowCharge")}</p>}
            </div>
          </div>
        </article>
      </section>
      <section className={`dashboard-details ${live ? "" : "stale"}`} aria-label={t("batteryDetails")}>
        <div><span>{t("delta")}</span><strong>{number(bms?.cell_delta_mv, 0)} <small>mV</small></strong></div>
        <div><span>{t("cycles")}</span><strong>{number(bms?.cycle_count, 0)}</strong></div>
        <div><span>{t("temperatures")}</span><strong>{number(bms?.mos_temperature_c, 1)} / {number(bms?.battery_t1_c, 1)} / {number(bms?.battery_t2_c, 1)} <small>°C</small></strong><small>MOS / T1 / T2</small></div>
      </section>
      {bms && (
        <section className="panel">
          <div className="section-heading">
            <h2>
              {t("cells")} <small>· {bms.cell_count}</small>
            </h2>
            <span
              className={`badge ${bms.balancing_active && live ? "ok" : ""}`}
            >
              {bms.balancing_active ? t("balancing") : t("idle")}
            </span>
          </div>
          <div className="cell-grid">
            {bms.cells.map((cell) => (
              <div
                className={`cell tone-${cellLevel(cell.voltage_v)} ${cell.index === bms.min_cell_index ? "lowest" : ""} ${cell.index === bms.max_cell_index ? "highest" : ""}`}
                key={cell.index}
              >
                <div className="cell-label">
                  <span>#{cell.index.toString().padStart(2, "0")}</span>
                  <small>
                    {cell.index === bms.min_cell_index
                      ? t("low")
                      : cell.index === bms.max_cell_index
                        ? t("high")
                        : ""}
                  </small>
                </div>
                <div className="cell-content">
                  <div className="cell-battery" aria-hidden="true">
                    <div className="cell-battery-fill" style={{ height: `${Math.max(0, Math.min(100, ((cell.voltage_v - 2.5) / (3.65 - 2.5)) * 100))}%` }} />
                  </div>
                  <strong>{cell.voltage_v.toFixed(3)} <small>V</small></strong>
                </div>
              </div>
            ))}
          </div>
          <p className="subtle">{t("cellScale")}</p>
          <p className="subtle">
            {t("nominal")}: {bms.nominal_capacity_ah.toFixed(1)} Ah · {t("cycleCapacity")}: {bms.cycle_capacity_ah.toFixed(1)} Ah · {t("balanceCurrent")}: {bms.balance_current_a.toFixed(3)} A
          </p>
        </section>
      )}
    </>
  );
}

function Gauge({ label, value, unit, min, max, digits, direction, note, tone }: {
  label: string; value: number | null | undefined; unit: string; min: number; max: number;
  digits: number; direction?: string; note?: string; tone: string;
}) {
  const position = value == null ? null : Math.max(0, Math.min(100, ((value - min) / (max - min)) * 100));
  const start = min < 0 ? 50 : 0;
  const from = position == null ? start : Math.min(start, position);
  const length = position == null ? 0 : Math.abs(position - start);
  return (
    <article className={`dashboard-card gauge-card tone-${tone}`}>
      <span className="card-label">{label}</span>
      <div className="gauge-visual">
        <svg viewBox="0 0 200 112" aria-hidden="true">
          <path className="gauge-track" d="M 15 100 A 85 85 0 0 1 185 100" pathLength="100" />
          <path className="gauge-fill" d="M 15 100 A 85 85 0 0 1 185 100" pathLength="100" strokeDasharray={`${length} ${100 - length}`} strokeDashoffset={-from} />
        </svg>
        <div className="gauge-reading"><strong>{number(value, digits)}</strong><span>{unit}</span></div>
      </div>
      <div className="gauge-scale"><span>{min}</span>{min < 0 && <span>0</span>}<span>{max}</span></div>
      <div className="gauge-caption">{direction && <span>{direction}</span>}{note && <small>{note}</small>}</div>
    </article>
  );
}

export function Controls({
  telemetry,
  available,
  i18n,
  onBusy,
  onState,
  onMessage,
}: {
  telemetry: Telemetry | null;
  available: boolean;
  i18n: I18n;
  onBusy: (busy: boolean) => void;
  onState: (state: BmsState) => void;
  onMessage: (message: string) => void;
}) {
  const [authenticated, setAuthenticated] = useState(
    Boolean(sessionStorage.getItem("jkbms_csrf")),
  );
  const [password, setPassword] = useState("");
  const [pending, setPending] = useState<
    SwitchTarget | "login" | "logout" | null
  >(null);
  const t = i18n.t;
  const busy = (value: typeof pending) => {
    setPending(value);
    onBusy(value !== null);
  };
  const login = async (event: FormEvent) => {
    event.preventDefault();
    busy("login");
    try {
      await api.login(password);
      setAuthenticated(true);
      setPassword("");
    } catch (error) {
      onMessage(error instanceof Error ? error.message : "Login failed");
    } finally {
      busy(null);
    }
  };
  const toggle = async (target: SwitchTarget, enabled: boolean) => {
    if (
      !enabled &&
      target !== "balancer" &&
      !window.confirm(t("confirm", { target: t(target) }))
    )
      return;
    busy(target);
    try {
      const result = await api.switch(target, enabled);
      onState(result.snapshot);
      onMessage(
        t("success", {
          target: t(target),
          state: t(enabled ? "enabled" : "disabled"),
        }),
      );
    } catch (error) {
      if (error instanceof Error && "status" in error && error.status === 401)
        setAuthenticated(false);
      onMessage(error instanceof Error ? error.message : "Control failed");
    } finally {
      busy(null);
    }
  };
  return (
    <section className="panel" id="controls">
      <div className="section-heading">
        <h2>{t("controls")}</h2>
        {authenticated && (
          <button
            className="quiet"
            disabled={pending !== null}
            onClick={async () => {
              busy("logout");
              try {
                await api.logout();
              } catch (error) {
                onMessage(String(error));
              } finally {
                setAuthenticated(false);
                busy(null);
              }
            }}
          >
            {t("logout")}
          </button>
        )}
      </div>
      {!authenticated && (
        <form className="login" onSubmit={login}>
          <p>{t("loginHint")}</p>
          <label>
            {t("password")}
            <input
              type="password"
              autoComplete="current-password"
              value={password}
              onChange={(event) => setPassword(event.target.value)}
              required
              maxLength={72}
            />
          </label>
          <button disabled={!!pending}>
            {pending === "login" ? t("loading") : t("login")}
          </button>
        </form>
      )}
      <p className="subtle">{t("controlHint")}</p>
      <div className="switches">
        {(["charge", "discharge", "balancer"] as const).map((target) => {
          const value = telemetry?.[`${target}_enabled`];
          return (
            <div className="switch-row" key={target}>
              <div>
                <strong>{t(target)}</strong>
                <small>
                  {pending === target
                    ? t("verify")
                    : value == null
                      ? t("unknown")
                      : t(value ? "enabled" : "disabled")}
                </small>
              </div>
              <button
                role="switch"
                aria-label={t(target)}
                aria-checked={value === true}
                aria-busy={pending === target}
                className={`toggle ${value ? "on" : ""}`}
                disabled={
                  !authenticated || !available || !!pending || value == null
                }
                onClick={() => void toggle(target, !value)}
              >
                {pending === target ? <i className="spinner" /> : <i />}
              </button>
            </div>
          );
        })}
      </div>
    </section>
  );
}

export function History({ i18n }: { i18n: I18n }) {
  const [range, setRange] = useState<HistoryRange | "custom">("24h");
  const [request, setRequest] = useState<HistoryRequest>({ range: "24h" });
  const [start, setStart] = useState(""),
    [end, setEnd] = useState("");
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
          setSamples(data.samples);
          setError("");
        }
      } catch (error) {
        if (!controller.signal.aborted)
          setError(
            error instanceof Error ? error.message : "History unavailable",
          );
      } finally {
        running = false;
        if (!controller.signal.aborted) setLoading(false);
      }
    };
    setLoading(true);
    setSamples([]);
    void load();
    const timer = setInterval(() => void load(), 30000);
    return () => {
      controller.abort();
      clearInterval(timer);
    };
  }, [request, refresh]);
  const custom = (event: FormEvent) => {
    event.preventDefault();
    const a = new Date(start),
      b = new Date(end),
      span = b.getTime() - a.getTime();
    if (!Number.isFinite(span) || span <= 0 || span > 30 * 86400000) {
      setError(t("customError"));
      return;
    }
    setRequest({ start: a.toISOString(), end: b.toISOString() });
  };
  return (
    <section>
      <div className="section-heading">
        <h2>{t("history")}</h2>
        <div className="history-actions">
          <label>
            {t("range")}
            <select
              value={range}
              onChange={(event) => {
                const next = event.target.value as typeof range;
                setRange(next);
                if (next !== "custom") setRequest({ range: next });
              }}
            >
              {["1h", "6h", "24h", "7d", "30d", "custom"].map((value) => (
                <option key={value} value={value}>
                  {value === "custom" ? t("custom") : value}
                </option>
              ))}
            </select>
          </label>
          <button
            className="quiet"
            onClick={() => setRefresh((value) => value + 1)}
          >
            {t("refresh")}
          </button>
        </div>
      </div>
      {range === "custom" && (
        <form className="custom-range" onSubmit={custom}>
          <label>
            {t("start")}
            <input
              type="datetime-local"
              value={start}
              onChange={(event) => setStart(event.target.value)}
              required
            />
          </label>
          <label>
            {t("end")}
            <input
              type="datetime-local"
              value={end}
              onChange={(event) => setEnd(event.target.value)}
              required
            />
          </label>
          <button>{t("apply")}</button>
        </form>
      )}
      {error && (
        <p className="notice error" role="alert">
          {error}
        </p>
      )}
      {loading ? (
        <p>{t("loading")}</p>
      ) : samples.length === 0 ? (
        <div className="panel">{t("empty")}</div>
      ) : (
        <>
          <Trend
            title={`${t("soc")} (%)`}
            samples={samples}
            locale={i18n.locale}
            series={[["soc_percent", "%", "#57d6b1"]]}
          />
          <Trend
            title={`${t("voltage")} / ${t("current")}`}
            samples={samples}
            locale={i18n.locale}
            series={[
              ["pack_voltage_v", "V", "#57d6b1"],
              ["pack_current_a", "A", "#7caaff"],
            ]}
          />
          <Trend
            title={t("minmax")}
            samples={samples}
            locale={i18n.locale}
            series={[
              ["min_cell_voltage_v", "V", "#7caaff"],
              ["max_cell_voltage_v", "V", "#57d6b1"],
              ["cell_delta_mv", "mV", "#edbc73"],
            ]}
          />
        </>
      )}
    </section>
  );
}
function Trend({
  title,
  samples,
  series,
  locale,
}: {
  title: string;
  samples: HistorySample[];
  series: [keyof HistorySample, string, string][];
  locale: string;
}) {
  const units = [...new Set(series.map(([, unit]) => unit))];
  return (
    <article className="panel">
      <h3>{title}</h3>
      <div className="chart">
        <ResponsiveContainer width="100%" height="100%">
          <LineChart data={samples} margin={{ right: 12, left: 0 }}>
            <CartesianGrid stroke="#ffffff0c" />
            <XAxis
              dataKey="captured_at"
              minTickGap={50}
              tickFormatter={(value) =>
                new Date(value as string).toLocaleString(locale, {
                  month: "short",
                  day: "numeric",
                  hour: "2-digit",
                  minute: "2-digit",
                })
              }
            />
            {units.map((unit, index) => (
              <YAxis
                key={unit}
                yAxisId={unit}
                orientation={index ? "right" : "left"}
                domain={["auto", "auto"]}
                unit={` ${unit}`}
                width={65}
              />
            ))}
            <Tooltip
              contentStyle={{
                background: "#182a30",
                border: "1px solid #345057",
                borderRadius: 8,
              }}
              labelFormatter={(value) =>
                new Date(value as string).toLocaleString(locale)
              }
            />
            <Legend />
            {series.map(([key, unit, color]) => (
              <Line
                key={key}
                name={`${key.replaceAll("_", " ")} (${unit})`}
                yAxisId={unit}
                dataKey={key}
                stroke={color}
                dot={false}
                isAnimationActive={false}
                strokeWidth={2}
                connectNulls={false}
              />
            ))}
          </LineChart>
        </ResponsiveContainer>
      </div>
    </article>
  );
}
