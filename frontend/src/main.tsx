import { useEffect, useMemo, useRef, useState } from "react";
import { createRoot } from "react-dom/client";
import {
  BrowserRouter,
  Navigate,
  NavLink,
  Route,
  Routes,
} from "react-router-dom";
import { Controls, History, Overview } from "./Dashboard";
import {
  createI18n,
  languageOptions,
  languageStorageKey,
  normalizeLanguage,
  storedLanguage,
} from "./i18n";
import { PwaActions, PwaNotices, usePwa } from "./Pwa";
import { ReadingCadence } from "./ReadingTiming";
import { startStatusStream } from "./statusStream";
import type { BmsState } from "./types";
import "./styles.css";

function App() {
  const [language, setLanguage] = useState(storedLanguage);
  const i18n = useMemo(() => createI18n(language), [language]);
  const [state, setState] = useState<BmsState | null>(null);
  const [streamLive, setStreamLive] = useState(false);
  const [now, setNow] = useState(Date.now);
  const cadence = useRef(new ReadingCadence());
  const lastTelemetry = useRef({ captured: "", receivedAt: 0 });
  useEffect(() => {
    const timer = setInterval(() => setNow(Date.now()), 1000);
    return () => clearInterval(timer);
  }, []);
  const [busy, setBusy] = useState(false);
  const [message, setMessage] = useState("");
  const pwa = usePwa(busy);
  const t = i18n.t;
  useEffect(() => {
    localStorage.setItem(languageStorageKey, language);
    document.documentElement.lang = i18n.locale;
  }, [language, i18n.locale]);
  useEffect(
    () =>
      startStatusStream({
        onStatus: (next) => {
          if (next.telemetry) {
            cadence.current.observe(
              next.telemetry.captured_at,
              next.stale_after_seconds,
            );
          }
          if (
            next.telemetry &&
            next.telemetry.captured_at !== lastTelemetry.current.captured
          ) {
            lastTelemetry.current = {
              captured: next.telemetry.captured_at,
              receivedAt: Date.now(),
            };
          }
          setState(next);
          setNow(Date.now());
          setStreamLive(true);
        },
        onStale: () => setStreamLive(false),
      }),
    [],
  );
  const live = !!(
    pwa.online &&
    streamLive &&
    state?.mqtt_connected &&
    state.bridge_online &&
    state.bms_connected &&
    !state.telemetry_stale &&
    now - lastTelemetry.current.receivedAt < state.stale_after_seconds * 1000
  );
  const applyState = (next: BmsState) =>
    setState((previous) =>
      !previous || next.revision >= previous.revision ? next : previous,
    );
  return (
    <main>
      <header>
        <div className="brand">
          <span className="brand-icon" aria-hidden="true">
            ▥
          </span>
          <div>
            <h1>{t("title")}</h1>
            <p>{t("tagline")}</p>
          </div>
        </div>
        <div className="header-actions">
          <select
            aria-label="Language"
            value={language}
            onChange={(event) =>
              setLanguage(normalizeLanguage(event.target.value))
            }
          >
            {languageOptions.map((option) => (
              <option key={option.value} value={option.value}>
                {option.nativeLabel}
              </option>
            ))}
          </select>
          <PwaActions pwa={pwa} i18n={i18n} />
        </div>
      </header>
      <div className="health">
        <span
          className={`badge ${streamLive && pwa.online && state?.mqtt_connected && state.bridge_online ? "ok" : "bad"}`}
        >
          {t("bridge")} ·{" "}
          {t(
            streamLive &&
              pwa.online &&
              state?.mqtt_connected &&
              state.bridge_online
              ? "online"
              : "offline",
          )}
        </span>
        <span
          className={`badge ${streamLive && pwa.online && state?.mqtt_connected && state.bridge_online && state.bms_connected ? "ok" : "bad"}`}
        >
          {t("ble")} ·{" "}
          {t(
            streamLive &&
              pwa.online &&
              state?.mqtt_connected &&
              state.bridge_online &&
              state.bms_connected
              ? "connected"
              : "disconnected",
          )}
        </span>
        {state && !state.mqtt_connected && <small>{t("mqtt")}</small>}
      </div>
      <PwaNotices pwa={pwa} i18n={i18n} />
      {!streamLive && (
        <p className="subtle" role="status">
          {t("stream")}
        </p>
      )}
      {message && (
        <div className="notice toast" role="status">
          {message}
          <button aria-label="Dismiss" onClick={() => setMessage("")}>
            ×
          </button>
        </div>
      )}
      <nav>
        <NavLink to="/overview">{t("overview")}</NavLink>
        <NavLink to="/history">{t("history")}</NavLink>
      </nav>
      <Routes>
        <Route
          path="/overview"
          element={
            <>
              <Overview
                state={state}
                live={live}
                now={now}
                intervalMs={cadence.current.intervalMs}
                connected={!!(
                  pwa.online &&
                  streamLive &&
                  state?.mqtt_connected &&
                  state.bridge_online &&
                  state.bms_connected
                )}
                i18n={i18n}
              />
              <fieldset className="controls-fieldset" disabled={pwa.updating}>
                <Controls
                  telemetry={state?.telemetry || null}
                  available={live}
                  i18n={i18n}
                  onBusy={setBusy}
                  onState={applyState}
                  onMessage={setMessage}
                />
              </fieldset>
            </>
          }
        />
        <Route path="/history" element={<History i18n={i18n} />} />
        <Route path="/analysis" element={<Navigate to="/history" replace />} />
        <Route path="*" element={<Navigate to="/overview" replace />} />
      </Routes>
      <footer>JK BMS · BLE → ESP32 → MQTT · JK02_24S</footer>
    </main>
  );
}

createRoot(document.getElementById("root")!).render(
  <BrowserRouter>
    <App />
  </BrowserRouter>,
);
