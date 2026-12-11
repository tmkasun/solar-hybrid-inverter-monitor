import { describe, expect, it, vi } from "vitest";
import { startStatusStream } from "./statusStream";

describe("SSE status stream", () => {
  it("uses EventSource reconnects, marks failures stale, and closes on cleanup", () => {
    const source = {
      onmessage: null,
      onerror: null,
      close: vi.fn(),
    } as unknown as EventSource;
    const createSource = vi.fn(() => source),
      onStatus = vi.fn(),
      onStale = vi.fn();
    const stop = startStatusStream({ createSource, onStatus, onStale });
    expect(createSource).toHaveBeenCalledWith("/api/bms/stream");
    source.onmessage!(new MessageEvent("message", { data: '{"revision":1}' }));
    expect(onStatus).toHaveBeenCalledWith({ revision: 1 });
    source.onmessage!(new MessageEvent("message", { data: "bad" }));
    source.onerror!(new Event("error"));
    expect(onStale).toHaveBeenCalledTimes(2);
    stop();
    expect(source.close).toHaveBeenCalledOnce();
  });
});
