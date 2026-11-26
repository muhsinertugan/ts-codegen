import type { Money } from "./money";
export type OrderStatus = "open" | "paid";
export interface Order { id: string; total: Money; status: OrderStatus; note?: string; tags: string[]; }
