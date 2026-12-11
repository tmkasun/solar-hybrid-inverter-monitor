import type { I18n } from "./i18n";

// The BMS pushes readings; estimate its cadence rather than promise a poll time.
export class ReadingCadence {
  private previous: number | null = null;
  private intervals: number[] = [];

  observe(capturedAt: string, staleAfterSeconds: number) {
    const at = Date.parse(capturedAt);
    if (!Number.isFinite(at) || at === this.previous) return;
    if (this.previous !== null) {
      const interval = at - this.previous;
      if (interval > 0 && interval < staleAfterSeconds * 1000) {
        this.intervals = [...this.intervals.slice(-4), interval];
      } else {
        this.intervals = [];
      }
    }
    this.previous = at;
  }

  get intervalMs(): number | null {
    const sorted = [...this.intervals].sort((a, b) => a - b);
    // The UI clock has one-second resolution.
    return sorted.length ? Math.max(1000, sorted[Math.floor(sorted.length / 2)]) : null;
  }
}

export function relativeTime(milliseconds: number, locale: string) {
  const seconds = Math.abs(milliseconds) / 1000;
  const [unit, divisor]: [Intl.RelativeTimeFormatUnit, number] =
    seconds < 60 ? ["second", 1]
      : seconds < 3600 ? ["minute", 60]
      : seconds < 86400 ? ["hour", 3600]
      : seconds < 2592000 ? ["day", 86400]
      : seconds < 31536000 ? ["month", 2592000]
      : ["year", 31536000];
  const value = milliseconds > 0 ? Math.ceil(seconds / divisor) : -Math.floor(seconds / divisor);
  return new Intl.RelativeTimeFormat(locale, { numeric: "auto" }).format(value, unit);
}

export function ReadingTiming({ capturedAt, now, intervalMs, connected, live, i18n }: {
  capturedAt?: string;
  now: number;
  intervalMs: number | null;
  connected: boolean;
  live: boolean;
  i18n: I18n;
}) {
  const at = capturedAt ? Date.parse(capturedAt) : NaN;
  const hasReading = Number.isFinite(at);
  const age = hasReading ? Math.max(0, now - at) : 0;
  const remaining = intervalMs === null ? null : intervalMs - age;
  const next = !connected ? i18n.t("waitingConnection")
    : !hasReading || !live ? i18n.t("waitingReading")
    : remaining === null ? i18n.t("learningCadence")
    : remaining <= 0 ? i18n.t("expectedNow")
    : i18n.t("nextEstimated", { time: relativeTime(remaining, i18n.locale) });
  return (
    <div className="reading-timing">
      <small>
        {i18n.t("updated")}: {hasReading ? (
          <time dateTime={capturedAt} title={new Date(at).toLocaleString(i18n.locale)}>
            {relativeTime(-age, i18n.locale)}
          </time>
        ) : i18n.t("noReadings")}
      </small>
      <small>{i18n.t("nextUpdate")}: {next}</small>
    </div>
  );
}
