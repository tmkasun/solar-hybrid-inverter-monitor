import { pwaTranslations } from "./pwaTranslations";
export type Language = "en" | "si" | "ta";
export const languageStorageKey = "jkbms_language";
export const languageOptions = [
  { value: "en", nativeLabel: "English" },
  { value: "si", nativeLabel: "සිංහල" },
  { value: "ta", nativeLabel: "தமிழ்" },
];
const en = {
  ...pwaTranslations.en,
  title: "JK BMS",
  tagline: "Battery monitoring & control",
  overview: "Overview",
  history: "History",
  live: "Live telemetry",
  stale: "Readings are stale",
  awaiting: "Waiting for battery telemetry…",
  bridge: "ESP32 Bridge",
  ble: "JK BMS BLE",
  online: "Online",
  offline: "Offline",
  connected: "Connected",
  disconnected: "Disconnected",
  voltage: "Pack voltage",
  current: "Pack current",
  power: "Pack power",
  soc: "State of charge",
  capacity: "Remaining capacity",
  cycles: "Cycle count",
  temperatures: "Temperatures",
  delta: "Cell delta",
  cells: "Cell voltages",
  low: "Lowest",
  high: "Highest",
  balancing: "Balancing active",
  idle: "Balancer idle",
  controls: "Battery controls",
  charge: "Charge MOSFET",
  discharge: "Discharge MOSFET",
  balancer: "Active Balancer",
  enabled: "Enabled",
  disabled: "Disabled",
  unknown: "Unknown",
  verify: "Verifying…",
  login: "Sign in",
  logout: "Sign out",
  password: "Admin password",
  confirm: "Disable {target}? This changes battery operation.",
  success: "{target} verified {state}.",
  loginHint: "Sign in to change battery switches.",
  controlHint:
    "Controls require a live bridge, BLE connection, and fresh readings.",
  minmax: "Cell minimum / maximum / delta",
  refresh: "Refresh",
  loading: "Loading…",
  empty: "No historical samples in this range.",
  range: "Time range",
  custom: "Custom",
  start: "Start",
  end: "End",
  apply: "Apply",
  customError: "Select a positive range of up to 30 days.",
  alarms: "Battery warnings",
  nominal: "Nominal",
  updated: "Last update",
  nextUpdate: "Next update",
  nextEstimated: "{time} (estimated)",
  expectedNow: "Expected now",
  waitingConnection: "Waiting for connection",
  waitingReading: "Waiting for fresh readings",
  learningCadence: "Waiting for next reading",
  noReadings: "No readings yet",
  mqtt: "MQTT broker disconnected",
  stream: "Live connection interrupted; reconnecting…",
};
const si: Partial<Record<keyof typeof en, string>> = {
  ...pwaTranslations.si,
  updated: "අවසන් යාවත්කාලීනය",
  nextUpdate: "ඊළඟ යාවත්කාලීනය",
  nextEstimated: "{time} (ඇස්තමේන්තුව)",
  expectedNow: "දැන් අපේක්ෂිතයි",
  waitingConnection: "සම්බන්ධතාවය සඳහා රැඳී සිටී",
  waitingReading: "නව දත්ත සඳහා රැඳී සිටී",
  learningCadence: "ඊළඟ දත්ත සඳහා රැඳී සිටී",
  noReadings: "තවම දත්ත නැත",
  overview: "දළ විශ්ලේෂණය",
  history: "ඉතිහාසය",
  voltage: "බැටරි වෝල්ටීයතාව",
  current: "බැටරි ධාරාව",
  power: "බැටරි බලය",
  soc: "ආරෝපණ මට්ටම",
  cells: "සෛල වෝල්ටීයතා",
  controls: "බැටරි පාලනය",
  login: "පිවිසෙන්න",
  logout: "ඉවත් වන්න",
  online: "සබැඳි",
  offline: "නොබැඳි",
  enabled: "සක්‍රියයි",
  disabled: "අක්‍රියයි",
  stale: "දත්ත යාවත්කාලීන නැත",
};
const ta: Partial<Record<keyof typeof en, string>> = {
  ...pwaTranslations.ta,
  updated: "கடைசி புதுப்பிப்பு",
  nextUpdate: "அடுத்த புதுப்பிப்பு",
  nextEstimated: "{time} (மதிப்பீடு)",
  expectedNow: "இப்போது எதிர்பார்க்கப்படுகிறது",
  waitingConnection: "இணைப்புக்காகக் காத்திருக்கிறது",
  waitingReading: "புதிய தரவுகளுக்காகக் காத்திருக்கிறது",
  learningCadence: "அடுத்த தரவுக்காகக் காத்திருக்கிறது",
  noReadings: "இன்னும் தரவு இல்லை",
  overview: "மேலோட்டம்",
  history: "வரலாறு",
  voltage: "மின்கல மின்னழுத்தம்",
  current: "மின்கல மின்னோட்டம்",
  power: "மின்கல திறன்",
  soc: "மின்னூட்ட நிலை",
  cells: "செல் மின்னழுத்தங்கள்",
  controls: "மின்கல கட்டுப்பாடு",
  login: "உள்நுழை",
  logout: "வெளியேறு",
  online: "இணையத்தில்",
  offline: "இணையமில்லை",
  enabled: "இயக்கப்பட்டது",
  disabled: "முடக்கப்பட்டது",
  stale: "பழைய அளவீடுகள்",
};
export type TranslationKey = keyof typeof en;
export function normalizeLanguage(value: string | null): Language {
  return value === "si" || value === "ta" ? value : "en";
}
export function storedLanguage(): Language {
  return normalizeLanguage(localStorage.getItem(languageStorageKey));
}
export function createI18n(language: Language) {
  const translations = {
    ...en,
    ...(language === "si" ? si : language === "ta" ? ta : {}),
  };
  return {
    locale: language === "en" ? "en" : `${language}-LK`,
    t(key: TranslationKey, params: Record<string, string | number> = {}) {
      return translations[key].replace(/\{(\w+)\}/g, (_, name: string) =>
        String(params[name] ?? `{${name}}`),
      );
    },
  };
}
export type I18n = ReturnType<typeof createI18n>;
