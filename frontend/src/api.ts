import type {
  BmsState,
  HistoryRequest,
  HistorySample,
  SwitchResult,
  SwitchTarget,
} from "./types";

export class ApiError extends Error {
  constructor(
    public status: number,
    message: string,
  ) {
    super(message);
  }
}
let csrf = sessionStorage.getItem("jkbms_csrf") || "";
async function request<T>(path: string, options: RequestInit = {}): Promise<T> {
  const response = await fetch(path, {
    ...options,
    credentials: "same-origin",
    headers: {
      "Content-Type": "application/json",
      "X-CSRF-Token": csrf,
      ...options.headers,
    },
  });
  const data = await response.json().catch(() => ({}));
  if (!response.ok) {
    const detail = data.detail;
    throw new ApiError(
      response.status,
      typeof detail === "string"
        ? detail
        : detail?.message || response.statusText,
    );
  }
  return data as T;
}
export const api = {
  state: () => request<BmsState>("/api/bms/state"),
  history: (range: HistoryRequest, signal?: AbortSignal) =>
    request<{ start: string; end: string; samples: HistorySample[] }>(
      `/api/bms/history?${new URLSearchParams(range)}`,
      { signal },
    ),
  login: async (password: string) => {
    const data = await request<{ csrf_token: string }>("/api/auth/login", {
      method: "POST",
      body: JSON.stringify({ password }),
    });
    csrf = data.csrf_token;
    sessionStorage.setItem("jkbms_csrf", csrf);
  },
  logout: async () => {
    try {
      await request("/api/auth/logout", { method: "POST" });
    } finally {
      csrf = "";
      sessionStorage.removeItem("jkbms_csrf");
    }
  },
  switch: (target: SwitchTarget, state: boolean) =>
    request<SwitchResult>("/api/bms/switch", {
      method: "POST",
      body: JSON.stringify({ target, state }),
    }),
};
