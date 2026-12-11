// @vitest-environment jsdom
import { act } from "react";
import { createRoot } from "react-dom/client";
import type { Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { Controls } from "./Dashboard";
import { api } from "./api";
import { createI18n } from "./i18n";
import type { BmsState, Telemetry } from "./types";
vi.mock("./api", () => ({
  api: { switch: vi.fn(), login: vi.fn(), logout: vi.fn() },
}));
(
  globalThis as typeof globalThis & { IS_REACT_ACT_ENVIRONMENT: boolean }
).IS_REACT_ACT_ENVIRONMENT = true;
let root: Root, container: HTMLDivElement;
const onBusy = vi.fn(),
  onState = vi.fn(),
  onMessage = vi.fn();
const telemetry = {
  charge_enabled: true,
  discharge_enabled: true,
  balancer_enabled: true,
} as Telemetry;
async function render(available = true) {
  await act(async () =>
    root.render(
      <Controls
        telemetry={telemetry}
        available={available}
        i18n={createI18n("en")}
        onBusy={onBusy}
        onState={onState}
        onMessage={onMessage}
      />,
    ),
  );
}
function charge() {
  return container.querySelector(
    '[aria-label="Charge MOSFET"]',
  ) as HTMLButtonElement;
}
beforeEach(() => {
  vi.clearAllMocks();
  sessionStorage.setItem("jkbms_csrf", "test");
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  vi.spyOn(window, "confirm").mockReturnValue(true);
});
afterEach(async () => {
  await act(async () => root.unmount());
  container.remove();
  vi.restoreAllMocks();
});
describe("verified controls", () => {
  it("disables offline controls", async () => {
    await render(false);
    expect(charge().disabled).toBe(true);
  });
  it("honors disabling confirmation", async () => {
    vi.mocked(window.confirm).mockReturnValue(false);
    await render();
    await act(async () => charge().click());
    expect(api.switch).not.toHaveBeenCalled();
  });
  it("shows pending state and only reports success after verified response", async () => {
    let resolve!: (result: Awaited<ReturnType<typeof api.switch>>) => void;
    vi.mocked(api.switch).mockReturnValue(
      new Promise((done) => {
        resolve = done;
      }),
    );
    await render();
    await act(async () => charge().click());
    expect(charge().getAttribute("aria-busy")).toBe("true");
    expect(charge().disabled).toBe(true);
    expect(onMessage).not.toHaveBeenCalled();
    const snapshot = { revision: 10 } as BmsState;
    await act(async () =>
      resolve({
        ok: true,
        target: "charge",
        state: false,
        verified_by: "telemetry",
        snapshot,
      }),
    );
    expect(onState).toHaveBeenCalledWith(snapshot);
    expect(onMessage).toHaveBeenCalledWith("Charge MOSFET verified Disabled.");
    expect(onBusy).toHaveBeenLastCalledWith(false);
  });
  it("reports verification errors without optimistic state changes", async () => {
    vi.mocked(api.switch).mockRejectedValue(
      new Error("Read-back did not match"),
    );
    await render();
    await act(async () => charge().click());
    expect(onMessage).toHaveBeenCalledWith("Read-back did not match");
    expect(onState).not.toHaveBeenCalled();
  });
});
