import { renderToStaticMarkup } from "react-dom/server";
import { describe, expect, it } from "vitest";
import { createI18n } from "./i18n";
import { ReadingCadence, ReadingTiming, relativeTime } from "./ReadingTiming";

const capturedAt = "2026-12-11T10:00:00Z";
const at = Date.parse(capturedAt);
function render(age: number, connected = true, live = true, captured: string | undefined = capturedAt) {
  return renderToStaticMarkup(<ReadingTiming capturedAt={captured} now={at + age}
    intervalMs={5000} connected={connected} live={live} i18n={createI18n("en")} />);
}

describe("reading timing", () => {
  it("shows elapsed time and an estimated next update, retaining the exact timestamp", () => {
    const html = render(2000);
    expect(html).toContain("2 seconds ago");
    expect(html).toContain("in 3 seconds (estimated)");
    expect(html).toContain(`dateTime="${capturedAt}"`);
    expect(html).toContain("title=");
    expect(render(4000)).toContain("in 1 second (estimated)");
  });
  it("keeps aging disconnected readings without predicting an update", () => {
    const html = render(125000, false, false);
    expect(html).toContain("2 minutes ago");
    expect(html).toContain("Waiting for connection");
    expect(html).not.toContain("estimated");
  });
  it("distinguishes an expected update from stale telemetry", () => {
    expect(render(6000)).toContain("Expected now");
    expect(render(12000, true, false)).toContain("Waiting for fresh readings");
  });
  it("handles absent, invalid, and future timestamps", () => {
    expect(render(0, true, false, "")).toContain("No readings yet");
    expect(render(0, true, false, "bad timestamp")).not.toContain("Invalid Date");
    expect(render(-5000)).toContain(">now</time>");
  });
  it("formats long outages and localizes relative times", () => {
    expect(relativeTime(-3 * 86400000, "en")).toBe("3 days ago");
    for (const locale of ["si-LK", "ta-LK"]) {
      expect(relativeTime(-120000, locale)).toBe(new Intl.RelativeTimeFormat(locale, { numeric: "auto" }).format(-2, "minute"));
    }
  });
});

describe("reading cadence", () => {
  it("learns from distinct readings and ignores repeated status snapshots", () => {
    const cadence = new ReadingCadence();
    cadence.observe(capturedAt, 10);
    expect(cadence.intervalMs).toBeNull();
    cadence.observe(capturedAt, 10);
    expect(cadence.intervalMs).toBeNull();
    cadence.observe(new Date(at + 2000).toISOString(), 10);
    expect(cadence.intervalMs).toBe(2000);
  });
  it("uses the recent median so one delayed reading does not skew the estimate", () => {
    const cadence = new ReadingCadence();
    for (const delta of [0, 1000, 2000, 3000, 9000]) {
      cadence.observe(new Date(at + delta).toISOString(), 10);
    }
    expect(cadence.intervalMs).toBe(1000);
    cadence.observe(new Date(at + 20000).toISOString(), 10);
    expect(cadence.intervalMs).toBeNull(); // Relearn after an outage.
    cadence.observe(new Date(at + 22000).toISOString(), 10);
    expect(cadence.intervalMs).toBe(2000);
  });
});
