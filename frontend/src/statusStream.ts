import type { BmsState } from "./types";

export function startStatusStream(options: {
  onStatus: (state: BmsState) => void;
  onStale: () => void;
  createSource?: (url: string) => EventSource;
}): () => void {
  const source = (options.createSource || ((url) => new EventSource(url)))(
    "/api/bms/stream",
  );
  // EventSource reconnects automatically. Each connection receives an immediate snapshot.
  source.onmessage = (event) => {
    try {
      options.onStatus(JSON.parse(event.data) as BmsState);
    } catch {
      options.onStale();
    }
  };
  source.onerror = options.onStale;
  return () => source.close();
}
