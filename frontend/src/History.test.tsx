// @vitest-environment jsdom
import { act } from "react";
import { createRoot, Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { History } from "./History";
import { api } from "./api";
import { createI18n } from "./i18n";

vi.mock("recharts", () => {
  const Component = () => null;
  return Object.fromEntries(["CartesianGrid", "Line", "LineChart", "ReferenceArea", "ResponsiveContainer", "Tooltip", "XAxis", "YAxis"].map((name) => [name, Component]));
});
const start = "2026-01-01T00:00:00.000Z", end = "2026-01-02T00:00:00.000Z";
let container: HTMLDivElement, root: Root;
beforeEach(() => {
  (globalThis as typeof globalThis & { IS_REACT_ACT_ENVIRONMENT: boolean }).IS_REACT_ACT_ENVIRONMENT = true;
  container = document.createElement("div"); document.body.appendChild(container); root = createRoot(container);
  vi.spyOn(api, "history").mockResolvedValue({ start, end, samples: [
    { captured_at: start, soc_percent: 20, pack_voltage_v: 25, pack_current_a: -1, pack_power_w: -25, min_cell_voltage_v: 3, max_cell_voltage_v: 3.2, cell_delta_mv: 200, mos_temperature_c: null, battery_t1_c: 20, battery_t2_c: null },
    { captured_at: end, soc_percent: 40, pack_voltage_v: 27, pack_current_a: 1, pack_power_w: 27, min_cell_voltage_v: 3.1, max_cell_voltage_v: 3.3, cell_delta_mv: 200, mos_temperature_c: null, battery_t1_c: 24, battery_t2_c: null },
  ] });
});
afterEach(() => { act(() => root.unmount()); container.remove(); vi.restoreAllMocks(); });
async function render() { await act(async () => { root.render(<History i18n={createI18n("en")} />); }); }
function button(text: string) { return [...container.querySelectorAll("button")].find((element) => element.textContent === text)!; }
describe("history analysis", () => {
  it("shows sample statistics and lets series be hidden", async () => {
    await render();
    expect(container.textContent).toContain("Min: 20 · Max: 40 · Average: 30");
    expect(container.textContent).toContain("Battery temperature 1");
    expect(container.textContent).toContain("MOS temperature (°C)—");
    const checkbox = container.querySelector<HTMLInputElement>('input[type="checkbox"]')!;
    await act(async () => checkbox.click());
    expect(container.textContent).not.toContain("Min: 20 · Max: 40 · Average: 30");
  });
  it("navigates by the displayed window and rejects an invalid custom range", async () => {
    await render();
    await act(async () => button("Previous window").click());
    expect(api.history).toHaveBeenLastCalledWith({ start: "2025-12-31T00:00:00.000Z", end: start }, expect.any(AbortSignal));
    const inputs = container.querySelectorAll<HTMLInputElement>('input[type="datetime-local"]');
    expect(inputs).toHaveLength(2);
    await act(async () => { inputs[0].value = "2026-02-01T00:00:00"; inputs[0].dispatchEvent(new Event("input", { bubbles: true })); });
    // A native invalid form is rejected before a request is made.
    await act(async () => { inputs[0].value = ""; container.querySelector("form")!.dispatchEvent(new Event("submit", { bubbles: true, cancelable: true })); });
    expect(container.textContent).toContain("Select a positive range of up to 30 days.");
  });
});
