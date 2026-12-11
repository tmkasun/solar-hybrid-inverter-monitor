// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from "vitest";
import { api, ApiError } from "./api";

afterEach(() => vi.unstubAllGlobals());
describe("BMS API", () => {
  it("sends auth/CSRF and preserves the strict switch request", async () => {
    const fetcher = vi
      .fn()
      .mockResolvedValueOnce({
        ok: true,
        json: async () => ({ csrf_token: "token" }),
      })
      .mockResolvedValueOnce({ ok: true, json: async () => ({ ok: true }) });
    vi.stubGlobal("fetch", fetcher);
    await api.login("password");
    await api.switch("balancer", false);
    expect(fetcher.mock.calls[1][0]).toBe("/api/bms/switch");
    expect(fetcher.mock.calls[1][1].headers["X-CSRF-Token"]).toBe("token");
    expect(JSON.parse(fetcher.mock.calls[1][1].body)).toEqual({
      target: "balancer",
      state: false,
    });
  });
  it("exposes structured verification failures", async () => {
    vi.stubGlobal(
      "fetch",
      vi
        .fn()
        .mockResolvedValue({
          ok: false,
          status: 409,
          json: async () => ({ detail: { message: "State did not match" } }),
        }),
    );
    await expect(api.switch("charge", true)).rejects.toEqual(
      new ApiError(409, "State did not match"),
    );
  });
  it("requests history presets and custom time ranges", async () => {
    const fetcher = vi
      .fn()
      .mockResolvedValue({ ok: true, json: async () => ({ samples: [] }) });
    vi.stubGlobal("fetch", fetcher);
    await api.history({ range: "7d" });
    expect(fetcher.mock.calls[0][0]).toBe("/api/bms/history?range=7d");
    await api.history({
      start: "2026-12-01T00:00:00Z",
      end: "2026-12-02T00:00:00Z",
    });
    expect(fetcher.mock.calls[1][0]).toContain("start=2026-12-01");
  });
});
