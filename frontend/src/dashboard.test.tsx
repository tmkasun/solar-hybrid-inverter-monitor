// @vitest-environment jsdom
import { renderToStaticMarkup } from "react-dom/server";
import { describe, expect, it } from "vitest";
import { Overview } from "./Dashboard";
import { createI18n } from "./i18n";
import type { BmsState, Telemetry } from "./types";

const telemetry = {
  captured_at: "2026-01-01T00:00:00Z", protocol: "JK02_24S", pack_voltage_v: 26.4,
  min_cell_voltage_v: 2.4, max_cell_voltage_v: 3.8, charge_enabled: true,
  discharge_enabled: true, balancer_enabled: false, alarm_bitmask: 0,
  pack_current_a: -130, pack_power_w: -3000, soc_percent: 55,
  remaining_capacity_ah: 57.8, nominal_capacity_ah: 100, cycle_count: 12,
  cycle_capacity_ah: 1200, mos_temperature_c: null, battery_t1_c: 24,
  battery_t2_c: 25, cell_delta_mv: 10, cell_count: 2,
  min_cell_index: 1, max_cell_index: 2, balancing_active: false,
  balance_current_a: 0, alarms: [],
  cells: [{ index: 1, voltage_v: 2.4, voltage_mv: 2400 }, { index: 2, voltage_v: 3.8, voltage_mv: 3800 }],
} as Telemetry;
const state = { telemetry, error: null } as BmsState;
const render = (data: BmsState | null, live = true) => renderToStaticMarkup(
  <Overview state={data} live={live} now={0} intervalMs={null} connected={live} i18n={createI18n("en")} />,
);

describe("live dashboard", () => {
  it("shows signed readings beyond the gauge range and clamps cell bars", () => {
    const html = render(state);
    expect(html).toContain("-3000");
    expect(html).toContain("-130.0");
    expect(html).toContain("Discharging");
    expect(html).toContain("cell-battery");
    expect(html).toContain("tone-critical");
    expect(html).toContain("not state of charge");
    expect(html).toContain("Original capacity: 105 Ah");
    expect(html).toContain("Nominal: 100.0 Ah");
    expect(html).toContain("height:0%");
    expect(html).toContain("height:100%");
    expect(html).toContain("— / 24.0 / 25.0");
  });
  it("handles charging, stale and unavailable readings", () => {
    const charging = { ...state, telemetry: { ...telemetry, pack_current_a: 5, pack_power_w: 130 } };
    expect(render(charging, false)).toContain("Charging");
    expect(render(charging, false)).toContain("tone-charging");
    expect(render({ ...state, telemetry: { ...telemetry, soc_percent: 15 } })).toContain("Low charge");
    expect(render(charging, false)).toContain("dashboard-grid stale");
    const empty = render(null, false);
    expect(empty).toContain("Waiting for battery telemetry");
    expect(empty).toContain("—");
    expect(empty).not.toContain("Standby");
  });
});
