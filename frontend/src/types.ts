export type SwitchTarget = "charge" | "discharge" | "balancer";
export type Telemetry = {
  captured_at: string;
  protocol: "JK02_24S";
  cells: { index: number; voltage_mv: number; voltage_v: number }[];
  cell_count: number;
  min_cell_voltage_v: number;
  min_cell_index: number;
  max_cell_voltage_v: number;
  max_cell_index: number;
  cell_delta_mv: number;
  pack_voltage_v: number;
  pack_current_a: number;
  pack_power_w: number;
  soc_percent: number;
  remaining_capacity_ah: number;
  nominal_capacity_ah: number;
  cycle_count: number;
  cycle_capacity_ah: number;
  mos_temperature_c: number | null;
  battery_t1_c: number | null;
  battery_t2_c: number | null;
  charge_enabled: boolean;
  discharge_enabled: boolean;
  balancer_enabled: boolean | null;
  balancing_active: boolean;
  balance_current_a: number;
  alarm_bitmask: number;
  alarms: { bit: number; label: string }[];
};
export type BmsState = {
  revision: number;
  stale_after_seconds: number;
  mqtt_connected: boolean;
  bridge_online: boolean;
  bms_connected: boolean;
  telemetry_stale: boolean;
  error: string | null;
  telemetry: Telemetry | null;
};
export type HistorySample = Pick<
  Telemetry,
  | "captured_at"
  | "pack_voltage_v"
  | "pack_current_a"
  | "pack_power_w"
  | "soc_percent"
  | "min_cell_voltage_v"
  | "max_cell_voltage_v"
  | "cell_delta_mv"
  | "mos_temperature_c"
  | "battery_t1_c"
  | "battery_t2_c"
>;
export type HistoryRange = "1h" | "6h" | "24h" | "7d" | "30d";
export type HistoryRequest =
  | { range: HistoryRange }
  | { start: string; end: string };
export type SwitchResult = {
  ok: true;
  target: SwitchTarget;
  state: boolean;
  verified_by: string;
  snapshot: BmsState;
};
